#include "sp.h"
#include "macro/macro.h"
#include "ctx/types.h"
#include "unit/types.h"
#include "target/types.h"

#include "dag/glob.h"
#include "dag/node.h"
#include "external/cc.h"
#include "event/event.h"
#include "intern/intern.h"
#include "graph/build.h"
#include "graph/nodes/nodes.h"
#include "paths/paths.h"
#include "str/str.h"
#include "triple/triple.h"
#include "unit/unit.h"

static spn_err_t embed_file(sp_mem_t mem, const si_dag_ctx_t* c, si_embed_t* embed, spn_cc_embed_ctx_t* embedder, spn_embed_types_t types, spn_path_t path, sp_str_t dest) {
  sp_str_t content = sp_zero;
  if (sp_fs_read_at(embedder->mem, spn_path_at(c->roots, path), &content) != SP_OK) {
    spn_event_buffer_push(spn.events, (spn_event_t) {
      .kind = SPN_EVENT_EMBED_FAILED,
      .embed_failed = { .subject = embed->subject, .path = spn_path_copy(spn.events->mem, path), .reason = SPN_EMBED_FAILURE_READ },
    });
    return SPN_ERR_DAG_ACTION;
  }

  sp_mem_buffer_t data = {
    .data = (u8*)(uintptr_t)content.data,
    .len = content.len,
    .capacity = content.len,
  };
  spn_cc_embed_ctx_add(embedder, data, spn_cc_symbol_from_embedded_file(mem, dest), dest, types.data, types.size);
  return SPN_OK;
}

static spn_err_t embed_files(sp_mem_t mem, const si_dag_ctx_t* c, si_embed_t* embed, spn_cc_embed_ctx_t* embedder) {
  si_target_t* eval = embed->unit->target;

  spn_event_buffer_push(spn.events, (spn_event_t) {
    .kind = SPN_EVENT_EMBED_START,
    .embed_start = { .subject = embed->subject, .num_files = si_da_size(eval->embed) },
  });

  sp_tm_timer_t timer = sp_tm_start_timer();

  si_da_for(eval->embed, it) {
    spn_embed_t entry = eval->embed[it];
    spn_embed_types_t types = entry.types;

    if (sp_str_empty(types.data)) {
      types.data = sp_str_lit("unsigned char");
    }

    if (sp_str_empty(types.size)) {
      types.size = sp_str_lit("unsigned long long");
    }

    switch (entry.source.kind) {
      case SPN_SOURCE_FILE: {
        si_dag_observe(c, (spn_dag_obs_t) { .kind = SPN_DAG_OBS_FILE, .path = entry.source.path });
        spn_try(embed_file(mem, c, embed, embedder, types, entry.source.path, entry.dest));
        break;
      }
      case SPN_SOURCE_GLOB: {
        spn_dag_glob_result_t glob = sp_zero;
        spn_err_t err = si_dag_glob(mem, c->roots, entry.source.path, entry.source.exclude, &glob);
        si_da_for_value(glob.obs, obs) {
          si_dag_observe(c, obs);
        }
        if (err) {
          spn_event_buffer_push(spn.events, (spn_event_t) {
            .kind = SPN_EVENT_EMBED_FAILED,
            .embed_failed = { .subject = embed->subject, .path = entry.source.path, .reason = SPN_EMBED_FAILURE_GLOB },
          });
          return SPN_ERR_DAG_ACTION;
        }
        si_da_for_value(glob.matches, match) {
          spn_try(embed_file(mem, c, embed, embedder, types, match.path, sp_fs_join_path(mem, entry.dest, match.rel)));
        }
        break;
      }
    }
  }

  if (spn_cc_embed_ctx_write(embedder, si_dag_output_at(c, embed->object), si_dag_output_at(c, embed->header))) {
    spn_event_buffer_push(spn.events, (spn_event_t) {
      .kind = SPN_EVENT_EMBED_FAILED,
      .embed_failed = { .subject = embed->subject, .reason = SPN_EMBED_FAILURE_WRITE },
    });
    return SPN_ERR_DAG_ACTION;
  }

  u64 elapsed = sp_tm_read_timer(&timer);
  spn_event_buffer_push(spn.events, (spn_event_t) {
    .kind = SPN_EVENT_EMBED_PASSED,
    .embed_passed = {
      .subject = embed->subject,
      .time = elapsed,
    },
  });
  return SPN_OK;
}

spn_err_t si_on_embed(const si_dag_ctx_t* c, void* user_data) {
  si_embed_t* embed = (si_embed_t*)user_data;
  spn_pkg_unit_t* pkg = embed->unit->pkg;
  sp_mem_arena_marker_t s = sp_mem_begin_scratch();
  spn_cc_embed_ctx_t embedder = sp_zero;
  spn_cc_embed_ctx_init(&embedder, spn.mem, spn_triple_object_format(pkg->build->profile.target), pkg->build->profile.target.arch);
  spn_err_t err = embed_files(s.mem, c, embed, &embedder);
  spn_cc_embed_ctx_free(&embedder);
  sp_mem_end_scratch(s);
  return err;
}
