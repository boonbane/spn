#ifndef SPN_EXPAND_TYPES_H
#define SPN_EXPAND_TYPES_H

#include "sp.h"
#include "array/array.h"
#include "dag/types.h"
#include "graph/build.h"
#include "unit/types.h"

typedef struct {
  spn_compile_unit_t unit;
  spn_dag_artifact_id_t artifact;
} si_expanded_t;

struct si_expansion {
  sp_mem_t mem;
  spn_target_unit_t* target;
  si_compile_edges_t edges;
  si_da(spn_dag_action_id_t) receivers;
  spn_dag_artifact_id_t output;
  si_da(si_expanded_t) objects;
};

#endif
