#include "fuzz.h"
#include "sim/sim.h"
#include "paths/paths.h"
#include "io/io.h"
#include "thread_pool/thread_pool.h"

typedef struct {
  sp_mem_t mem;
  sp_sim_t* sim;
  spn_dag_store_t store;
  spn_dag_file_cache_t files;
  spn_dag_action_cache_t cache;
  spn_dag_obs_table_t discovery;
  spn_path_roots_t roots;
  sp_fuzz_prng_t schedule;
  fz_state_t state;
  u64 last_sys;
  u64 runs;
  const fz_sweep_t* sweep;
  fz_journal_t* j;
} world_t;

static void reboot_world(world_t* w) {
  spn_dag_store_init(&w->store, (spn_dag_store_config_t) {
    .kind = SPN_DAG_STORE_FILESYSTEM,
    .mem = w->mem,
    .roots = &w->roots,
    .dir = { .root = SPN_PATH_ROOT_NONE, .sub = sp_str_lit("/store") },
  });
  spn_dag_file_cache_init(&w->files, w->mem, &w->roots);
  spn_dag_action_cache_init(&w->cache, w->mem, &w->roots, (spn_path_t) { .root = SPN_PATH_ROOT_NONE, .sub = sp_str_lit("/cache") });
  spn_dag_obs_table_init(&w->discovery, w->mem, &w->roots, (spn_path_t) { .root = SPN_PATH_ROOT_NONE, .sub = sp_str_lit("/manifests") });
}

static void init_world(world_t* w, sp_mem_t mem, sp_sim_t* sim, fz_universe_t* u, sp_fuzz_prng_t schedule, const fz_sweep_t* sweep, fz_journal_t* j) {
  sp_fs_create_dir(sp_str_lit("/src"));
  sp_fs_create_dir(sp_str_lit("/out"));
  sp_fs_create_dir(sp_str_lit("/scratch"));
  sp_fs_create_dir(sp_str_lit("/gone"));

  w->mem = mem;
  w->sim = sim;
  spn_path_roots_set(&w->roots, mem, SPN_PATH_ROOT_PROJECT, sp_path_from_str(sp_str_lit("/out")));
  spn_path_roots_set(&w->roots, mem, SPN_PATH_ROOT_STORAGE, sp_path_from_str(sp_str_lit("/src")));

  u64 artifacts = sp_da_size(u->artifacts);
  w->state.contents = sp_alloc_n(mem, u64, artifacts);
  sp_da_for(u->artifacts, it) {
    w->state.contents[it] = u->artifacts[it].content;
  }
  w->state.phantoms = sp_alloc_n(mem, fz_phantom_t, u->profile.limits.phantoms);
  sp_mem_zero(w->state.phantoms, u->profile.limits.phantoms * sizeof(fz_phantom_t));
  w->sweep = sweep;
  w->schedule = schedule;

  reboot_world(w);

  w->j = j;
  if (j) {
    j->sim = sim;
  }
}

