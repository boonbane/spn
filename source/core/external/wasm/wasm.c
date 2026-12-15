#include "sp.h"
#include "external/wasm/wasm.h"
#include "spn/errors.h"

#include "spn.h"
#include "ctx/types.h"
#include "event/types.h"
#include "event/event.h"
#include "unit/types.h"
#include "wasm_export.h"

#include "external/wasm/abi.h"
#include "external/wasm/wasi.h"
#include "paths/paths.h"
#include "str/str.h"

#define SPN_WASM_STACK_SIZE (8 * 1024 * 1024)
#define SPN_WASM_HEAP_SIZE  (16 * 1024 * 1024)
#define SPN_WASM_EXPORT_MAX 128

#define SPN_WASM_NO_ENV SP_NULL
#define SPN_WASM_NO_DIRS SP_NULL
#define SPN_WASM_NO_ARGS SP_NULL
#define SPN_WASM_NO_PERMS SP_NULL

spn_err_t spn_wasm_init() {
  static bool initialized = false;
  if (initialized) return SPN_OK;
  initialized = true;

  if (!wasm_runtime_init()) {
    return SPN_ERR_WASM_INIT_FAILED;
  }

  if (wasm_runtime_is_running_mode_supported(Mode_Fast_JIT)) {
    if (!wasm_runtime_set_default_running_mode(Mode_Fast_JIT)) {
      return SPN_ERR_WASM_INIT_FAILED;
    }
  }

  if (!spn_wasm_register_api()) {
    return SPN_ERR_WASM_REGISTER_FAILED;
  }

  return spn_wasi_install();
}

// WAMR mprotects guard pages at the bottom of any thread that runs a script;
// a thread that exits without destroying its env leaves those pages PROT_NONE
// on a stack glibc will hand to the next pthread, which then faults on it
void spn_wasm_thread_exit(void) {
  if (wasm_runtime_thread_env_inited()) {
    wasm_runtime_destroy_thread_env();
  }
}

static spn_err_t fail(spn_pkg_unit_t* unit, spn_err_t err, spn_err_wasm_t wasm) {
  wasm.error = sp_str_copy(spn.events->mem, wasm.error);
  spn_event_buffer_push(spn.events, (spn_event_t) {
    .kind = SPN_EVENT_ERR,
    .pkg = unit->pkg.manifest->name.str,
    .err = { .kind = err, .wasm = wasm },
  });
  return err;
}

static spn_err_t instantiate(spn_pkg_unit_t* unit, spn_path_t module, const spn_wasi_mount_t* mounts, u32 count, spn_dag_obs_set_t* obs, spn_wasm_script_t* script) {
  *script = (spn_wasm_script_t) { .unit = unit, .path = module };
  if (!wasm_runtime_init_thread_env()) {
    return fail(unit, SPN_ERR_WASM_THREAD_ENV_FAILED, (spn_err_wasm_t) { .path = module });
  }

  script->arena = sp_mem_arena_new(sp_mem_os_new());
  sp_mem_t mem = sp_mem_arena_as_allocator(script->arena);

  const spn_path_roots_t* roots = &unit->units->ctx->roots;
  sp_str_t blob = sp_zero;
  if (sp_fs_read_at(mem, spn_path_at(roots, module), &blob)) {
    sp_mem_arena_destroy(script->arena);
    return fail(unit, SPN_ERR_WASM_READ_FAILED, (spn_err_wasm_t) { .path = module });
  }

  c8 error [128] = sp_zero;
  script->module = wasm_runtime_load((u8*)blob.data, blob.len, error, sizeof(error));
  if (!script->module) {
    sp_mem_arena_destroy(script->arena);
    return fail(unit, SPN_ERR_WASM_MODULE_LOAD_FAILED, (spn_err_wasm_t) {
      .path = module,
      .error = sp_cstr_as_str(error),
    });
  }

  si_da(const c8*) preopens = sp_zero;
  si_da(wasi_dir_perms_t) perms = sp_zero;
  sp_for(it, count) {
    si_da_push(mem, preopens, sp_fmt_mem_cstr(mem, "{}::{}", sp_fmt_cstr(mounts[it].guest), sp_fmt_str(spn_path_str(roots, mem, mounts[it].host))));
    si_da_push(mem, perms, mounts[it].writable ? WASI_DIR_PERMS_READ_WRITE : WASI_DIR_PERMS_READ_ONLY);
  }
  wasm_runtime_set_wasi_args(
    script->module,
    SPN_WASM_NO_DIRS, SPN_WASM_NO_DIRS,
    preopens, count,
    SPN_WASM_NO_ENV, SPN_WASM_NO_ENV,
    SPN_WASM_NO_ARGS, SPN_WASM_NO_ARGS
  );
  wasm_runtime_set_wasi_dir_perms(script->module, SPN_WASM_NO_PERMS, SPN_WASM_NO_PERMS, perms, count);

  script->instance = wasm_runtime_instantiate(script->module, SPN_WASM_STACK_SIZE, SPN_WASM_HEAP_SIZE, error, sizeof(error));
  if (!script->instance) {
    wasm_runtime_unload(script->module);
    sp_mem_arena_destroy(script->arena);
    return fail(unit, SPN_ERR_WASM_MODULE_INSTANCE_FAILED, (spn_err_wasm_t) {
      .path = module,
      .error = sp_cstr_as_str(error),
    });
  }

  script->env = wasm_runtime_create_exec_env(script->instance, SPN_WASM_STACK_SIZE);
  if (!script->env) {
    wasm_runtime_deinstantiate(script->instance);
    wasm_runtime_unload(script->module);
    sp_mem_arena_destroy(script->arena);
    return fail(unit, SPN_ERR_WASM_CTX_FAILED, (spn_err_wasm_t) { .path = module });
  }

  script->handles = sp_alloc_type(mem, spn_wasm_handles_t);
  sp_ht_init(mem, script->handles->map);
  script->handles->ctx = sp_ptr_cast(spn_t*, unit);
  script->ctx = spn_wasm_add_handle(script->handles, unit, SPN_ABI_KIND_CTX);
  wasm_runtime_set_user_data(script->env, script->handles);

  script->wasi = spn_wasi_new(mem, roots, mounts, count, obs);
  spn_wasi_bind(script->wasi, script->instance);

  return SPN_OK;
}

