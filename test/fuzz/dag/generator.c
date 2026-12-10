#include "fuzz.h"
#include "fuzz.gen.h"

sp_str_t fz_content(sp_mem_t mem, u64 content) {
  return sp_fmt(mem, "c{}", sp_fmt_uint(content)).value;
}

sp_str_t fz_output_name(sp_mem_t mem, u64 artifact) {
  return sp_fmt(mem, "f{}", sp_fmt_uint(artifact)).value;
}

sp_str_t fz_artifact_path(sp_mem_t mem, const fz_universe_t* u, u64 artifact) {
  switch (u->graph.artifacts[artifact].kind) {
    case SP_DAG_MODEL_SOURCE: return sp_fmt(mem, "src/f{}", sp_fmt_uint(artifact)).value;
    case SP_DAG_MODEL_OUTPUT: return sp_fmt(mem, "out/f{}", sp_fmt_uint(artifact)).value;
    case SP_DAG_MODEL_VALUE:  break;
  }
  sp_unreachable_return(sp_str_lit(""));
}

sp_str_t fz_artifact_sim_path(sp_mem_t mem, const fz_universe_t* u, u64 artifact) {
  return sp_fmt(mem, "/{}", sp_fmt_str(fz_artifact_path(mem, u, artifact))).value;
}

sp_str_t fz_phantom_path(sp_mem_t mem, u64 phantom) {
  return sp_fmt(mem, "gone/g{}", sp_fmt_uint(phantom)).value;
}

sp_str_t fz_phantom_sim_path(sp_mem_t mem, u64 phantom) {
  return sp_fmt(mem, "/{}", sp_fmt_str(fz_phantom_path(mem, phantom))).value;
}

#define limit(knob, fallback) (sp_opt_is_null(knob) ? (u64)(fallback) : sp_max(sp_opt_get(knob), (u64)1))

fz_limits_t fz_gen_limits(const spn_cg_fuzz_graph_t* graph) {
  return (fz_limits_t) {
    .actions = limit(graph->max_actions, 128),
    .small_actions = limit(graph->small_actions, 8),
    .sources = limit(graph->max_sources, 16),
    .produces = limit(graph->max_produces, 3),
    .phantoms = limit(graph->max_phantoms, 4),
    .obs = limit(graph->max_obs, 8),
  };
}

fz_profile_t fz_gen_profile(sp_fuzz_prng_t* prng, fz_limits_t limits) {
  fz_profile_t profile = sp_zero;
  profile.limits = limits;

  u64 small_actions = sp_min(limits.small_actions, limits.actions);
  profile.big = limits.actions > small_actions && sp_fuzz_chance(prng, 1, 8);
  if (profile.big) {
    profile.action_count = sp_fuzz_range(prng, small_actions + 1, limits.actions);
    profile.out_degree = sp_fuzz_range(prng, 1, 4);
    profile.source_count = sp_fuzz_range(prng, 1, limits.sources);
  }
  else {
    profile.action_count = sp_fuzz_range(prng, 1, small_actions);
    profile.source_count = sp_fuzz_range(prng, 1, sp_min(4, limits.sources));
    profile.density = sp_fuzz_below(prng, 4);
  }
  profile.value_count = sp_fuzz_chance(prng, 1, 2) ? sp_fuzz_range(prng, 1, 3) : 0;
  profile.content_count = sp_fuzz_range(prng, 1, 6);
  profile.identity_count = sp_fuzz_chance(prng, 1, 8) ? sp_fuzz_range(prng, 1, 2) : sp_fuzz_range(prng, 4, 64);
  profile.produce_count = sp_fuzz_range(prng, 1, limits.produces);
  profile.discover_pct = sp_fuzz_chance(prng, 1, 2) ? sp_fuzz_range(prng, 2, 12) : 0;
  if (profile.discover_pct) {
    profile.obs_count = sp_fuzz_range(prng, 1, limits.obs);
    profile.absent_pct = sp_fuzz_below(prng, 6);
    profile.obs_output_pct = sp_fuzz_below(prng, 8);
  }
  profile.order_pct = sp_fuzz_chance(prng, 1, 2) ? sp_fuzz_range(prng, 2, 12) : 0;
  profile.back_density = sp_fuzz_chance(prng, 1, 8) ? sp_fuzz_range(prng, 1, 2) : 0;
  profile.steps = sp_fuzz_range(prng, 1, profile.big ? 4 : 12);
  static const u64 fz_granularities [] = { 16000000ull, 1000000000ull, 2000000000ull };
  profile.granularity = sp_fuzz_chance(prng, 1, 2)
    ? fz_granularities[sp_fuzz_below(prng, sp_carr_len(fz_granularities))]
    : 1;
  sp_fuzz_swarm(prng, profile.step_weights, FZ_STEP_COUNT);
  profile.run_ex = sp_fuzz_chance(prng, 1, 2);
  return profile;
}

static u64 pick_content(sp_fuzz_prng_t* prng, const fz_profile_t* profile) {
  return sp_fuzz_below(prng, profile->content_count);
}

