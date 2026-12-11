#ifndef SPN_FUZZ_DAG_SIMULATE_H
#define SPN_FUZZ_DAG_SIMULATE_H

#include "sp.h"

#include "array/array.h"
#include "dag/model.h"
#include "fuzz/fuzz.h"

typedef enum {
  OK = 0,
  ERR_RUN_FAILED,
  ERR_RUN_CYCLIC,
  ERR_STALE_OUTPUT,
  ERR_ORDER,
  ERR_EXEC_SPURIOUS,
  ERR_COUNT,
} err_t;

typedef enum {
  STEP_RUN,
  STEP_MUTATE,
  STEP_TOUCH,
  STEP_REVERT,
  STEP_DELETE,
  STEP_PHANTOM,
  STEP_FORGET,
  STEP_BLOB,
  STEP_EVICT,
  STEP_MEMBER,
  STEP_COUNT,
} step_kind_t;

typedef enum {
  FAULT_NONE,
  FAULT_EIO,
  FAULT_AT,
  FAULT_FROM,
  FAULT_CRASH,
} fault_kind_t;

typedef struct {
  fault_kind_t kind;
  union {
    struct {
      u64 seed;
      u64 rate;
    } eio;
    u64 nth;
    u64 entropy;
  };
} fault_t;

typedef struct {
  step_kind_t kind;
  u64 artifact;
  u64 content;
  u64 entropy;
  u64 tick;
  fault_t fault;
} step_t;

typedef struct {
  sp_dag_model_graph_t graph;
  si_da(u64) contents;
  bool cyclic;
  si_da(step_t) steps;
  u64 granularity;
  bool run_ex;
  sp_fuzz_prng_t schedule;
} scenario_t;

err_t simulate(sp_mem_t mem, const scenario_t* scenario, si_da(u64)* points);

#endif
