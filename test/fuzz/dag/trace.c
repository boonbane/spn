#include "fuzz.h"
#include "sim/sim.h"
#include "paths/paths.h"
#include "io/io.h"
#include "thread_pool/thread_pool.h"

#define store_dir   ((spn_path_t) { .root = SPN_PATH_ROOT_NONE, .sub = sp_str_lit("/store") })
#define cache_dir   ((spn_path_t) { .root = SPN_PATH_ROOT_NONE, .sub = sp_str_lit("/cache") })
#define pathset_dir ((spn_path_t) { .root = SPN_PATH_ROOT_NONE, .sub = sp_str_lit("/manifests") })
#define scratch_dir ((spn_path_t) { .root = SPN_PATH_ROOT_NONE, .sub = sp_str_lit("/scratch") })
#define hints_file  ((spn_path_t) { .root = SPN_PATH_ROOT_NONE, .sub = sp_str_lit("/files") })

typedef struct {
  sp_mem_t mem;
  sp_sim_t* sim;
  const fz_universe_t* u;
  spn_path_roots_t roots;
  sp_fuzz_prng_t schedule;
  sp_dag_model_t model;
  u64 last_sys;
} world_t;

static fz_run_report_t* run_world(world_t* w, fz_report_t* report, fz_lowered_t* low) {
  sp_mem_t mem = w->mem;
  sp_da_push(report->runs, ((fz_run_report_t) {
    .execs = sp_da_new(mem, fz_exec_row_t),
    .outputs = sp_da_new(mem, fz_bytes_row_t),
    .orders = sp_da_new(mem, fz_order_row_t),
  }));
  fz_run_report_t* result = sp_da_back(report->runs);
  fz_lower(low, mem, w->u, &w->roots);

  spn_dag_store_t store = sp_zero;
  spn_dag_store_init(&store, (spn_dag_store_config_t) {
    .kind = SPN_DAG_STORE_FILESYSTEM,
    .mem = mem,
    .roots = &w->roots,
    .dir = store_dir,
  });
  spn_dag_file_cache_t files = sp_zero;
  spn_dag_file_cache_init(&files, mem, &w->roots);
  spn_dag_file_cache_load(&files, hints_file);
  spn_dag_action_cache_t cache = sp_zero;
  spn_dag_action_cache_init(&cache, mem, &w->roots, cache_dir);
  spn_dag_obs_table_t discovery = sp_zero;
  spn_dag_obs_table_init(&discovery, mem, &w->roots, pathset_dir);

  spn_dag_run_t run = {
    .g = low->g,
    .mem = mem,
    .files = &files,
    .cache = &cache,
    .store = &store,
    .discovery = &discovery,
    .scratch = scratch_dir,
  };

  u64 sys = w->sim->syscalls;
  u64 points = w->sim->fail_points;
  u64 faults = w->sim->faults;
  if (w->u->profile.run_ex) {
    sp_mem_arena_marker_t s = sp_mem_begin_scratch();
    result->err = spn_dag_run_begin(&run, s.mem);
    if (!result->err) {
      u64 actions = sp_da_size(w->u->graph.actions);
      spn_dag_id_t* bag = sp_alloc_n(s.mem, spn_dag_id_t, actions ? actions : 1);
      u64 bagged = 0;
      while (true) {
        bool fire = bagged && sp_fuzz_below(&w->schedule, 2);
        if (!fire) {
          spn_dag_id_t next = spn_dag_run_next(&run);
          if (next.occupied) {
            bag[bagged++] = next;
            continue;
          }
          if (!bagged) {
            break;
          }
        }
        u64 pick = sp_fuzz_below(&w->schedule, bagged);
        spn_dag_id_t id = bag[pick];
        bag[pick] = bag[--bagged];
        spn_dag_run_attempt(&run, id);
        spn_dag_run_complete(&run, id);
      }
      result->err = spn_dag_run_end(&run);
    }
    sp_mem_end_scratch(s);
  }
  else {
    spn_thread_pool_t pool = sp_zero;
    spn_thread_pool_init(&pool, mem, (spn_thread_pool_config_t) sp_zero);
    result->err = spn_dag_run(&run, &pool);
    spn_thread_pool_deinit(&pool);
  }
  spn_dag_file_cache_flush(&files, hints_file);

  w->last_sys = w->sim->syscalls - sys;
  result->points = w->sim->fail_points - points;
  result->fired = w->sim->faults - faults;
  result->crashed = w->sim->crashed;
  return result;
}