spn_err_t si_wasm_script_open(spn_user_node_t* node, spn_path_t module, spn_path_t work, spn_dag_obs_set_t* obs, spn_wasm_script_t* script) {
  spn_pkg_unit_t* unit = node->unit;
  spn_wasi_mount_t fixed [SPN_WASM_MOUNT_ID_COUNT] = {
    [SPN_WASM_MOUNT_ID_WORK]     = { .guest = "/work",     .host = work, .writable = true },
    [SPN_WASM_MOUNT_ID_SOURCE]   = { .guest = "/source",   .host = unit->paths.roots.source },
    [SPN_WASM_MOUNT_ID_MANIFEST] = { .guest = "/manifest", .host = unit->paths.roots.recipe },
  };

  sp_mem_arena_marker_t s = sp_mem_begin_scratch();
  si_da(spn_wasi_mount_t) mounts = sp_zero;
  sp_carr_for(fixed, it) {
    si_da_push(s.mem, mounts, fixed[it]);
  }
  si_da_for_value(node->deps, dep) {
    spn_user_node_t* linked = spn_node_deref(dep);
    spn_path_base_t base = { .kind = SPN_PATH_BASE_NODE, .node = linked->tag };
    si_da_push(s.mem, mounts, ((spn_wasi_mount_t) {
      .guest = sp_fmt_mem_cstr(s.mem, "/link/{}", sp_fmt_str(linked->tag)),
      .host = si_tree_path(s.mem, &unit->units->ctx->roots, linked->unit->paths.roots, base, sp_str_lit("")),
    }));
  }
  spn_err_t err = instantiate(unit, module, mounts, (u32)si_da_size(mounts), obs, script);
  sp_mem_end_scratch(s);
  return err;
}

void spn_wasm_script_close(spn_wasm_script_t* script) {
  wasm_runtime_destroy_exec_env(script->env);
  wasm_runtime_deinstantiate(script->instance);
  wasm_runtime_unload(script->module);
  sp_mem_arena_destroy(script->arena);
}

bool spn_wasm_script_exports(spn_wasm_script_t* script, sp_str_t name) {
  c8 buffer [SPN_WASM_EXPORT_MAX] = sp_zero;
  sp_str_copy_to(name, buffer, SPN_WASM_EXPORT_MAX - 1);
  return wasm_runtime_lookup_function(script->instance, buffer) != SP_NULLPTR;
}

spn_err_t spn_wasm_script_call(spn_wasm_script_t* script, sp_str_t name, const spn_wasm_handle_t* handles, u32 count) {
  sp_assert(count <= SPN_WASM_CALL_MAX_HANDLES);
  spn_pkg_unit_t* unit = script->unit;

  c8 buffer [SPN_WASM_EXPORT_MAX] = sp_zero;
  sp_str_copy_to(name, buffer, SPN_WASM_EXPORT_MAX - 1);
  wasm_function_inst_t fn = wasm_runtime_lookup_function(script->instance, buffer);
  if (!fn) {
    return fail(unit, SPN_ERR_WASM_EXPORT_NOT_FOUND, (spn_err_wasm_t) {
      .path = script->path,
      .error = name,
    });
  }

  wasm_val_t args [1 + SPN_WASM_CALL_MAX_HANDLES] = {
    { .kind = WASM_I32, .of.i32 = (s32)script->ctx },
  };
  u32 tokens [SPN_WASM_CALL_MAX_HANDLES] = sp_zero;
  sp_for(it, count) {
    tokens[it] = spn_wasm_add_handle(script->handles, handles[it].ptr, handles[it].kind);
    args[1 + it] = (wasm_val_t) { .kind = WASM_I32, .of.i32 = (s32)tokens[it] };
  }

  wasm_val_t results [1] = sp_zero;
  bool called = wasm_runtime_call_wasm_a(script->env, fn, 1, results, 1 + count, args);
  sp_for(it, count) {
    spn_wasm_remove_handle(script->handles, tokens[it]);
  }

  if (!called) {
    return fail(unit, SPN_ERR_WASM_MODULE_CALL_FAILED, (spn_err_wasm_t) {
      .path = script->path,
      .error = sp_cstr_as_str(wasm_runtime_get_exception(script->instance)),
    });
  }
  s32 rc = results[0].of.i32;
  if (rc) {
    return fail(unit, spn_err_is_guest(rc) ? (spn_err_t)rc : SPN_ERR_WASM_SCRIPT_ERROR, (spn_err_wasm_t) {
      .path = script->path,
      .rc = rc,
    });
  }
  return SPN_OK;
}

spn_err_t spn_wasm_configure(spn_pkg_unit_t* unit, spn_path_t reactor) {
  spn_wasm_script_t script = sp_zero;
  spn_try(instantiate(unit, reactor, SP_NULLPTR, 0, SP_NULLPTR, &script));
  spn_err_t err = SPN_OK;
  if (spn_wasm_script_exports(&script, sp_str_lit("configure"))) {
    spn_wasm_handle_t config = { .ptr = unit, .kind = SPN_ABI_KIND_CONFIG };
    err = spn_wasm_script_call(&script, sp_str_lit("configure"), &config, 1);
  }
  spn_wasm_script_close(&script);
  return err;
}