static sp_da(u64) topo(sp_mem_t mem, const sp_dag_model_graph_t* graph) {
  u64 actions = sp_da_size(graph->actions);
  u64* degree = sp_alloc_n(mem, u64, actions ? actions : 1);
  sp_da(u64)* dependents = sp_alloc_n(mem, sp_da(u64), actions ? actions : 1);
  sp_for(at, actions) {
    sp_da_init(mem, dependents[at]);
  }

  sp_da_for(graph->actions, at) {
    const sp_dag_model_action_t* action = &graph->actions[at];
    sp_da_for(action->consumes, ct) {
      s64 producer = graph->artifacts[action->consumes[ct]].producer;
      if (producer >= 0) {
        sp_da_push(dependents[producer], at);
        degree[at]++;
      }
    }
    sp_da_for(action->orders, ot) {
      s64 producer = graph->artifacts[action->orders[ot]].producer;
      if (producer >= 0) {
        sp_da_push(dependents[producer], at);
        degree[at]++;
      }
    }
  }

  sp_da(u64) order = sp_da_new(mem, u64);
  sp_da_for(graph->actions, at) {
    if (!degree[at]) {
      sp_da_push(order, at);
    }
  }
  for (u64 it = 0; it < sp_da_size(order); it++) {
    sp_da_for(dependents[order[it]], dt) {
      u64 at = dependents[order[it]][dt];
      if (!--degree[at]) {
        sp_da_push(order, at);
      }
    }
  }
  return order;
}

fz_universe_t fz_gen_universe(sp_mem_t mem, sp_fuzz_prng_t* prng, fz_profile_t profile) {
  fz_universe_t u = sp_zero;
  u.profile = profile;
  u.graph.phantoms = profile.limits.phantoms;
  sp_da_init(mem, u.graph.artifacts);
  sp_da_init(mem, u.graph.actions);
  sp_da_init(mem, u.contents);
  sp_da_init(mem, u.outputs);

  sp_for(it, profile.value_count) {
    sp_da_push(u.graph.artifacts, ((sp_dag_model_artifact_t) { .kind = SP_DAG_MODEL_VALUE, .producer = -1 }));
    sp_da_push(u.contents, pick_content(prng, &profile));
  }
  sp_for(it, profile.source_count) {
    sp_da_push(u.graph.artifacts, ((sp_dag_model_artifact_t) { .kind = SP_DAG_MODEL_SOURCE, .producer = -1 }));
    sp_da_push(u.contents, pick_content(prng, &profile));
  }

  sp_for(it, profile.action_count) {
    sp_dag_model_action_t action = {
      .discover = profile.discover_pct && sp_fuzz_chance(prng, profile.discover_pct, 16),
      .identity = sp_fuzz_below(prng, profile.identity_count),
    };
    sp_da_init(mem, action.consumes);
    sp_da_init(mem, action.orders);
    sp_da_init(mem, action.produces);
    sp_da_init(mem, action.obs);

    u64 have = sp_da_size(u.graph.artifacts);
    if (profile.big) {
      u64 degree = sp_fuzz_below(prng, profile.out_degree + 1);
      sp_for(dt, degree) {
        sp_da_push(action.consumes, sp_fuzz_below(prng, have));
      }
    }
    else {
      sp_for(j, have) {
        if (sp_fuzz_chance(prng, profile.density, 8)) {
          sp_da_push(action.consumes, j);
        }
      }
    }
    if (!sp_da_empty(action.consumes) && sp_fuzz_chance(prng, 1, 8)) {
      u64 dup = action.consumes[sp_fuzz_below(prng, sp_da_size(action.consumes))];
      sp_da_push(action.consumes, dup);
    }
    if (!sp_da_empty(u.outputs) && sp_fuzz_chance(prng, profile.order_pct, 16)) {
      sp_da_push(action.orders, u.outputs[sp_fuzz_below(prng, sp_da_size(u.outputs))]);
    }

    u64 produced = 1 + sp_fuzz_below(prng, profile.produce_count);
    sp_for(j, produced) {
      u64 artifact = sp_da_size(u.graph.artifacts);
      sp_da_push(u.graph.artifacts, ((sp_dag_model_artifact_t) { .kind = SP_DAG_MODEL_OUTPUT, .producer = (s64)it }));
      sp_da_push(u.contents, 0);
      sp_da_push(action.produces, artifact);
      sp_da_push(u.outputs, artifact);
    }

    sp_da_push(u.graph.actions, action);
  }

  sp_da_for(u.graph.actions, it) {
    if (!sp_fuzz_chance(prng, profile.back_density, 8)) {
      continue;
    }
    u64 j = sp_fuzz_range(prng, it, sp_da_size(u.graph.actions) - 1);
    sp_dag_model_action_t* later = &u.graph.actions[j];
    u64 n = sp_fuzz_below(prng, sp_da_size(later->produces));
    sp_da_push(u.graph.actions[it].consumes, later->produces[n]);
  }

  sp_da_for(u.graph.actions, it) {
    sp_dag_model_action_t* action = &u.graph.actions[it];
    if (!action->discover) {
      continue;
    }

    u64 count = sp_fuzz_below(prng, profile.obs_count + 1);
    sp_for(ot, count) {
      sp_dag_model_obs_t obs = sp_zero;
      if (sp_fuzz_chance(prng, profile.absent_pct, 16)) {
        obs.probe = true;
        obs.phantom = sp_fuzz_below(prng, profile.limits.phantoms);
      }
      else if (it && sp_fuzz_chance(prng, profile.obs_output_pct, 16)) {
        sp_dag_model_action_t* owner = &u.graph.actions[sp_fuzz_below(prng, it)];
        obs.artifact = owner->produces[sp_fuzz_below(prng, sp_da_size(owner->produces))];
        sp_da_push(action->orders, obs.artifact);
      }
      else {
        obs.artifact = profile.value_count + sp_fuzz_below(prng, profile.source_count);
      }
      sp_da_push(action->obs, obs);
    }
    if (!sp_da_empty(action->obs) && sp_da_size(action->obs) < profile.limits.obs && sp_fuzz_chance(prng, 1, 8)) {
      sp_dag_model_obs_t dup = action->obs[sp_fuzz_below(prng, sp_da_size(action->obs))];
      sp_da_push(action->obs, dup);
    }
  }

  u.graph.order = topo(mem, &u.graph);
  u.cyclic = sp_da_size(u.graph.order) < sp_da_size(u.graph.actions);
  if (!profile.back_density) {
    sp_assert(!u.cyclic);
  }
  return u;
}