static bool outputs_match(world_t* w, sp_da(fz_bytes_row_t)* rows) {
  bool match = true;
  sp_da_for(w->u->outputs, it) {
    u64 artifact = w->u->outputs[it];
    fz_bytes_row_t row = {
      .artifact = artifact,
      .want = w->model.files[artifact].bytes,
    };
    sp_fs_read(w->mem, fz_artifact_sim_path(w->mem, w->u, artifact), &row.got);
    match = match && sp_str_equal(row.want, row.got);
    sp_da_push(*rows, row);
  }
  return match;
}

static fz_err_t check_run(world_t* w, fz_report_t* report) {
  u64 actions = sp_da_size(w->u->graph.actions);
  bool* executed = sp_alloc_n(w->mem, bool, actions ? actions : 1);
  sp_dag_model_run(&w->model, executed);

  fz_lowered_t low = sp_zero;
  fz_run_report_t* run = run_world(w, report, &low);
  must(!run->err, FZ_ERR_RUN_FAILED);

  sp_for(at, actions) {
    sp_da_push(run->execs, ((fz_exec_row_t) { .action = at, .executed = executed[at], .execs = low.execs[at] }));
  }
  bool settled = outputs_match(w, &run->outputs);
  sp_da_for(low.orders, it) {
    sp_da_push(run->orders, ((fz_order_row_t) {
      .action = low.orders[it].action,
      .artifact = low.orders[it].artifact,
      .want = w->model.files[low.orders[it].artifact].bytes,
      .got = low.orders[it].bytes,
    }));
  }

  sp_da_for(run->execs, it) {
    must(run->execs[it].execs || !run->execs[it].executed, FZ_ERR_EXEC_MISSING);
    must(run->execs[it].execs == run->execs[it].executed, FZ_ERR_EXEC_SPURIOUS);
  }
  must(settled, FZ_ERR_STALE_OUTPUT);
  sp_da_for(run->orders, it) {
    must(sp_str_equal(run->orders[it].want, run->orders[it].got), FZ_ERR_ORDER);
  }
  return FZ_OK;
}

static fz_err_t recover(world_t* w, fz_fault_t fault, fz_report_t* report) {
  switch (fault.kind) {
    case FZ_FAULT_NONE: {
      break;
    }
    case FZ_FAULT_EIO: {
      sp_sim_fault_eio(w->sim, fault.eio.seed, fault.eio.rate);
      break;
    }
    case FZ_FAULT_AT: {
      sp_sim_fault_at(w->sim, fault.nth);
      break;
    }
    case FZ_FAULT_FROM: {
      sp_sim_fault_from(w->sim, fault.nth);
      break;
    }
    case FZ_FAULT_CRASH: {
      sp_sim_fault_crash(w->sim, 1 + fault.entropy % sp_max(w->last_sys, 256));
      break;
    }
  }
  fz_lowered_t faulted = sp_zero;
  run_world(w, report, &faulted);
  sp_sim_fault_clear(w->sim);
  sp_sim_crash_restore(w->sim);

  u64 actions = sp_da_size(w->u->graph.actions);
  bool* executed = sp_alloc_n(w->mem, bool, actions ? actions : 1);
  sp_dag_model_run(&w->model, executed);

  fz_lowered_t recovered = sp_zero;
  fz_run_report_t* run = run_world(w, report, &recovered);
  must(!run->err, FZ_ERR_RUN_FAILED);
  must(outputs_match(w, &run->outputs), FZ_ERR_STALE_OUTPUT);

  fz_lowered_t settled = sp_zero;
  run = run_world(w, report, &settled);
  must(!run->err, FZ_ERR_RUN_FAILED);
  sp_for(at, actions) {
    sp_da_push(run->execs, ((fz_exec_row_t) { .action = at, .execs = settled.execs[at] }));
  }
  sp_da_for(run->execs, it) {
    must(!run->execs[it].execs, FZ_ERR_UNSETTLED);
  }
  must(outputs_match(w, &run->outputs), FZ_ERR_STALE_OUTPUT);
  return FZ_OK;
}

