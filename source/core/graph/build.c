#include "sp.h"
#include "macro/macro.h"
#include "cc.h"
#include "ctx/types.h"
#include "spn/core.h"
#include "event/types.h"
#include "core/types.h"
#include "unit/types.h"

#include "compiler/driver.h"
#include "dag/node.h"
#include "enum/enum.h"
#include "event/event.h"
#include "expand/types.h"
#include "paths/paths.h"
#include "pkg/types.h"
#include "session/session.h"
#include "unit/unit.h"
#include "graph/build.h"
#include "toolchain/linker.h"
#include "profile/types.h"

si_da(spn_path_t) si_dag_build_paths(sp_mem_t mem, const si_dag_ctx_t* c, si_da(spn_dag_artifact_id_t) ids) {
  si_da(spn_path_t) paths = sp_zero;
  si_da_for(ids, it) {
    si_da_push(mem, paths, si_dag_resolve_input(c, ids[it]));
  }
  return paths;
}

si_da(spn_path_t) si_dag_build_object_paths(sp_mem_t mem, const si_dag_ctx_t* c, si_da(spn_dag_artifact_id_t) ids, const si_expansion_t* expansion) {
  si_da(spn_path_t) paths = si_dag_build_paths(mem, c, ids);
  if (expansion) {
    si_da_for_ptr(expansion->objects, expanded) {
      si_da_push(mem, paths, si_dag_resolve_input(c, expanded->artifact));
    }
  }
  return paths;
}
