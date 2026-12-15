#include "graph/invocation.h"

#include "core/core.h"
#include "ctx/types.h"
#include "os/os.h"
#include "paths/paths.h"
#include "toolchain/search.h"

si_da(sp_str_t) spn_invocation_args(const spn_path_roots_t* roots, sp_mem_t mem, const spn_invocation_t* invocation) {
  si_da(sp_str_t) args = sp_zero;
  si_da_reserve(mem, args, si_da_size(invocation->args));
  si_da_for(invocation->args, it) {
    si_da_push(mem, args, spn_arg_str(roots, mem, invocation->args[it]));
  }
  return args;
}

typedef struct {
  sp_str_t name;
  sp_str_t separator;
} env_key_t;

static env_key_t env_key(spn_env_key_t key) {
  switch (key) {
    case SPN_ENV_INCLUDE: return (env_key_t) { sp_str_lit("INCLUDE"), sp_str_lit(";") };
    case SPN_ENV_LIB: return (env_key_t) { sp_str_lit("LIB"), sp_str_lit(";") };
    case SPN_ENV_ZIG_LIBC: return (env_key_t) { sp_str_lit("ZIG_LIBC"), sp_str_lit("") };
    case SPN_ENV_ZIG_GLOBAL_CACHE_DIR: return (env_key_t) { sp_str_lit("ZIG_GLOBAL_CACHE_DIR"), sp_str_lit("") };
    case SPN_ENV_ZIG_LOCAL_CACHE_DIR: return (env_key_t) { sp_str_lit("ZIG_LOCAL_CACHE_DIR"), sp_str_lit("") };
  }
  sp_unreachable_return(sp_zero_struct(env_key_t));
}

sp_env_var_t spn_invocation_env_var(const spn_path_roots_t* roots, sp_mem_t mem, spn_invocation_env_t env) {
  sp_mem_arena_marker_t scratch = sp_mem_begin_scratch_for(mem);
  env_key_t key = env_key(env.key);
  si_da(sp_str_t) values = sp_zero;
  si_da_for(env.values, it) {
    si_da_push(scratch.mem, values, spn_arg_str(roots, scratch.mem, env.values[it]));
  }
  sp_str_t value = sp_str_join_n(mem, values, si_da_size(values), key.separator);
  sp_mem_end_scratch(scratch);
  return (sp_env_var_t) { .key = key.name, .value = value };
}

sp_str_t spn_invocation_to_str(const spn_path_roots_t* roots, sp_mem_t mem, const spn_invocation_t* invocation) {
  sp_mem_arena_marker_t scratch = sp_mem_begin_scratch_for(mem);
  si_da(sp_str_t) parts = sp_zero;
  si_da_for(invocation->env, it) {
    sp_env_var_t var = spn_invocation_env_var(roots, scratch.mem, invocation->env[it]);
    si_da_push(scratch.mem, parts, sp_fmt(scratch.mem, "{}={}", sp_fmt_str(var.key), sp_fmt_str(var.value)).value);
  }
  si_da_push(scratch.mem, parts, spn_arg_str(roots, scratch.mem, invocation->program));
  si_da_for(invocation->args, it) {
    si_da_push(scratch.mem, parts, spn_arg_str(roots, scratch.mem, invocation->args[it]));
  }

  sp_str_t command = sp_str_join_n(mem, parts, si_da_size(parts), sp_str_lit(" "));
  sp_mem_end_scratch(scratch);
  return command;
}

sp_str_t spn_invocation_path(const spn_path_roots_t* roots, sp_mem_t mem, const spn_invocation_t* invocation, spn_search_rules_t rules, sp_str_t path) {
  sp_str_t program = spn_arg_str(roots, mem, invocation->program);
  sp_assert(sp_fs_is_absolute_for(program, rules.kind));
  sp_for(it, invocation->path.count) {
    spn_path_t dir = invocation->path.items[invocation->path.count - it - 1];
    path = spn_search_prepend(rules, mem, spn_path_str(roots, mem, dir), path);
  }
  return spn_search_prepend(rules, mem, sp_fs_parent_path_for(program, rules.kind), path);
}