static u64 pick_tick(sp_fuzz_prng_t* prng, const fz_profile_t* profile) {
  if (sp_fuzz_chance(prng, 1, 2)) {
    return 0;
  }
  return sp_fuzz_range(prng, 1, 2 * profile->granularity);
}

fz_trace_t fz_gen_trace(sp_mem_t mem, sp_fuzz_prng_t* prng, const fz_universe_t* u) {
  const fz_profile_t* profile = &u->profile;
  fz_trace_t trace = sp_zero;
  sp_da_init(mem, trace.steps);

  sp_da(u64)* history = sp_alloc_n(mem, sp_da(u64), profile->source_count);
  sp_for(st, profile->source_count) {
    sp_da_init(mem, history[st]);
    sp_da_push(history[st], u->contents[profile->value_count + st]);
  }

  u64 runs = 0;
  sp_for(it, profile->steps) {
    fz_step_t step = sp_zero;
    step.kind = (fz_step_kind_t)sp_fuzz_weighted(prng, profile->step_weights, FZ_STEP_COUNT);
    step.tick = pick_tick(prng, profile);
    switch (step.kind) {
      case FZ_STEP_MUTATE: {
        u64 source = sp_fuzz_below(prng, profile->source_count);
        step.artifact = profile->value_count + source;
        step.content = pick_content(prng, profile);
        sp_da_push(history[source], step.content);
        break;
      }
      case FZ_STEP_REVERT: {
        u64 source = sp_fuzz_below(prng, profile->source_count);
        step.artifact = profile->value_count + source;
        step.content = history[source][sp_fuzz_below(prng, sp_da_size(history[source]))];
        sp_da_push(history[source], step.content);
        break;
      }
      case FZ_STEP_TOUCH: {
        u64 pick = sp_fuzz_below(prng, profile->source_count + sp_da_size(u->outputs));
        step.artifact = pick < profile->source_count
          ? profile->value_count + pick
          : u->outputs[pick - profile->source_count];
        break;
      }
      case FZ_STEP_DELETE: {
        step.artifact = u->outputs[sp_fuzz_below(prng, sp_da_size(u->outputs))];
        break;
      }
      case FZ_STEP_PHANTOM: {
        step.artifact = sp_fuzz_below(prng, profile->limits.phantoms);
        step.content = pick_content(prng, profile);
        break;
      }
      case FZ_STEP_BLOB:
      case FZ_STEP_EVICT: {
        step.entropy = sp_fuzz_next(prng);
        break;
      }
      case FZ_STEP_RUN: {
        runs++;
        break;
      }
      case FZ_STEP_FORGET:
      case FZ_STEP_COUNT: {
        break;
      }
    }
    sp_da_push(trace.steps, step);
  }

  sp_da_push(trace.steps, ((fz_step_t) { .kind = FZ_STEP_RUN, .tick = pick_tick(prng, profile) }));

  switch (sp_fuzz_below(prng, 8)) {
    case 0: {
      trace.fault = (fz_fault_t) {
        .kind = FZ_FAULT_EIO,
        .run = runs,
        .eio = { .seed = sp_fuzz_next(prng), .rate = sp_fuzz_range(prng, 8, 512) },
      };
      break;
    }
    case 1: {
      trace.fault = (fz_fault_t) { .kind = FZ_FAULT_CRASH, .run = runs, .entropy = sp_fuzz_next(prng) };
      break;
    }
    default: {
      break;
    }
  }
  return trace;
}
