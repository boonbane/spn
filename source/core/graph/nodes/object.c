#include "compiler/types.h"
#include "ctx/types.h"
#include "event/event.h"
#include "spn/core.h"
#include "spn/err.h"

#include "compiler/driver.h"
#include "dag/node.h"
#include "paths/paths.h"
#include "graph/invocation.h"
#include "graph/build.h"
#include "graph/nodes/nodes.h"

static spn_err_t run_compiler(sp_mem_t mem, const si_dag_ctx_t* c, si_compile_t* compile, const spn_cc_compile_files_t* files) {
  spn_invocation_t invocation = spn_cc_render_compile_command(mem, compile->plan, files);

  spn_event_buffer_push(spn.events, (spn_event_t) {
    .kind = SPN_EVENT_COMPILE_START,
    .compile_start = { .subject = compile->subject },
  });

  spn_invocation_result_t run = spn_invocation_run(c->roots, c->children, &invocation);
  spn_event_run_t report = spn_event_run(c->roots, &invocation, &run);

  if (run.result.status.exit_code) {
    spn_event_buffer_push(spn.events, (spn_event_t) {
      .kind = SPN_EVENT_TARGET_BUILD_FAILED,
      .target_failed = { .subject = compile->subject, .source_file = compile->source, .run = report },
    });
    return SPN_ERR_DAG_ACTION;
  }

  spn_try(spn_invocation_write_log(si_dag_output_at(c, compile->log), &run));
  spn_event_buffer_push(spn.events, (spn_event_t) {
    .kind = SPN_EVENT_TARGET_BUILD_PASSED,
    .target_passed = { .subject = compile->subject, .source_file = compile->source, .run = report },
  });
  return SPN_OK;
}

static spn_cc_compile_files_t compile_files(const si_dag_ctx_t* c, const si_compile_t* compile) {
  spn_cc_compile_files_t files = {
    .cwd = c->scratch,
    .source = compile->source,
    .output = si_dag_resolve_output(c, compile->object),
  };
  if (compile->libc.occupied) {
    files.libc = si_dag_resolve_input(c, compile->libc);
  }
  if (compile->header.occupied) {
    files.include = spn_path_parent(si_dag_resolve_input(c, compile->header));
  }
  return files;
}

// A source from a node is not an input of the compile, and not every depfile names the source
static void observe_source(const si_dag_ctx_t* c, const si_compile_t* compile) {
  if (compile->node) {
    si_dag_observe(c, (spn_dag_obs_t) {
      .kind = SPN_DAG_OBS_FILE,
      .path = si_dag_canonicalize_path(c, compile->source),
    });
  }
}

static spn_err_t compile_discover(sp_mem_t mem, const si_dag_ctx_t* c, si_compile_t* compile) {
  spn_cc_compile_files_t files = compile_files(c, compile);
  files.depfile = spn_path_join(mem, c->scratch, sp_str_lit("depfile"));
  spn_try(run_compiler(mem, c, compile, &files));
  observe_source(c, compile);

  sp_path_t dep = spn_path_at(c->roots, files.depfile);
  sp_sys_file_meta_t meta = sp_zero;
  if (sp_fs_get_path_metadata_at(dep, &meta) || meta.kind == SP_FS_KIND_UNKNOWN) {
    return compile->plan->depfile == SPN_CC_DEPFILE_REQUIRED ? SPN_ERR_DAG_DEPFILE : SPN_OK;
  }

  sp_str_t content = sp_zero;
  si_da(sp_str_t) prereqs = sp_zero;
  if (sp_fs_read_at(mem, dep, &content) || spn_cc_parse_depfile(mem, compile->plan->driver, content, &prereqs)) {
    return SPN_ERR_DAG_DEPFILE;
  }
  si_da_for(prereqs, it) {
    spn_path_t path = si_dag_canonicalize_path(c, spn_path_resolve(mem, files.cwd, prereqs[it]));
    u64 slot = 0;
    if (si_ht_get_ex(compile->staged, path, slot)) {
      spn_event_buffer_push(spn.events, (spn_event_t) {
        .kind = SPN_EVENT_ERR,
        .pkg = compile->subject.pkg,
        .err = { .kind = SPN_ERR_DAG_STAGED_READ, .dag = { .path = spn_path_str(c->roots, spn.events->mem, path) } },
      });
      return SPN_ERR_DAG_ACTION;
    }
    si_dag_observe(c, (spn_dag_obs_t) {
      .kind = SPN_DAG_OBS_FILE,
      .path = path,
    });
  }
  return SPN_OK;
}

spn_err_t si_on_compile(const si_dag_ctx_t* c, void* user_data) {
  si_compile_t* compile = sp_ptr_cast(si_compile_t*, user_data);
  spn_cc_compile_files_t files = compile_files(c, compile);
  sp_mem_arena_marker_t s = sp_mem_begin_scratch();
  spn_err_t err = run_compiler(s.mem, c, compile, &files);
  if (!err) {
    observe_source(c, compile);
  }
  sp_mem_end_scratch(s);
  return err;
}

spn_err_t si_on_compile_discover(const si_dag_ctx_t* c, void* user_data) {
  si_compile_t* compile = sp_ptr_cast(si_compile_t*, user_data);
  sp_mem_arena_marker_t s = sp_mem_begin_scratch();
  spn_err_t err = compile_discover(s.mem, c, compile);
  sp_mem_end_scratch(s);
  return err;
}