static fz_err_t play(sp_mem_t mem, sp_sim_t* sim, const fz_universe_t* u, const fz_trace_t* trace, fz_fault_t fault, sp_fuzz_prng_t schedule, fz_report_t* report) {
  const sp_dag_model_graph_t* graph = &u->graph;
  world_t w = {
    .mem = mem,
    .sim = sim,
    .u = u,
    .schedule = schedule,
  };

  sp_fs_create_dir(sp_str_lit("/src"));
  sp_fs_create_dir(sp_str_lit("/out"));
  sp_fs_create_dir(sp_str_lit("/scratch"));
  sp_fs_create_dir(sp_str_lit("/gone"));
  spn_path_roots_set(&w.roots, mem, SPN_PATH_ROOT_PROJECT, sp_path_from_str(sp_str_lit("/out")));
  spn_path_roots_set(&w.roots, mem, SPN_PATH_ROOT_STORAGE, sp_path_from_str(sp_str_lit("/src")));

  sp_dag_model_init(&w.model, mem, graph);
  sp_da_for(graph->artifacts, it) {
    sp_str_t bytes = fz_content(mem, u->contents[it]);
    switch (graph->artifacts[it].kind) {
      case SP_DAG_MODEL_VALUE: {
        w.model.files[it] = (sp_dag_model_file_t) { .present = true, .bytes = bytes };
        break;
      }
      case SP_DAG_MODEL_SOURCE: {
        w.model.files[it] = (sp_dag_model_file_t) { .present = true, .bytes = bytes };
        sp_fs_write(fz_artifact_sim_path(mem, u, it), bytes, SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms);
        break;
      }
      case SP_DAG_MODEL_OUTPUT: {
        break;
      }
    }
  }

  if (u->cyclic) {
    fz_lowered_t low = sp_zero;
    must(run_world(&w, report, &low)->err, FZ_ERR_RUN_CYCLIC);
    return FZ_OK;
  }

  u64 runs = 0;
  sp_da_for(trace->steps, st) {
    const fz_step_t* step = &trace->steps[st];
    sp_sim_advance(sim, step->tick);
    switch (step->kind) {
      case FZ_STEP_MUTATE:
      case FZ_STEP_REVERT: {
        sp_str_t bytes = fz_content(mem, step->content);
        w.model.files[step->artifact] = (sp_dag_model_file_t) { .present = true, .bytes = bytes };
        sp_fs_write(fz_artifact_sim_path(mem, u, step->artifact), bytes, SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms);
        break;
      }
      case FZ_STEP_TOUCH: {
        sp_sim_touch(sim, fz_artifact_sim_path(mem, u, step->artifact));
        break;
      }
      case FZ_STEP_DELETE: {
        w.model.files[step->artifact] = (sp_dag_model_file_t) sp_zero;
        sp_fs_remove_file(fz_artifact_sim_path(mem, u, step->artifact));
        break;
      }
      case FZ_STEP_PHANTOM: {
        sp_dag_model_file_t* phantom = &w.model.phantoms[step->artifact];
        sp_str_t path = fz_phantom_sim_path(mem, step->artifact);
        if (phantom->present) {
          *phantom = (sp_dag_model_file_t) sp_zero;
          sp_fs_remove_file(path);
        }
        else {
          *phantom = (sp_dag_model_file_t) { .present = true, .bytes = fz_content(mem, step->content) };
          sp_fs_write(path, phantom->bytes, SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms);
        }
        break;
      }
      case FZ_STEP_FORGET: {
        sp_da_clear(w.model.pathsets);
        sp_fs_remove_dir_at(spn_path_at(&w.roots, pathset_dir));
        break;
      }
      case FZ_STEP_BLOB: {
        if (sp_da_empty(w.model.blobs)) {
          break;
        }
        u64 pick = step->entropy % sp_da_size(w.model.blobs);
        sp_dag_model_blob_t blob = w.model.blobs[pick];
        w.model.blobs[pick] = *sp_da_back(w.model.blobs);
        sp_da_pop(w.model.blobs);

        spn_dag_store_t store = sp_zero;
        spn_dag_store_init(&store, (spn_dag_store_config_t) {
          .kind = SPN_DAG_STORE_FILESYSTEM,
          .mem = mem,
          .roots = &w.roots,
          .dir = store_dir,
        });
        spn_path_t path = sp_zero;
        must(!spn_dag_store_locate(&store, mem, spn_dag_digest(blob.bytes.data, blob.bytes.len), fz_output_name(mem, blob.artifact), &path), FZ_ERR_MISSING_BLOB);
        sp_fs_remove_file_at(spn_path_at(&w.roots, path));
        break;
      }
      case FZ_STEP_EVICT: {
        if (sp_da_empty(w.model.entries)) {
          break;
        }
        u64 pick = step->entropy % sp_da_size(w.model.entries);
        sp_dag_model_entry_t entry = w.model.entries[pick];
        w.model.entries[pick] = *sp_da_back(w.model.entries);
        sp_da_pop(w.model.entries);

        const sp_dag_model_action_t* action = &graph->actions[entry.action];
        fz_lowered_t low = sp_zero;
        fz_lower(&low, mem, u, &w.roots);
        spn_dag_artifact_state_t* states = sp_alloc_n(mem, spn_dag_artifact_state_t, sp_da_size(graph->artifacts));
        sp_da_for(action->consumes, it) {
          states[action->consumes[it]].digest = spn_dag_digest(entry.consumed[it].data, entry.consumed[it].len);
        }
        spn_dag_digest_t key = spn_dag_weak_key(low.g, states, low.actions[entry.action]);
        if (action->discover) {
          sp_da(spn_dag_obs_t) rows = sp_da_new(mem, spn_dag_obs_t);
          sp_da(sp_str_t) paths = sp_da_new(mem, sp_str_t);
          sp_da_for(action->obs, it) {
            sp_dag_model_obs_t obs = action->obs[it];
            sp_da_push(paths, obs.probe ? fz_phantom_sim_path(mem, obs.phantom) : fz_artifact_sim_path(mem, u, obs.artifact));
            sp_da_push(rows, ((spn_dag_obs_t) {
              .kind = entry.observed[it].present ? SPN_DAG_OBS_FILE : SPN_DAG_OBS_ABSENT,
              .path = spn_path_make(&w.roots, paths[it]),
            }));
          }
          spn_dag_obs_canonicalize(rows);
          spn_dag_digest_t* digests = sp_alloc_n(mem, spn_dag_digest_t, sp_da_size(rows) ? sp_da_size(rows) : 1);
          sp_da_for(rows, rt) {
            sp_da_for(action->obs, it) {
              if (entry.observed[it].present && spn_path_equal(rows[rt].path, spn_path_make(&w.roots, paths[it]))) {
                digests[rt] = spn_dag_digest(entry.observed[it].bytes.data, entry.observed[it].bytes.len);
              }
            }
          }
          key = spn_dag_strong_key(&w.roots, key, rows, digests, (u32)sp_da_size(rows));
        }

        spn_dag_action_cache_t cache = sp_zero;
        spn_dag_action_cache_init(&cache, mem, &w.roots, cache_dir);
        must(spn_dag_action_cache_remove(&cache, key), FZ_ERR_MISSING_ENTRY);
        break;
      }
      case FZ_STEP_RUN: {
        if (fault.kind != FZ_FAULT_NONE && fault.run == runs) {
          return recover(&w, fault, report);
        }
        try(check_run(&w, report));
        runs++;
        break;
      }
      case FZ_STEP_COUNT: {
        break;
      }
    }
  }

  return FZ_OK;
}

