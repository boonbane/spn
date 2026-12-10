#ifndef SPN_FUZZ_DAG_H
#define SPN_FUZZ_DAG_H

#include "sp.h"

#include "fuzz/fuzz.h"
#include "dag/dag.h"
#include "dag/run.h"
#include "dag/node.h"
#include "dag/model.h"
#include "sim/sim.h"

typedef struct spn_cg_fuzz_graph spn_cg_fuzz_graph_t;

typedef struct {
  const c8* name;
  const c8* summary;
  u64 iters;
  u32 errs;
  sp_str_t (*err_str)(u32 err);
  u32 (*run)(sp_mem_t mem, sp_fuzz_prng_t prng, u64 iter);
} sp_fuzz_desc_t;

s32      sp_fuzz_main(s32 num_args, c8** args, const sp_fuzz_desc_t* desc);
sp_str_t sp_fuzz_render_path();
bool     sp_fuzz_sweep();
sp_str_t sp_fuzz_repro_args(sp_mem_t mem, u64 iter);

const spn_cg_fuzz_graph_t* sp_fuzz_graph();

typedef struct {
  u64 actions;
  u64 small_actions;
  u64 sources;
  u64 produces;
  u64 phantoms;
  u64 obs;
} fz_limits_t;

typedef enum {
  FZ_OK = 0,
  FZ_ERR_RUN_FAILED,
  FZ_ERR_RUN_CYCLIC,
  FZ_ERR_EXEC_MISSING,
  FZ_ERR_EXEC_SPURIOUS,
  FZ_ERR_STALE_OUTPUT,
  FZ_ERR_ORDER,
  FZ_ERR_MISSING_ENTRY,
  FZ_ERR_MISSING_BLOB,
  FZ_ERR_UNSETTLED,
  FZ_ERR_COUNT,
} fz_err_t;

typedef enum {
  FZ_STEP_RUN,
  FZ_STEP_MUTATE,
  FZ_STEP_TOUCH,
  FZ_STEP_REVERT,
  FZ_STEP_DELETE,
  FZ_STEP_PHANTOM,
  FZ_STEP_FORGET,
  FZ_STEP_BLOB,
  FZ_STEP_EVICT,
  FZ_STEP_COUNT,
} fz_step_kind_t;

typedef struct {
  fz_step_kind_t kind;
  u64 artifact;
  u64 content;
  u64 entropy;
  u64 tick;
} fz_step_t;

typedef enum {
  FZ_FAULT_NONE,
  FZ_FAULT_EIO,
  FZ_FAULT_AT,
  FZ_FAULT_FROM,
  FZ_FAULT_CRASH,
} fz_fault_kind_t;

typedef struct {
  fz_fault_kind_t kind;
  u64 run;
  union {
    struct {
      u64 seed;
      u64 rate;
    } eio;
    u64 nth;
    u64 entropy;
  };
} fz_fault_t;

typedef struct {
  sp_da(fz_step_t) steps;
  fz_fault_t fault;
} fz_trace_t;

typedef struct {
  fz_limits_t limits;
  u64 action_count;
  u64 source_count;
  u64 value_count;
  u64 content_count;
  u64 identity_count;
  u64 density;
  u64 out_degree;
  u64 produce_count;
  u64 discover_pct;
  u64 obs_count;
  u64 absent_pct;
  u64 obs_output_pct;
  u64 order_pct;
  u64 back_density;
  u64 steps;
  u64 granularity;
  u64 step_weights [FZ_STEP_COUNT];
  bool run_ex;
  bool big;
} fz_profile_t;

typedef struct {
  fz_profile_t profile;
  sp_dag_model_graph_t graph;
  sp_da(u64) contents;
  sp_da(u64) outputs;
  bool cyclic;
} fz_universe_t;

typedef struct {
  u64 action;
  u64 artifact;
  sp_str_t bytes;
} fz_order_t;

typedef struct {
  const fz_universe_t* u;
  spn_dag_t* g;
  sp_mem_t mem;
  sp_da(spn_dag_id_t) artifacts;
  sp_da(spn_dag_id_t) actions;
  sp_da(u64) execs;
  sp_da(fz_order_t) orders;
} fz_lowered_t;

typedef struct {
  u64 action;
  bool executed;
  u64 execs;
} fz_exec_row_t;

typedef struct {
  u64 artifact;
  sp_str_t want;
  sp_str_t got;
} fz_bytes_row_t;

typedef struct {
  u64 action;
  u64 artifact;
  sp_str_t want;
  sp_str_t got;
} fz_order_row_t;

typedef struct {
  spn_err_t err;
  u64 fired;
  u64 points;
  bool crashed;
  sp_da(fz_exec_row_t) execs;
  sp_da(fz_bytes_row_t) outputs;
  sp_da(fz_order_row_t) orders;
} fz_run_report_t;

typedef struct {
  fz_fault_t fault;
  sp_da(fz_run_report_t) runs;
} fz_report_t;

#define try(expr) do { fz_err_t __err = (expr); if (__err) return __err; } while (0)
#define must(expr, err) do { if (!(expr)) return err; } while (0)

sp_str_t fz_err_to_str(fz_err_t err);

sp_str_t fz_artifact_path(sp_mem_t mem, const fz_universe_t* u, u64 artifact);
sp_str_t fz_artifact_sim_path(sp_mem_t mem, const fz_universe_t* u, u64 artifact);
sp_str_t fz_phantom_path(sp_mem_t mem, u64 phantom);
sp_str_t fz_phantom_sim_path(sp_mem_t mem, u64 phantom);
sp_str_t fz_content(sp_mem_t mem, u64 content);
sp_str_t fz_output_name(sp_mem_t mem, u64 artifact);

fz_limits_t   fz_gen_limits(const spn_cg_fuzz_graph_t* graph);
fz_profile_t  fz_gen_profile(sp_fuzz_prng_t* prng, fz_limits_t limits);
fz_universe_t fz_gen_universe(sp_mem_t mem, sp_fuzz_prng_t* prng, fz_profile_t profile);
fz_trace_t    fz_gen_trace(sp_mem_t mem, sp_fuzz_prng_t* prng, const fz_universe_t* u);

void     fz_lower(fz_lowered_t* low, sp_mem_t mem, const fz_universe_t* u, const spn_path_roots_t* roots);
fz_err_t fz_run_trace(sp_mem_t mem, sp_fuzz_prng_t* prng, const fz_universe_t* u, const fz_trace_t* trace, fz_report_t* report);
fz_err_t fz_run_sweep(sp_mem_t mem, sp_fuzz_prng_t* prng, const fz_universe_t* u, const fz_trace_t* trace, fz_report_t* report);

void     fz_render_mermaid(sp_io_writer_t* io, const fz_universe_t* u);
sp_str_t fz_render_iteration(sp_mem_t mem, sp_str_t root, const fz_universe_t* u, const fz_trace_t* trace, u64 iter);
void     fz_render_journal(sp_io_writer_t* io, const fz_universe_t* u, const fz_trace_t* trace, u64 iter, const fz_report_t* report);

#endif