sp_str_t spn_invocation_drop_echo(sp_mem_t mem, sp_str_t echo, sp_str_t std_out, sp_str_t std_err) {
  u32 at = 0;
  while (at < std_out.len && !sp_str_starts_with(sp_str_skip(std_out, at), echo)) {
    s32 end = sp_str_find_c8(sp_str_skip(std_out, at), '\n');
    at = end == SP_STR_NO_MATCH ? std_out.len : at + end + 1;
  }
  sp_str_t head = sp_str_prefix(std_out, at);
  sp_str_t tail = sp_str_cleave_c8(sp_str_skip(std_out, at), '\n').second;
  if (sp_str_empty(head) && sp_str_empty(tail)) {
    return std_err;
  }
  if (sp_str_empty(std_err) && sp_str_empty(head)) {
    return tail;
  }
  return sp_fmt(mem, "{}{}{}", sp_fmt_str(std_err), sp_fmt_str(head), sp_fmt_str(tail)).value;
}

static void ps_env_push(sp_ps_config_t* ps, sp_env_var_t var) {
  u32 slot = 0;
  while (slot < SP_PS_MAX_ENV && !sp_str_empty(ps->env.extra[slot].key)) {
    slot++;
  }
  sp_assert(slot < SP_PS_MAX_ENV);
  ps->env.extra[slot] = var;
}

static sp_ps_config_t invocation_ps(const spn_path_roots_t* roots, const spn_invocation_t* invocation, sp_mem_t mem) {
  static const c8* temps [] = { "TMPDIR", "TEMP", "TMP" };

  sp_da(sp_str_t) args = sp_da_new(mem, sp_str_t);
  sp_da_reserve(args, si_da_size(invocation->args));
  si_da_for(invocation->args, it) {
    sp_da_push(args, spn_arg_str(roots, mem, invocation->args[it]));
  }

  sp_ps_config_t ps = {
    .command = spn_arg_str(roots, mem, invocation->program),
    .dyn_args = args,
    .cwd = spn_path_str(roots, mem, invocation->cwd),
    .env = { .mode = SP_PS_ENV_CLEAN },
    .io = {
      .in.mode = SP_PS_IO_MODE_NULL,
      .out.mode = SP_PS_IO_MODE_CREATE,
      .err.mode = sp_opt_is_null(invocation->echo) ? SP_PS_IO_MODE_REDIRECT : SP_PS_IO_MODE_CREATE,
    }
  };
  sp_carr_for(temps, it) {
    ps_env_push(&ps, (sp_env_var_t) { .key = sp_cstr_as_str(temps[it]), .value = ps.cwd });
  }
  sp_str_t system = si_env_get(spn.env, sp_str_lit("SystemRoot"));
  if (!sp_str_empty(system)) {
    ps_env_push(&ps, (sp_env_var_t) { .key = sp_str_lit("SystemRoot"), .value = system });
  }
  si_da_for(invocation->env, it) {
    ps_env_push(&ps, spn_invocation_env_var(roots, mem, invocation->env[it]));
  }
  ps_env_push(&ps, (sp_env_var_t) {
    .key = sp_str_lit("PATH"),
    .value = spn_invocation_path(roots, mem, invocation, spn_search_rules(spn.host.os), si_env_get(spn.env, sp_str_lit("PATH"))),
  });
  return ps;
}

spn_invocation_result_t spn_invocation_run(const spn_path_roots_t* roots, spn_children_t* children, spn_invocation_t* invocation) {
  sp_mem_arena_marker_t scratch = sp_mem_begin_scratch();
  sp_ps_config_t ps = invocation_ps(roots, invocation, scratch.mem);

  sp_tm_timer_t timer = sp_tm_start_timer();
  sp_ps_output_t result = spn_children_run(children, spn.mem, ps);
  u64 elapsed = sp_tm_read_timer(&timer);
  sp_mem_end_scratch(scratch);

  if (!sp_opt_is_null(invocation->echo)) {
    result.out = spn_invocation_drop_echo(spn.mem, invocation->echo.value, result.out, result.err);
    result.err = sp_zero_s(sp_str_t);
  }

  return (spn_invocation_result_t) {
    .result = result,
    .elapsed = elapsed,
  };
}