static fz_err_t simulate(sp_mem_t mem, const fz_universe_t* u, const fz_trace_t* trace, fz_fault_t fault, sp_fuzz_prng_t schedule, fz_report_t* report) {
  *report = (fz_report_t) {
    .fault = fault,
    .runs = sp_da_new(mem, fz_run_report_t),
  };
  sp_sim_t sim = sp_zero;
  sp_sim_init(&sim, mem);
  sim.granularity = u->profile.granularity;
  sim.autotick = 0;
  sp_sim_install(&sim);
  fz_err_t err = play(mem, &sim, u, trace, fault, schedule, report);
  sp_sim_remove(&sim);
  return err;
}

fz_err_t fz_run_trace(sp_mem_t mem, sp_fuzz_prng_t* prng, const fz_universe_t* u, const fz_trace_t* trace, fz_report_t* report) {
  sp_fuzz_prng_t schedule = { .state = sp_fuzz_next(prng) };
  return simulate(mem, u, trace, trace->fault, schedule, report);
}

fz_err_t fz_run_sweep(sp_mem_t mem, sp_fuzz_prng_t* prng, const fz_universe_t* u, const fz_trace_t* trace, fz_report_t* report) {
  sp_fuzz_prng_t schedule = { .state = sp_fuzz_next(prng) };
  try(simulate(mem, u, trace, (fz_fault_t) sp_zero, schedule, report));

  u64 runs = sp_da_size(report->runs);
  u64* points = sp_alloc_n(mem, u64, runs ? runs : 1);
  sp_for(run, runs) {
    points[run] = report->runs[run].points;
  }

  static const fz_fault_kind_t kinds [] = { FZ_FAULT_AT, FZ_FAULT_FROM };
  sp_for(run, runs) {
    for (u64 nth = 1; nth <= points[run]; nth++) {
      sp_carr_for(kinds, kt) {
        try(simulate(mem, u, trace, (fz_fault_t) { .kind = kinds[kt], .run = run, .nth = nth }, schedule, report));
      }
    }
  }
  return FZ_OK;
}