static spn_err_t run_world(world_t* w, fz_universe_t* u, fz_lowered_t* low) {
  low->run = (spn_dag_run_t) {
    .g = low->g,
    .mem = low->mem,
    .files = &w->files,
    .cache = &w->cache,
    .store = &w->store,
    .discovery = &w->discovery,
    .scratch = { .root = SPN_PATH_ROOT_NONE, .sub = sp_str_lit("/scratch") },
  };
  if (!u->profile.run_ex) {
    spn_thread_pool_t pool = sp_zero;
    spn_thread_pool_init(&pool, low->mem, (spn_thread_pool_config_t) sp_zero);
    spn_err_t err = spn_dag_run(&low->run, &pool);
    spn_thread_pool_deinit(&pool);
    return err;
  }

  sp_mem_arena_marker_t s = sp_mem_begin_scratch();
  spn_err_t err = spn_dag_run_begin(&low->run, s.mem);
  if (err) {
    sp_mem_end_scratch(s);
    return err;
  }

  u64 actions = sp_da_size(u->actions);
  spn_dag_id_t* bag = sp_alloc_n(s.mem, spn_dag_id_t, actions ? actions : 1);
  u64 bagged = 0;
  while (true) {
    bool fire = bagged && sp_fuzz_below(&w->schedule, 2);
    if (!fire) {
      spn_dag_id_t next = spn_dag_run_next(&low->run);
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
    spn_dag_run_attempt(&low->run, id);
    spn_dag_run_complete(&low->run, id);
  }

  err = spn_dag_run_end(&low->run);
  sp_mem_end_scratch(s);
  return err;
}

static void write_source(sp_mem_t mem, fz_universe_t* u, fz_state_t* state, u64 artifact) {
  sp_fs_write(fz_artifact_sim_path(mem, u, artifact), fz_content(mem, state->contents[artifact]), SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms);
}

static fz_err_t trace_check_run(sp_mem_t mem, fz_universe_t* u, world_t* w, fz_step_t* step) {
  spn_dag_file_cache_invalidate_all(&w->files);

  fz_lowered_t low = sp_zero;
  fz_lower(&low, mem, u, &w->roots);
  low.model = &w->state;
  low.journal = w->j;

  // @rip fuzz: each action's keys, hit or miss and output bytes were predicted here, from a copy of the stores that the run's trace events kept in step

  switch (step->kind) {
    case FZ_STEP_EIO: {
      sp_sim_fault_eio(w->sim, step->entropy, step->rate);
      break;
    }
    case FZ_STEP_CRASH: {
      sp_sim_fault_crash(w->sim, 1 + step->entropy % sp_max(w->last_sys, 256));
      break;
    }
    default: {
      break;
    }
  }
  if (w->sweep->run == w->runs) {
    switch (w->sweep->kind) {
      case FZ_SWEEP_AT: {
        sp_sim_fault_at(w->sim, w->sweep->nth);
        break;
      }
      case FZ_SWEEP_FROM: {
        sp_sim_fault_from(w->sim, w->sweep->nth);
        break;
      }
      case FZ_SWEEP_NONE: {
        break;
      }
    }
  }

  u64 sys_start = w->sim->syscalls;
  u64 points_start = w->sim->fail_points;
  u64 faults_start = w->sim->faults;
  u64 fault_log_start = sp_da_size(w->sim->fault_log);
  spn_err_t err = run_world(w, u, &low);
  u64 fired = w->sim->faults - faults_start;
  bool crashed = w->sim->crashed;
  sp_sim_fault_clear(w->sim);
  w->last_sys = w->sim->syscalls - sys_start;
  if (w->sweep->windows) {
    sp_da_push(*w->sweep->windows, w->sim->fail_points - points_start);
  }
  for (u64 ft = fault_log_start; ft < sp_da_size(w->sim->fault_log); ft++) {
    fz_journal_sim_fault(w->j, w->sim->fault_log[ft]);
  }
  fz_journal_run_done(w->j, (u64)err, fired, crashed);

  // @rip fuzz: the run's trace events were folded back into the copy of the stores here, each marked sure, volatile or unknown
  w->runs++;

  if (crashed) {
    sp_sim_crash_restore(w->sim);
    reboot_world(w);
    return FZ_OK;
  }
  if (fired && err) {
    return FZ_OK;
  }
  must(!err, FZ_ERR_RUN_FAILED);

  // @rip fuzz: traced keys, execution counts, output bytes and order edges were checked against the prediction here, where it was certain
  return FZ_OK;
}

static fz_err_t trace_body(sp_mem_t mem, sp_sim_t* sim, fz_universe_t* u, fz_trace_t* trace, sp_fuzz_prng_t schedule, const fz_sweep_t* sweep, sp_str_t* final, fz_journal_t* j) {
  world_t w = sp_zero;
  init_world(&w, mem, sim, u, schedule, sweep, j);

  sp_da_for(u->artifacts, it) {
    if (u->artifacts[it].kind == FZ_ARTIFACT_SOURCE) {
      write_source(mem, u, &w.state, it);
    }
  }

  if (u->cyclic) {
    fz_lowered_t low = sp_zero;
    fz_lower(&low, mem, u, &w.roots);
    low.model = &w.state;
    low.journal = w.j;
    must(run_world(&w, u, &low), FZ_ERR_RUN_CYCLIC);
    return FZ_OK;
  }

  sp_da_for(trace->steps, st) {
    fz_step_t* step = &trace->steps[st];
    sp_sim_advance(w.sim, step->tick);
    fz_journal_step(w.j, step, st);
    switch (step->kind) {
      case FZ_STEP_MUTATE:
      case FZ_STEP_REVERT: {
        w.state.contents[step->artifact] = step->content;
        write_source(mem, u, &w.state, step->artifact);
        break;
      }
      case FZ_STEP_TOUCH: {
        sp_sim_touch(w.sim, fz_artifact_sim_path(mem, u, step->artifact));
        break;
      }
      // @rip fuzz: FZ_STEP_STEALTH rewrote a source without moving its mtime here, and the model asked the file cache which sources it still believed
      case FZ_STEP_DELETE: {
        sp_fs_remove_file(fz_artifact_sim_path(mem, u, step->artifact));
        break;
      }
      case FZ_STEP_PHANTOM: {
        fz_phantom_t* phantom = &w.state.phantoms[step->artifact];
        sp_str_t path = fz_phantom_sim_path(mem, step->artifact);
        if (phantom->present) {
          sp_fs_remove_file(path);
          phantom->present = false;
        }
        else {
          sp_fs_write(path, fz_content(mem, step->content), SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms);
          phantom->present = true;
          phantom->content = step->content;
        }
        break;
      }
      // @rip fuzz: FZ_STEP_DISCOVERY, FZ_STEP_BLOB and FZ_STEP_EVICT dropped a pathset table, a blob and a cache entry here, picked from the copy of the stores
      case FZ_STEP_RUN:
      case FZ_STEP_EIO:
      case FZ_STEP_CRASH: {
        try(trace_check_run(mem, u, &w, step));
        break;
      }
      case FZ_STEP_COUNT: {
        break;
      }
    }
  }

  sp_da_for(u->outputs, ot) {
    u64 it = u->outputs[ot];
    sp_str_t disk = sp_zero;
    if (!sp_fs_read(mem, fz_artifact_sim_path(mem, u, it), &disk)) {
      final[it] = disk;
    }
  }

  return FZ_OK;
}
static fz_err_t trace_pass(sp_mem_t mem, fz_universe_t* u, fz_trace_t* trace, sp_fuzz_prng_t schedule, const fz_sweep_t* sweep, sp_str_t* final, fz_journal_t* j) {
  sp_sim_t sim = sp_zero;
  sp_sim_init(&sim, mem);
  sim.granularity = u->profile.granularity;
  sim.autotick = 0;
  sp_sim_install(&sim);
  fz_err_t err = trace_body(mem, &sim, u, trace, schedule, sweep, final, j);
  sp_sim_remove(&sim);
  if (j) {
    j->sim = SP_NULLPTR;
  }
  return err;
}

fz_err_t fz_run_trace(sp_mem_t mem, sp_fuzz_prng_t* prng, fz_universe_t* u, fz_trace_t* trace, fz_journal_t* j) {
  sp_fuzz_prng_t schedule = { .state = sp_fuzz_next(prng) };
  sp_fuzz_prng_t reseed = { .state = sp_fuzz_next(prng) };
  fz_sweep_t none = sp_zero;

  u64 artifacts = sp_da_size(u->artifacts);
  sp_str_t* final = sp_alloc_n(mem, sp_str_t, artifacts);
  fz_journal_pass(j, sp_str_lit("main"));
  try(trace_pass(mem, u, trace, schedule, &none, final, j));

  bool faulted = false;
  sp_da_for(trace->steps, st) {
    if (trace->steps[st].kind == FZ_STEP_EIO || trace->steps[st].kind == FZ_STEP_CRASH) {
      faulted = true;
    }
  }
  if (u->cyclic || !u->profile.run_ex || faulted) {
    return FZ_OK;
  }

  sp_str_t* reseeded = sp_alloc_n(mem, sp_str_t, artifacts);
  fz_journal_pass(j, sp_str_lit("reseed"));
  try(trace_pass(mem, u, trace, reseed, &none, reseeded, j));

  u64 outputs = sp_da_size(u->outputs);
  fz_bytes_row_t* rows = sp_alloc_n(mem, fz_bytes_row_t, outputs ? outputs : 1);
  sp_da_for(u->outputs, ot) {
    u64 it = u->outputs[ot];
    rows[ot] = (fz_bytes_row_t) {
      .artifact = it,
      .want = final[it],
      .got = reseeded[it],
      .ok = sp_str_equal(final[it], reseeded[it]),
    };
  }
  fz_journal_check_bytes(j, sp_str_lit("schedule"), rows, outputs);
  sp_for(it, outputs) {
    must(rows[it].ok, FZ_ERR_SCHEDULE);
  }

  return FZ_OK;
}

fz_err_t fz_run_sweep(sp_mem_t mem, sp_fuzz_prng_t* prng, fz_universe_t* u, fz_trace_t* trace, fz_journal_t* j) {
  sp_fuzz_prng_t schedule = { .state = sp_fuzz_next(prng) };

  u64 artifacts = sp_da_size(u->artifacts);
  sp_str_t* final = sp_alloc_n(mem, sp_str_t, artifacts);

  sp_da(u64) windows = sp_da_new(mem, u64);
  fz_sweep_t counting = { .windows = &windows };
  fz_journal_pass(j, sp_str_lit("main"));
  try(trace_pass(mem, u, trace, schedule, &counting, final, j));

  static const fz_sweep_kind_t kinds [] = { FZ_SWEEP_AT, FZ_SWEEP_FROM };
  sp_da_for(windows, run) {
    for (u64 nth = 1; nth <= windows[run]; nth++) {
      sp_carr_for(kinds, kt) {
        fz_sweep_t sweep = { .kind = kinds[kt], .run = run, .nth = nth };
        fz_err_t err = trace_pass(mem, u, trace, schedule, &sweep, final, SP_NULLPTR);
        if (err && j) {
          fz_journal_sweep(j, &sweep);
          trace_pass(mem, u, trace, schedule, &sweep, final, j);
        }
        try(err);
      }
    }
  }

  return FZ_OK;
}