spn_invocation_result_t spn_invocation_run_progress(const spn_path_roots_t* roots, spn_children_t* children, spn_invocation_t* invocation, spn_path_t log, sp_io_writer_t* progress) {
#if defined(SP_WIN32)
  return spn_invocation_run(roots, children, invocation);
#else
  spn_invocation_result_t failed = { .result = { .status = { .state = SP_PS_STATE_DONE, .exit_code = -1 } } };

  sp_sys_pipe_t pipe = sp_zero;
  if (sp_sys_pipe(&pipe, (sp_sys_pipe_desc_t) { .w = SP_SYS_INHERITED })) {
    return failed;
  }

  sp_path_t at = spn_path_at(roots, log);
  sp_sys_fd_t sink = SP_SYS_INVALID_FD;
  if (sp_sys_open_s(at.dir, at.sub, SP_SYS_OPEN_MODE_WO, SP_SYS_OPEN_CREATE | SP_SYS_OPEN_TRUNCATE, sp_sys_default_file_perms, &sink)) {
    sp_sys_close(pipe.r);
    sp_sys_close(pipe.w);
    return failed;
  }

  sp_mem_arena_marker_t scratch = sp_mem_begin_scratch();
  sp_ps_config_t ps = invocation_ps(roots, invocation, scratch.mem);
  ps.io.out = (sp_ps_io_out_config_t) { .mode = SP_PS_IO_MODE_EXISTING, .fd = sink };
  ps_env_push(&ps, (sp_env_var_t) {
    .key = sp_str_lit("ZIG_PROGRESS"),
    .value = sp_fmt(scratch.mem, "{}", sp_fmt_uint((u64)pipe.w)).value,
  });

  sp_tm_timer_t timer = sp_tm_start_timer();
  sp_ps_t child = sp_ps_create(spn.mem, ps);
  sp_sys_close(pipe.w);
  if (!child.os) {
    sp_sys_close(pipe.r);
    sp_sys_close(sink);
    sp_mem_end_scratch(scratch);
    return failed;
  }

  spn_child_t tracked = { .ps = &child };
  spn_children_add(children, &tracked);
  u8 buf [4096];
  while (true) {
    u64 bytes = 0;
    if (sp_sys_read(pipe.r, buf, sizeof(buf), &bytes) || !bytes) {
      break;
    }
    sp_io_write(progress, buf, bytes, SP_NULLPTR);
  }
  sp_sys_close(pipe.r);
  spn_children_remove(children, &tracked);

  sp_ps_output_t output = { .status = sp_ps_wait(&child) };
  u64 elapsed = sp_tm_read_timer(&timer);
  sp_ps_free(&child);
  sp_sys_close(sink);
  if (output.status.exit_code) {
    sp_fs_read_at(spn.mem, at, &output.out);
  }
  sp_mem_end_scratch(scratch);

  return (spn_invocation_result_t) {
    .result = output,
    .elapsed = elapsed,
  };
#endif
}

spn_err_t spn_invocation_write_log(sp_path_t path, const spn_invocation_result_t* run) {
  return sp_fs_write_at(path, run->result.out, SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms) ? SPN_ERR_DAG_OUTPUT_WRITE : SPN_OK;
}

spn_event_run_t spn_event_run(const spn_path_roots_t* roots, const spn_invocation_t* invocation, const spn_invocation_result_t* run) {
  return (spn_event_run_t) {
    .command = spn_invocation_to_str(roots, spn.events->mem, invocation),
    .exit_code = run->result.status.exit_code,
    .out = run->result.out,
    .err = run->result.err,
    .time = run->elapsed,
  };
}
