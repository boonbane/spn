#ifndef SPN_GRAPH_BUILD_H
#define SPN_GRAPH_BUILD_H

#include "dag/types.h"
#include "spn/events.h"
#include "unit/types.h"

typedef enum {
  SPN_DAG_BUILD_OBJECTS_DIRECT,
  SPN_DAG_BUILD_OBJECTS_RSP,
} spn_dag_build_objects_kind_t;

typedef struct {
  spn_dag_build_objects_kind_t kind;
  union {
    si_da(spn_dag_artifact_id_t) ids;
    spn_dag_artifact_id_t rsp;
  };
  const si_expansion_t* expansion;
} spn_dag_build_objects_t;

typedef struct {
  spn_dag_artifact_id_t libc;
  spn_dag_artifact_id_t header;
  si_da(spn_dag_artifact_id_t) needs;
} si_compile_edges_t;

si_da(spn_path_t)   si_dag_build_paths(sp_mem_t mem, const si_dag_ctx_t* c, si_da(spn_dag_artifact_id_t) ids);
si_da(spn_path_t)   si_dag_build_object_paths(sp_mem_t mem, const si_dag_ctx_t* c, si_da(spn_dag_artifact_id_t) ids, const si_expansion_t* expansion);

#endif
