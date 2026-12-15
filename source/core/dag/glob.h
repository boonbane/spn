#ifndef SPN_DAG_GLOB_H
#define SPN_DAG_GLOB_H

#include "sp.h"
#include "spn/core.h"
#include "dag/types.h"

spn_err_t si_dag_glob(sp_mem_t mem, const spn_path_roots_t* roots, spn_path_t pattern, si_da(spn_path_t) exclude, spn_dag_glob_result_t* result);

#endif
