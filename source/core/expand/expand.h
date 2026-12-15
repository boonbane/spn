#ifndef SPN_EXPAND_EXPAND_H
#define SPN_EXPAND_EXPAND_H

#include "sp.h"
#include "spn/core.h"
#include "dag/types.h"

spn_err_t si_on_expand(const si_dag_ctx_t* c, void* user_data);
spn_err_t si_expand(spn_dag_build_t* build, spn_dag_action_id_t id);

#endif
