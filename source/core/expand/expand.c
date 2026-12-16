#include "ctx/types.h"
#include "spn/errors.h"
#include "unit/types.h"

#include "dag/dag.h"
#include "dag/glob.h"
#include "dag/node.h"
#include "error/error.h"
#include "expand/expand.h"
#include "expand/types.h"
#include "graph/dag.h"
#include "hash_table/hash_table.h"
#include "ordered_map.h"
#include "paths/paths.h"
#include "unit/unit.h"

static spn_err_t expand(sp_mem_t mem, const si_dag_ctx_t* c, si_expansion_t* expansion) {
  spn_target_unit_t* target = expansion->target;

  si_ht(spn_path_t, bool) seen = SP_NULLPTR;
  si_da_for_value(target->objects, object) {
    if (object->base.kind == SPN_PATH_BASE_NODE) {
      si_ht_insert_ex(mem, seen, object->file, true, spn_path_on_hash, spn_path_on_compare);
    }
  }

  si_da_for_value(target->node_globs, source) {
    spn_dag_glob_result_t glob = sp_zero;
    spn_err_t err = si_dag_glob(mem, c->roots, source.path, source.exclude, &glob);
    if (err || si_da_empty(glob.matches)) {
      spn_err_emit(&spn, (spn_err_union_t) {
        .kind = err ? SPN_ERR_TARGET_SOURCE_GLOB : SPN_ERR_TARGET_SOURCE_EMPTY,
        .target_source = {
          .pkg = target->pkg->pkg.manifest->name.str,
          .name = target->target->info->name.str,
          .source = spn_path_str(c->roots, spn.events->mem, source.path),
        },
      });
      return SPN_ERR_DAG_ACTION;
    }

    si_da_for_value(glob.matches, match) {
      if (si_ht_getp(seen, match.path)) {
        continue;
      }
      spn_path_t file = spn_path_copy(expansion->mem, match.path);
      si_ht_insert_ex(mem, seen, file, true, spn_path_on_hash, spn_path_on_compare);
      si_da_push(expansion->mem, expansion->objects, ((si_expanded_t) {
        .unit = {
          .target = target,
          .lang = source.lang,
          .name = si_object_name(expansion->mem, target, file),
          .file = file,
          .base = source.base,
        },
      }));
    }
  }

  sp_io_file_writer_t writer = sp_zero;
  if (sp_io_file_writer_from_path_at(&writer, si_dag_output_at(c, expansion->output))) {
    return SPN_ERR_DAG_OUTPUT_WRITE;
  }
  u8 buffer [65536] = sp_zero;
  sp_io_writer_set_buffer(&writer.base, buffer, sizeof(buffer));
  si_da_for_ptr(expansion->objects, expanded) {
    sp_io_write_str(&writer.base, spn_path_str(c->roots, mem, expanded->unit.file), SP_NULLPTR);
    sp_io_write_c8(&writer.base, '\n');
  }
  sp_io_file_writer_close(&writer);
  return SPN_OK;
}

spn_err_t si_on_expand(const si_dag_ctx_t* c, void* user_data) {
  sp_mem_arena_marker_t s = sp_mem_begin_scratch();
  spn_err_t err = expand(s.mem, c, (si_expansion_t*)user_data);
  sp_mem_end_scratch(s);
  return err;
}

spn_err_t si_expand(spn_dag_build_t* b, spn_dag_action_id_t id) {
  si_expansion_t** found = si_om_get(b->expansions, id);
  if (!found) {
    return SPN_OK;
  }

  si_expansion_t* expansion = *found;
  si_da_for_ptr(expansion->objects, expanded) {
    spn_try(si_dag_build_add_compile(b, &expansion->edges, &expanded->unit, &expanded->artifact));
    si_da_for_value(expansion->receivers, receiver) {
      spn_dag_action_add_input(b->graph, receiver, expanded->artifact);
    }
  }
  return SPN_OK;
}
