#define SP_IMPLEMENTATION
#include "sp.h"
#include "sp/sp_cli.h"
#include "sp/sp_glob.h"
#include "sp/sp_prompt.h"

#include "array/array.h"
#include "codegen/codegen.h"
#include "dag/model.h"
#include "external/tom.h"
#include "fuzz.gen.h"
#include "fuzz/fuzz.h"
#include "intern/intern.h"
#include "io/io.h"
#include "paths/paths.h"
#include "simulate.h"
#include "toml/loader.h"

#define try(expr) \
  do { \
    s32 __err = (expr); \
    if (__err) { \
      return sp_cli_set_error(cli, err_to_str(mem, &c->err)); \
    } \
  } while (0)

typedef struct {
  u64 action_count;
  u64 source_count;
  u64 value_count;
  u64 phantom_count;
  u64 content_count;
  u64 identity_count;
  u64 density;
  u64 out_degree;
  u64 produce_count;
  u64 tree_pct;
  u64 discover_pct;
  u64 obs_count;
  u64 obs_limit;
  u64 absent_pct;
  u64 obs_output_pct;
  u64 order_pct;
  u64 back_density;
  u64 steps;
  u64 granularity;
  u64 step_weights [STEP_COUNT];
  bool run_ex;
  bool faults;
  bool big;
} profile_t;

typedef enum {
  CLI_OK = 0,
  CLI_ERR_CONFIG_MISSING,
  CLI_ERR_CONFIG_ISSUES,
  CLI_ERR_PROFILE_UNKNOWN,
  CLI_ERR_PROFILE_PARENT,
  CLI_ERR_PROFILE_CYCLE,
} cli_err_t;

typedef struct {
  cli_err_t kind;
  union {
    struct {
      sp_str_t path;
      sp_da(spn_toml_issue_t) issues;
    } config;
    struct {
      sp_str_t name;
      sp_str_t parent;
      sp_da(spn_cg_fuzz_profile_entry_t) known;
    } profile;
  };
} cli_err_union_t;

typedef struct {
  s64 iters;
  s64 iter;
  const c8* seed;
  const c8* file;
  const c8* profile;
  const c8* render;
  bool keep_going;
  bool sweep;
  bool dry_run;
  s32 status;
  cli_err_union_t err;
} cli_t;

typedef struct {
  const c8* file;
  const c8* profile;
  u64 seed;
  sp_fuzz_opts_t opts;
  bool keep_going;
  bool sweep;
  sp_str_t render;
  spn_cg_fuzz_graph_t graph;
} settings_t;

static sp_str_t err_str(err_t err) {
  switch (err) {
    case OK:                return sp_str_lit("ok");
    case ERR_RUN_FAILED:    return sp_str_lit("a run failed with no fault injected");
    case ERR_RUN_CYCLIC:    return sp_str_lit("a run succeeded on a cyclic graph");
    case ERR_STALE_OUTPUT:  return sp_str_lit("an output's bytes diverge from the model");
    case ERR_ORDER:         return sp_str_lit("an action started before an ordered output was in place");
    case ERR_EXEC_SPURIOUS: return sp_str_lit("an action executed where the cache owed a hit");
    case ERR_COUNT:         break;
  }
  sp_unreachable_return(sp_str_lit("unknown"));
}

static cli_err_t fail(cli_t* c, cli_err_union_t err) {
  c->err = err;
  return err.kind;
}

static sp_str_t err_to_str(sp_mem_t mem, const cli_err_union_t* err) {
  switch (err->kind) {
    case CLI_OK: {
      return sp_str_lit("ok");
    }
    case CLI_ERR_CONFIG_MISSING: {
      return sp_fmt(mem,
        "--profile implies {.cyan}, but there is no fuzz.toml in the current directory",
        sp_fmt_cstr("--config fuzz.toml")).value;
    }
    case CLI_ERR_CONFIG_ISSUES: {
      sp_io_dyn_mem_writer_t why;
      sp_io_dyn_mem_writer_init(mem, &why);
      sp_da_for_ptr(err->config.issues, issue) {
        sp_fmt_io(&why.base, "\n  {}: {}", sp_fmt_str(spn_toml_path_str(mem, &issue->at)), sp_fmt_str(issue->detail));
      }
      return sp_fmt(mem, "{.cyan}: {}", sp_fmt_str(err->config.path), sp_fmt_str(sp_io_dyn_mem_writer_as_str(&why))).value;
    }
    case CLI_ERR_PROFILE_UNKNOWN: {
      sp_io_dyn_mem_writer_t available;
      sp_io_dyn_mem_writer_init(mem, &available);
      sp_da_for(err->profile.known, i) {
        sp_fmt_io(&available.base, i ? ", {}" : "{}", sp_fmt_str(err->profile.known[i].key));
      }
      return sp_fmt(mem, "unknown profile {.red}; available: {}", sp_fmt_str(err->profile.name), sp_fmt_str(sp_io_dyn_mem_writer_as_str(&available))).value;
    }
    case CLI_ERR_PROFILE_PARENT: {
      return sp_fmt(mem, "profile {.cyan} inherits from unknown profile {.red}", sp_fmt_str(err->profile.name), sp_fmt_str(err->profile.parent)).value;
    }
    case CLI_ERR_PROFILE_CYCLE: {
      return sp_fmt(mem, "profile {.cyan} has an inheritance cycle", sp_fmt_str(err->profile.name)).value;
    }
  }
  sp_unreachable_return(sp_str_lit("unknown"));
}

static void line(sp_io_writer_t* io, sp_str_t line) {
  sp_io_write_str(io, line, SP_NULLPTR);
  sp_io_write_c8(io, '\n');
}

static u64 pick_content(sp_fuzz_prng_t* prng, const profile_t* profile) {
  return sp_fuzz_below(prng, profile->content_count);
}

static u64 limit(u64 value, sp_optional_t some, u64 fallback) {
  return some ? sp_max(value, (u64)1) : fallback;
}

static void overlay(spn_cg_fuzz_profile_t* to, const spn_cg_fuzz_profile_t* from) {
  if (from->iterations.some) {
    to->iterations = from->iterations;
  }
  if (from->iteration.some) {
    to->iteration = from->iteration;
  }
  if (from->seed.some) {
    to->seed = from->seed;
  }
  if (from->keep_going.some) {
    to->keep_going = from->keep_going;
  }
  if (from->sweep.some) {
    to->sweep = from->sweep;
  }
  if (!sp_str_empty(from->render)) {
    to->render = from->render;
  }
  if (from->graph.max_actions.some) {
    to->graph.max_actions = from->graph.max_actions;
  }
  if (from->graph.small_actions.some) {
    to->graph.small_actions = from->graph.small_actions;
  }
  if (from->graph.max_sources.some) {
    to->graph.max_sources = from->graph.max_sources;
  }
  if (from->graph.max_produces.some) {
    to->graph.max_produces = from->graph.max_produces;
  }
  if (from->graph.max_phantoms.some) {
    to->graph.max_phantoms = from->graph.max_phantoms;
  }
  if (from->graph.max_obs.some) {
    to->graph.max_obs = from->graph.max_obs;
  }
}

static void render_knob(sp_io_writer_t* io, bool* first, const c8* name, u64 value, sp_optional_t some) {
  if (!some) {
    return;
  }
  sp_fmt_io(io, *first ? "\ngraph: {}={}" : " {}={}", sp_fmt_cstr(name), sp_fmt_uint(value));
  *first = false;
}

static sp_str_t write_flags(sp_mem_t mem, const settings_t* settings) {
  sp_io_dyn_mem_writer_t writer;
  sp_io_dyn_mem_writer_init(mem, &writer);
  sp_io_writer_t* io = &writer.base;

  if (settings->file) {
    sp_fmt_io(io, "--config {} ", sp_fmt_cstr(settings->file));
  }
  if (settings->profile) {
    sp_fmt_io(io, "--profile {} ", sp_fmt_cstr(settings->profile));
  }
  sp_fmt_io(io, "--seed 0x{:x}", sp_fmt_uint(settings->seed));
  if (settings->keep_going) {
    sp_fmt_io(io, " --keep-going");
  }
  if (settings->sweep) {
    sp_fmt_io(io, " --sweep");
  }
  if (!sp_str_empty(settings->render)) {
    sp_fmt_io(io, " --render {}", sp_fmt_str(settings->render));
  }
  return sp_io_dyn_mem_writer_as_str(&writer);
}

static sp_str_t write_summary(sp_mem_t mem, sp_str_t flags, sp_fuzz_opts_t opts, const spn_cg_fuzz_graph_t* graph) {
  sp_io_dyn_mem_writer_t io;
  sp_io_dyn_mem_writer_init(mem, &io);
  if (opts.only >= 0) {
    sp_fmt_io(&io.base, "{} --iter {}", sp_fmt_str(flags), sp_fmt_uint((u64)opts.only));
  }
  else {
    sp_fmt_io(&io.base, "{} --iters {}", sp_fmt_str(flags), sp_fmt_uint(opts.iters));
  }
  bool first = true;
  render_knob(&io.base, &first, "max_actions", graph->max_actions.value, graph->max_actions.some);
  render_knob(&io.base, &first, "small_actions", graph->small_actions.value, graph->small_actions.some);
  render_knob(&io.base, &first, "max_sources", graph->max_sources.value, graph->max_sources.some);
  render_knob(&io.base, &first, "max_produces", graph->max_produces.value, graph->max_produces.some);
  render_knob(&io.base, &first, "max_phantoms", graph->max_phantoms.value, graph->max_phantoms.some);
  render_knob(&io.base, &first, "max_obs", graph->max_obs.value, graph->max_obs.some);
  return sp_io_dyn_mem_writer_as_str(&io);
}

static cli_err_t load_settings(sp_mem_t mem, cli_t* c, settings_t* settings) {
  *settings = sp_zero_s(settings_t);
  settings->file = c->file;
  settings->profile = c->profile;
  settings->opts = sp_fuzz_opts(512);

  spn_cg_fuzz_profile_t merged = sp_zero;
  if (c->file || c->profile) {
    if (!settings->file) {
      settings->file = "fuzz.toml";
      sp_sys_file_meta_t meta = sp_zero;
      if (sp_fs_get_link_metadata(sp_cstr_as_str(settings->file), &meta) || meta.kind != SP_FS_KIND_FILE) {
        return fail(c, (cli_err_union_t) { .kind = CLI_ERR_CONFIG_MISSING });
      }
    }

    sp_intern_t* intern = sp_intern_new(mem);
    spn_path_roots_t roots = sp_zero;
    spn_toml_loader_t loader = spn_toml_loader(mem, intern, &roots);
    spn_cg_fuzz_t cfg = sp_zero;
    spn_toml_load_fuzz(&loader, (spn_path_t) { .sub = sp_cstr_as_str(settings->file) }, &cfg);
    if (!sp_da_empty(loader.issues)) {
      return fail(c, (cli_err_union_t) {
        .kind = CLI_ERR_CONFIG_ISSUES,
        .config = { .path = sp_cstr_as_str(settings->file), .issues = loader.issues },
      });
    }

    u64 count = sp_da_size(cfg.profile);
    const spn_cg_fuzz_profile_t** chain = sp_alloc_n(mem, const spn_cg_fuzz_profile_t*, count ? count : 1);
    u64 depth = 0;

    sp_str_t name = c->profile ? sp_cstr_as_str(c->profile) : sp_str_lit("default");
    sp_str_t cursor = name;
    while (!sp_str_empty(cursor)) {
      const spn_cg_fuzz_profile_t* found = SP_NULLPTR;
      sp_da_for(cfg.profile, i) {
        if (sp_str_equal(cfg.profile[i].key, cursor)) {
          found = &cfg.profile[i].value;
          break;
        }
      }
      if (!found && !depth && !c->profile) {
        break;
      }
      if (!found && depth) {
        return fail(c, (cli_err_union_t) {
          .kind = CLI_ERR_PROFILE_PARENT,
          .profile = { .name = name, .parent = cursor },
        });
      }
      if (!found) {
        return fail(c, (cli_err_union_t) {
          .kind = CLI_ERR_PROFILE_UNKNOWN,
          .profile = { .name = cursor, .known = cfg.profile },
        });
      }
      if (depth >= count) {
        return fail(c, (cli_err_union_t) { .kind = CLI_ERR_PROFILE_CYCLE, .profile = { .name = name } });
      }
      chain[depth++] = found;
      cursor = found->from;
    }

    for (u64 i = depth; i-- > 0;) {
      overlay(&merged, chain[i]);
    }
  }

  if (c->seed) {
    settings->seed = sp_fuzz_seed_compute(sp_cstr_as_str(c->seed));
  }
  else if (merged.seed.some) {
    settings->seed = sp_opt_get(merged.seed);
  }
  else {
    settings->seed = sp_fuzz_seed_compute(sp_str_lit(""));
  }

  if (merged.iterations.some) {
    settings->opts.iters = sp_opt_get(merged.iterations);
  }
  if (merged.iteration.some) {
    settings->opts.only = sp_cast(s64, merged.iteration.value);
    settings->opts.iters = merged.iteration.value + 1;
  }
  if (c->iters >= 0) {
    settings->opts.iters = (u64)c->iters;
    settings->opts.only = -1;
  }
  if (c->iter >= 0) {
    settings->opts.only = c->iter;
    settings->opts.iters = (u64)c->iter + 1;
  }

  settings->keep_going = c->keep_going || (merged.keep_going.some && merged.keep_going.value);
  settings->sweep = c->sweep || (merged.sweep.some && merged.sweep.value);
  settings->render = c->render ? sp_cstr_as_str(c->render) : merged.render;
  settings->graph = merged.graph;
  return CLI_OK;
}

static sp_str_t render_iteration(sp_mem_t mem, sp_str_t root, const scenario_t* scenario, bool big, u64 iter, sp_str_t repro) {
  sp_fs_create_dir(root);
  sp_str_t dir = sp_fs_join_path(mem, root, sp_fmt(mem, "{:0>3}", sp_fmt_uint(iter)).value);
  sp_fs_create_dir(dir);

  sp_io_file_writer_t args = sp_zero;
  if (!sp_io_file_writer_from_path(&args, sp_fs_join_path(mem, dir, sp_str_lit("repro")))) {
    line(&args.base, repro);
    sp_io_file_writer_close(&args);
  }

  sp_io_file_writer_t graph = sp_zero;
  if (!sp_io_file_writer_from_path(&graph, sp_fs_join_path(mem, dir, sp_str_lit("graph.mmd")))) {
    line(&graph.base, sp_fmt(mem, "%% iter {}: {} actions, {} artifacts{}{}",
      sp_fmt_uint(iter),
      sp_fmt_uint(si_da_size(scenario->graph.actions)),
      sp_fmt_uint(si_da_size(scenario->graph.artifacts)),
      sp_fmt_str(big ? sp_str_lit(", big") : sp_str_lit("")),
      sp_fmt_str(scenario->cyclic ? sp_str_lit(", cyclic") : sp_str_lit(""))).value);

    sp_fmt_io(&graph.base, "flowchart TD\n");
    sp_fmt_io(&graph.base, "  classDef phantom stroke-dasharray: 4 4\n");

    u64 artifacts = si_da_size(scenario->graph.artifacts);
    bool* probed = sp_alloc_n(mem, bool, artifacts ? artifacts : 1);
    si_da_for(scenario->graph.actions, i) {
      si_da_for(scenario->graph.actions[i].inputs, j) {
        sp_dag_model_input_t input = scenario->graph.actions[i].inputs[j];
        probed[input.artifact] = probed[input.artifact] || input.observed;
      }
    }

    si_da_for(scenario->graph.artifacts, i) {
      switch (scenario->graph.artifacts[i].kind) {
        case SP_DAG_MODEL_VALUE: {
          sp_fmt_io(&graph.base, "  f{}([\"value f{} c{}\"])", sp_fmt_uint(i), sp_fmt_uint(i), sp_fmt_uint(scenario->contents[i]));
          sp_io_write_cstr(&graph.base, "\n", SP_NULLPTR);
          break;
        }
        case SP_DAG_MODEL_SOURCE: {
          sp_fmt_io(&graph.base, "  f{}[/\"{} c{}\"/]", sp_fmt_uint(i), sp_fmt_str(sp_str_strip_left(sp_dag_model_path(mem, &scenario->graph, i), sp_str_lit("/"))), sp_fmt_uint(scenario->contents[i]));
          sp_io_write_cstr(&graph.base, "\n", SP_NULLPTR);
          break;
        }
        case SP_DAG_MODEL_OUTPUT: {
          sp_fmt_io(&graph.base, "  f{}[\"{}\"]", sp_fmt_uint(i), sp_fmt_str(sp_str_strip_left(sp_dag_model_path(mem, &scenario->graph, i), sp_str_lit("/"))));
          sp_io_write_cstr(&graph.base, "\n", SP_NULLPTR);
          break;
        }
        case SP_DAG_MODEL_TREE: {
          sp_fmt_io(&graph.base, "  f{}[(\"{}\")]", sp_fmt_uint(i), sp_fmt_str(sp_str_strip_left(sp_dag_model_path(mem, &scenario->graph, i), sp_str_lit("/"))));
          sp_io_write_cstr(&graph.base, "\n", SP_NULLPTR);
          break;
        }
        case SP_DAG_MODEL_PHANTOM: {
          if (probed[i]) {
            sp_fmt_io(&graph.base, "  f{}((\"{}\")):::phantom", sp_fmt_uint(i), sp_fmt_str(sp_str_strip_left(sp_dag_model_path(mem, &scenario->graph, i), sp_str_lit("/"))));
            sp_io_write_cstr(&graph.base, "\n", SP_NULLPTR);
          }
          break;
        }
      }
    }

    si_da_for(scenario->graph.actions, i) {
      const sp_dag_model_action_t* action = &scenario->graph.actions[i];
      sp_fmt_io(&graph.base, "  a{}[[\"a{} id{}{}\"]]\n",
        sp_fmt_uint(i), sp_fmt_uint(i), sp_fmt_uint(action->identity),
        sp_fmt_str(action->discover ? sp_str_lit(" discover") : sp_str_lit("")));
    }

    si_da_for(scenario->graph.actions, i) {
      const sp_dag_model_action_t* action = &scenario->graph.actions[i];
      si_da_for(action->inputs, j) {
        if (!action->inputs[j].observed) {
          sp_fmt_io(&graph.base, "  f{} --> a{}", sp_fmt_uint(action->inputs[j].artifact), sp_fmt_uint(i));
          sp_io_write_cstr(&graph.base, "\n", SP_NULLPTR);
        }
      }
      si_da_for(action->orders, j) {
        sp_fmt_io(&graph.base, "  f{} -. order .-> a{}", sp_fmt_uint(action->orders[j]), sp_fmt_uint(i));
        sp_io_write_cstr(&graph.base, "\n", SP_NULLPTR);
      }
      si_da_for(action->produces, j) {
        sp_fmt_io(&graph.base, "  a{} --> f{}", sp_fmt_uint(i), sp_fmt_uint(action->produces[j]));
        sp_io_write_cstr(&graph.base, "\n", SP_NULLPTR);
      }
      si_da_for(action->inputs, j) {
        sp_dag_model_input_t input = action->inputs[j];
        if (!input.observed) {
          continue;
        }
        if (scenario->graph.artifacts[input.artifact].kind == SP_DAG_MODEL_PHANTOM) {
          sp_fmt_io(&graph.base, "  a{} -. probe .-> f{}", sp_fmt_uint(i), sp_fmt_uint(input.artifact));
        }
        else {
          sp_fmt_io(&graph.base, "  a{} -. obs .-> f{}", sp_fmt_uint(i), sp_fmt_uint(input.artifact));
        }
        sp_io_write_cstr(&graph.base, "\n", SP_NULLPTR);
      }
    }

    sp_io_file_writer_close(&graph);
  }

  sp_io_file_writer_t steps = sp_zero;
  if (!sp_io_file_writer_from_path(&steps, sp_fs_join_path(mem, dir, sp_str_lit("trace.txt")))) {
    si_da_for(scenario->steps, i) {
      const step_t* step = &scenario->steps[i];
      if (step->tick) {
        line(&steps.base, sp_fmt(mem, "tick {}", sp_fmt_uint(step->tick)).value);
      }
      switch (step->kind) {
        case STEP_RUN: {
          switch (step->fault.kind) {
            case FAULT_NONE: {
              line(&steps.base, sp_str_lit("run"));
              break;
            }
            case FAULT_EIO: {
              line(&steps.base, sp_fmt(mem, "run eio 1/{}", sp_fmt_uint(step->fault.eio.rate)).value);
              break;
            }
            case FAULT_AT: {
              line(&steps.base, sp_fmt(mem, "run at {}", sp_fmt_uint(step->fault.nth)).value);
              break;
            }
            case FAULT_FROM: {
              line(&steps.base, sp_fmt(mem, "run from {}", sp_fmt_uint(step->fault.nth)).value);
              break;
            }
            case FAULT_CRASH: {
              line(&steps.base, sp_str_lit("run crash"));
              break;
            }
          }
          break;
        }
        case STEP_MUTATE: {
          line(&steps.base, sp_fmt(mem, "mutate f{} c{}", sp_fmt_uint(step->artifact), sp_fmt_uint(step->content)).value);
          break;
        }
        case STEP_TOUCH: {
          line(&steps.base, sp_fmt(mem, "touch f{}", sp_fmt_uint(step->artifact)).value);
          break;
        }
        case STEP_REVERT: {
          line(&steps.base, sp_fmt(mem, "revert f{} c{}", sp_fmt_uint(step->artifact), sp_fmt_uint(step->content)).value);
          break;
        }
        case STEP_DELETE: {
          line(&steps.base, sp_fmt(mem, "delete f{}", sp_fmt_uint(step->artifact)).value);
          break;
        }
        case STEP_PHANTOM: {
          line(&steps.base, sp_fmt(mem, "phantom f{} c{}", sp_fmt_uint(step->artifact), sp_fmt_uint(step->content)).value);
          break;
        }
        case STEP_FORGET: {
          line(&steps.base, sp_str_lit("forget"));
          break;
        }
        case STEP_BLOB: {
          line(&steps.base, sp_str_lit("blob"));
          break;
        }
        case STEP_EVICT: {
          line(&steps.base, sp_str_lit("evict"));
          break;
        }
        case STEP_MEMBER: {
          line(&steps.base, sp_fmt(mem, "member f{} c{}", sp_fmt_uint(step->artifact), sp_fmt_uint(step->content)).value);
          break;
        }
        case STEP_COUNT: {
          break;
        }
      }
    }
    sp_io_file_writer_close(&steps);
  }
  return dir;
}


static sp_cli_result_t run(sp_cli_t* cli) {
  cli_t* c = (cli_t*)cli->user_data;

  sp_mem_heap_t* heap = sp_mem_heap_new();
  sp_mem_t mem = sp_mem_heap_as_allocator(heap);
  sp_io_writer_t* out = sp_io_get_std_out();

  settings_t s = sp_zero;
  try(load_settings(mem, c, &s));

  sp_str_t flags = write_flags(mem, &s);
  sp_str_t summary = write_summary(mem, flags, s.opts, &s.graph);

  if (c->dry_run) {
    sp_fmt_io(out, "{}\n", sp_fmt_str(summary));
    return SP_CLI_OK;
  }

  sp_fuzz_seed_set(s.seed);

  struct {
    u64 actions;
    u64 small_actions;
    u64 sources;
    u64 produces;
    u64 phantoms;
    u64 obs;
  } limits = {
    .actions = limit(s.graph.max_actions.value, s.graph.max_actions.some, 128),
    .small_actions = limit(s.graph.small_actions.value, s.graph.small_actions.some, 8),
    .sources = limit(s.graph.max_sources.value, s.graph.max_sources.some, 16),
    .produces = limit(s.graph.max_produces.value, s.graph.max_produces.some, 3),
    .phantoms = limit(s.graph.max_phantoms.value, s.graph.max_phantoms.some, 4),
    .obs = limit(s.graph.max_obs.value, s.graph.max_obs.some, 8),
  };

  sp_prompt_ctx_t* prompt = sp_sys_is_tty(sp_sys_stdout) ? sp_prompt_begin(mem) : SP_NULLPTR;
  sp_app_t app = { .user_data = prompt };
  if (prompt) {
    sp_prompt_note(prompt, sp_str_to_cstr(mem, summary), "fuzz_dag");
    sp_prompt_app(prompt, sp_prompt_progress_widget(prompt, (sp_prompt_progress_t) {
      .prompt = "fuzzing",
      .color = { .rgb = { .r = 99, .g = 160, .b = 136 } },
    }));
    sp_prompt_app_on_init(&app);
  }
  else {
    sp_fmt_io(out, "{}\n", sp_fmt_str(summary));
  }

  sp_da(sp_str_t) names = sp_da_new(mem, sp_str_t);
  sp_da_push(names, sp_str_lit("fuzz_dag"));
  sp_fuzz_prng_t base = sp_fuzz_stream(names);

  u64 failures [ERR_COUNT] = sp_zero;
  u64 failed = 0;
  u64 done = 0;


  for (u64 iter = 0; iter < s.opts.iters; iter++) {
    if (s.opts.only >= 0 && iter != (u64)s.opts.only) continue;
    done++;

    sp_mem_arena_t* arena = sp_mem_arena_new(sp_mem_os_new());
    sp_mem_t mem = sp_mem_arena_as_allocator(arena);
    sp_fuzz_prng_t prng = sp_fuzz_iter(base, iter);

    profile_t profile = {
      .phantom_count = limits.phantoms,
      .obs_limit = limits.obs,
      .faults = !s.sweep,
    };
    u64 small_actions = sp_min(limits.small_actions, limits.actions);
    profile.big = limits.actions > small_actions && sp_fuzz_chance(&prng, 1, 8);
    if (profile.big) {
      profile.action_count = sp_fuzz_range(&prng, small_actions + 1, limits.actions);
      profile.out_degree = sp_fuzz_range(&prng, 1, 4);
      profile.source_count = sp_fuzz_range(&prng, 1, limits.sources);
    }
    else {
      profile.action_count = sp_fuzz_range(&prng, 1, small_actions);
      profile.source_count = sp_fuzz_range(&prng, 1, sp_min(4, limits.sources));
      profile.density = sp_fuzz_below(&prng, 4);
    }
    profile.value_count = sp_fuzz_chance(&prng, 1, 2) ? sp_fuzz_range(&prng, 1, 3) : 0;
    profile.content_count = sp_fuzz_range(&prng, 1, 6);
    profile.identity_count = sp_fuzz_chance(&prng, 1, 8) ? sp_fuzz_range(&prng, 1, 2) : sp_fuzz_range(&prng, 4, 64);
    profile.produce_count = sp_fuzz_range(&prng, 1, limits.produces);
    profile.tree_pct = sp_fuzz_chance(&prng, 1, 2) ? sp_fuzz_range(&prng, 2, 12) : 0;
    profile.discover_pct = sp_fuzz_chance(&prng, 1, 2) ? sp_fuzz_range(&prng, 2, 12) : 0;
    if (profile.discover_pct) {
      profile.obs_count = sp_fuzz_range(&prng, 1, limits.obs);
      profile.absent_pct = sp_fuzz_below(&prng, 6);
      profile.obs_output_pct = sp_fuzz_below(&prng, 8);
    }
    profile.order_pct = sp_fuzz_chance(&prng, 1, 2) ? sp_fuzz_range(&prng, 2, 12) : 0;
    profile.back_density = sp_fuzz_chance(&prng, 1, 8) ? sp_fuzz_range(&prng, 1, 2) : 0;
    profile.steps = sp_fuzz_range(&prng, 1, profile.big ? 4 : 12);
    static const u64 granularities [] = { 16000000ull, 1000000000ull, 2000000000ull };
    profile.granularity = sp_fuzz_chance(&prng, 1, 2)
      ? granularities[sp_fuzz_below(&prng, sp_carr_len(granularities))]
      : 1;
    sp_fuzz_swarm(&prng, profile.step_weights, STEP_COUNT);
    profile.run_ex = sp_fuzz_chance(&prng, 1, 2);

    scenario_t scenario = {
      .granularity = profile.granularity,
      .run_ex = profile.run_ex,
    };
    si_da(u64) outputs = sp_zero;

    sp_for(i, profile.value_count) {
      si_da_push(mem, scenario.graph.artifacts, ((sp_dag_model_artifact_t) { .kind = SP_DAG_MODEL_VALUE, .producer = -1 }));
      si_da_push(mem, scenario.contents, pick_content(&prng, &profile));
    }
    sp_for(i, profile.source_count) {
      si_da_push(mem, scenario.graph.artifacts, ((sp_dag_model_artifact_t) { .kind = SP_DAG_MODEL_SOURCE, .producer = -1 }));
      si_da_push(mem, scenario.contents, pick_content(&prng, &profile));
    }

    sp_for(i, profile.action_count) {
      sp_dag_model_action_t action = {
        .discover = profile.discover_pct && sp_fuzz_chance(&prng, profile.discover_pct, 16),
        .identity = sp_fuzz_below(&prng, profile.identity_count),
      };

      u64 have = si_da_size(scenario.graph.artifacts);
      if (profile.big) {
        u64 degree = sp_fuzz_below(&prng, profile.out_degree + 1);
        sp_for(j, degree) {
          si_da_push(mem, action.inputs, ((sp_dag_model_input_t) { .artifact = sp_fuzz_below(&prng, have) }));
        }
      }
      else {
        sp_for(j, have) {
          if (sp_fuzz_chance(&prng, profile.density, 8)) {
            si_da_push(mem, action.inputs, ((sp_dag_model_input_t) { .artifact = j }));
          }
        }
      }
      if (!si_da_empty(action.inputs) && sp_fuzz_chance(&prng, 1, 8)) {
        sp_dag_model_input_t dup = action.inputs[sp_fuzz_below(&prng, si_da_size(action.inputs))];
        si_da_push(mem, action.inputs, dup);
      }
      if (!si_da_empty(outputs) && sp_fuzz_chance(&prng, profile.order_pct, 16)) {
        si_da_push(mem, action.orders, outputs[sp_fuzz_below(&prng, si_da_size(outputs))]);
      }

      u64 produced = 1 + sp_fuzz_below(&prng, profile.produce_count);
      sp_for(j, produced) {
        u64 artifact = si_da_size(scenario.graph.artifacts);
        sp_dag_model_kind_t kind = profile.tree_pct && sp_fuzz_chance(&prng, profile.tree_pct, 16) ? SP_DAG_MODEL_TREE : SP_DAG_MODEL_OUTPUT;
        si_da_push(mem, scenario.graph.artifacts, ((sp_dag_model_artifact_t) { .kind = kind, .producer = (s64)i }));
        si_da_push(mem, scenario.contents, 0);
        si_da_push(mem, action.produces, artifact);
        si_da_push(mem, outputs, artifact);
      }

      si_da_push(mem, scenario.graph.actions, action);
    }

    u64 phantoms = si_da_size(scenario.graph.artifacts);
    sp_for(i, profile.phantom_count) {
      si_da_push(mem, scenario.graph.artifacts, ((sp_dag_model_artifact_t) { .kind = SP_DAG_MODEL_PHANTOM, .producer = -1 }));
      si_da_push(mem, scenario.contents, 0);
    }

    si_da_for(scenario.graph.actions, i) {
      if (!sp_fuzz_chance(&prng, profile.back_density, 8)) {
        continue;
      }
      u64 j = sp_fuzz_range(&prng, i, si_da_size(scenario.graph.actions) - 1);
      sp_dag_model_action_t* later = &scenario.graph.actions[j];
      u64 n = sp_fuzz_below(&prng, si_da_size(later->produces));
      si_da_push(mem, scenario.graph.actions[i].inputs, ((sp_dag_model_input_t) { .artifact = later->produces[n] }));
    }

    si_da_for(scenario.graph.actions, i) {
      sp_dag_model_action_t* action = &scenario.graph.actions[i];
      if (!action->discover) {
        continue;
      }

      u64 declared = si_da_size(action->inputs);
      u64 count = sp_fuzz_below(&prng, profile.obs_count + 1);
      sp_for(j, count) {
        sp_dag_model_input_t input = {
          .artifact = profile.value_count + sp_fuzz_below(&prng, profile.source_count),
          .observed = true,
        };
        if (sp_fuzz_chance(&prng, profile.absent_pct, 16)) {
          input.artifact = phantoms + sp_fuzz_below(&prng, profile.phantom_count);
        }
        else if (i && sp_fuzz_chance(&prng, profile.obs_output_pct, 16)) {
          sp_dag_model_action_t* owner = &scenario.graph.actions[sp_fuzz_below(&prng, i)];
          u64 output = owner->produces[sp_fuzz_below(&prng, si_da_size(owner->produces))];
          if (scenario.graph.artifacts[output].kind == SP_DAG_MODEL_OUTPUT) {
            input.artifact = output;
            si_da_push(mem, action->orders, output);
          }
        }
        si_da_push(mem, action->inputs, input);
      }
      u64 observed = si_da_size(action->inputs) - declared;
      if (observed && observed < profile.obs_limit && sp_fuzz_chance(&prng, 1, 8)) {
        sp_dag_model_input_t dup = action->inputs[declared + sp_fuzz_below(&prng, observed)];
        si_da_push(mem, action->inputs, dup);
      }
    }

    scenario.graph.order = sp_dag_model_order(mem, &scenario.graph);
    scenario.cyclic = si_da_size(scenario.graph.order) < si_da_size(scenario.graph.actions);
    if (!profile.back_density) {
      sp_assert(!scenario.cyclic);
    }

    si_da(u64)* history = sp_alloc_n(mem, si_da(u64), profile.source_count);
    sp_for(i, profile.source_count) {
      si_da_push(mem, history[i], scenario.contents[profile.value_count + i]);
    }

    sp_for(i, profile.steps + 1) {
      step_t step = { .kind = STEP_RUN };
      if (i < profile.steps) {
        step.kind = (step_kind_t)sp_fuzz_weighted(&prng, profile.step_weights, STEP_COUNT);
      }
      if (!sp_fuzz_chance(&prng, 1, 2)) {
        step.tick = sp_fuzz_range(&prng, 1, 2 * profile.granularity);
      }
      switch (step.kind) {
        case STEP_MUTATE: {
          u64 source = sp_fuzz_below(&prng, profile.source_count);
          step.artifact = profile.value_count + source;
          step.content = pick_content(&prng, &profile);
          si_da_push(mem, history[source], step.content);
          break;
        }
        case STEP_REVERT: {
          u64 source = sp_fuzz_below(&prng, profile.source_count);
          step.artifact = profile.value_count + source;
          step.content = history[source][sp_fuzz_below(&prng, si_da_size(history[source]))];
          si_da_push(mem, history[source], step.content);
          break;
        }
        case STEP_TOUCH: {
          u64 pick = sp_fuzz_below(&prng, profile.source_count + si_da_size(outputs));
          step.artifact = pick < profile.source_count
            ? profile.value_count + pick
            : outputs[pick - profile.source_count];
          break;
        }
        case STEP_DELETE: {
          step.artifact = outputs[sp_fuzz_below(&prng, si_da_size(outputs))];
          break;
        }
        case STEP_PHANTOM: {
          step.artifact = phantoms + sp_fuzz_below(&prng, profile.phantom_count);
          step.content = pick_content(&prng, &profile);
          break;
        }
        case STEP_BLOB:
        case STEP_EVICT: {
          step.entropy = sp_fuzz_next(&prng);
          break;
        }
        case STEP_MEMBER: {
          step.artifact = outputs[sp_fuzz_below(&prng, si_da_size(outputs))];
          step.content = pick_content(&prng, &profile);
          step.entropy = sp_fuzz_next(&prng);
          break;
        }
        case STEP_RUN:
        case STEP_FORGET:
        case STEP_COUNT: {
          break;
        }
      }
      si_da_push(mem, scenario.steps, step);
    }

    fault_t fault = sp_zero;
    switch (sp_fuzz_below(&prng, 8)) {
      case 0: {
        fault = (fault_t) {
          .kind = FAULT_EIO,
          .eio = { .seed = sp_fuzz_next(&prng), .rate = sp_fuzz_range(&prng, 8, 512) },
        };
        break;
      }
      case 1: {
        fault = (fault_t) { .kind = FAULT_CRASH, .entropy = sp_fuzz_next(&prng) };
        break;
      }
      default: {
        break;
      }
    }
    // Any run can take the fault. When the last one does, the run after it recovers and the one after that finds nothing to do.
    if (fault.kind != FAULT_NONE && profile.faults) {
      si_da(u64) runs = sp_zero;
      si_da_for(scenario.steps, i) {
        if (scenario.steps[i].kind == STEP_RUN) {
          si_da_push(mem, runs, i);
        }
      }
      u64 at = runs[sp_fuzz_below(&prng, si_da_size(runs))];
      scenario.steps[at].fault = fault;
      if (at + 1 == si_da_size(scenario.steps)) {
        sp_for(i, 2) {
          si_da_push(mem, scenario.steps, ((step_t) { .kind = STEP_RUN }));
        }
      }
    }

    scenario.schedule = (sp_fuzz_prng_t) { .state = sp_fuzz_next(&prng) };

    sp_str_t repro = sp_fmt(mem, "{} --iter {}", sp_fmt_str(flags), sp_fmt_uint(iter)).value;
    sp_str_t dir = sp_zero;
    if (!sp_str_empty(s.render)) {
      dir = render_iteration(mem, s.render, &scenario, profile.big, iter, repro);
    }

    si_da(u64) points = sp_zero;
    err_t err = simulate(mem, &scenario, &points);
    if (s.sweep) {
      static const fault_kind_t kinds [] = { FAULT_AT, FAULT_FROM };
      u64 run = 0;
      for (u64 i = 0; !err && i < si_da_size(scenario.steps); i++) {
        if (scenario.steps[i].kind != STEP_RUN) {
          continue;
        }
        scenario_t cut = scenario;
        cut.steps = SP_NULLPTR;
        sp_for(j, i + 1) {
          si_da_push(mem, cut.steps, scenario.steps[j]);
        }
        sp_for(j, 2) {
          si_da_push(mem, cut.steps, ((step_t) { .kind = STEP_RUN }));
        }
        for (u64 j = 1; !err && j <= points[run]; j++) {
          for (u64 k = 0; !err && k < sp_carr_len(kinds); k++) {
            cut.steps[i].fault = (fault_t) { .kind = kinds[k], .nth = j };
            si_da(u64) replayed = sp_zero;
            err = simulate(mem, &cut, &replayed);
          }
        }
        if (err && !sp_str_empty(s.render)) {
          render_iteration(mem, s.render, &cut, profile.big, iter, repro);
        }
        run++;
      }
    }

    if (err) {
      failed++;
      failures[err]++;

      sp_io_file_writer_t failure = sp_zero;
      if (!sp_str_empty(s.render) && !sp_io_file_writer_from_path(&failure, sp_fs_join_path(mem, dir, sp_str_lit("failure.json")))) {
        sp_fmt_io(&failure.base, "{{\"err\":{},\"str\":\"{}\",\"seed\":\"0x{:x}\",\"iter\":{},\"repro\":\"{}\"}}\n",
          sp_fmt_uint((u64)err), sp_fmt_str(err_str(err)), sp_fmt_uint(sp_fuzz_seed_get()), sp_fmt_uint(iter), sp_fmt_str(repro));
        sp_io_file_writer_close(&failure);
      }

      sp_str_t message = sp_fmt(mem, "fuzz: {} (repro: {})", sp_fmt_str(err_str(err)), sp_fmt_str(repro)).value;
      if (prompt) {
        sp_prompt_log_str(prompt, message);
      }
      else {
        sp_fmt_io(out, "{}\n", sp_fmt_str(message));
      }
    }
    sp_mem_arena_destroy(arena);

    if (err && !s.keep_going) {
      c->status = (s32)err;
      break;
    }

    if (prompt) {
      sp_mem_arena_marker_t a = sp_mem_begin_scratch();
      sp_str_t status = failed
        ? sp_fmt(a.mem, "{}/{} iterations, {} failed", sp_fmt_uint(iter + 1), sp_fmt_uint(s.opts.iters), sp_fmt_uint(failed)).value
        : sp_fmt(a.mem, "{}/{} iterations", sp_fmt_uint(iter + 1), sp_fmt_uint(s.opts.iters)).value;
      sp_prompt_send_status_str(prompt, status);
      sp_mem_end_scratch(a);

      sp_prompt_send_progress_f32(prompt, (f32)(iter + 1) / (f32)s.opts.iters);
      sp_prompt_app_on_poll(&app);
      if (sp_prompt_cancelled(prompt)) {
        c->status = 1;
        break;
      }
    }
  }

  bool ok = !failed && !c->status;
  if (prompt) {
    sp_prompt_set_state(prompt, ok ? SP_PROMPT_STATE_SUBMIT : SP_PROMPT_STATE_ERROR);
    sp_prompt_app_on_poll(&app);
    sp_prompt_end(prompt);
  }
  else if (ok) {
    sp_fmt_io(out, "fuzz: {} iterations passed\n", sp_fmt_uint(done));
  }

  if (failed && s.keep_going) {
    sp_fmt_io(out, "fuzz: {} of {} iterations failed\n", sp_fmt_uint(failed), sp_fmt_uint(s.opts.iters));
    sp_carr_for(failures, i) {
      if (!failures[i]) continue;
      sp_fmt_io(out, "  {}: {}\n", sp_fmt_uint(failures[i]), sp_fmt_str(err_str((err_t)i)));
    }
    c->status = 1;
  }

  return SP_CLI_OK;
}

s32 main(s32 num_args, c8** args) {
  cli_t config = {
    .iters = -1,
    .iter = -1,
  };

  sp_cli_cmd_t root = {
    .name = "fuzz_dag",
    .summary = "Deterministic fuzzer for the content-addressed DAG",
    .opts = {
      {
        .brief = 'n',
        .name = "iters",
        .kind = SP_CLI_OPT_S64,
        .summary = "Number of iterations to run",
        .placeholder = "N",
        .ptr = &config.iters,
      },
      {
        .brief = 'i',
        .name = "iter",
        .kind = SP_CLI_OPT_S64,
        .summary = "Run a single iteration, e.g. to replay a dumped failure; overrides --iters",
        .placeholder = "ITER",
        .ptr = &config.iter,
      },
      {
        .brief = 's',
        .name = "seed",
        .kind = SP_CLI_OPT_CSTR,
        .summary = "PRNG seed, decimal or 0x-hex; random when unset",
        .placeholder = "SEED",
        .ptr = &config.seed,
      },
      {
        .brief = 'c',
        .name = "config",
        .kind = SP_CLI_OPT_CSTR,
        .summary = "TOML config with [profile.NAME] tables; profile 'default' applies unless --profile is given",
        .placeholder = "FILE",
        .ptr = &config.file,
      },
      {
        .brief = 'p',
        .name = "profile",
        .kind = SP_CLI_OPT_CSTR,
        .summary = "Profile to run from the config (implies --config fuzz.toml when unset)",
        .placeholder = "NAME",
        .ptr = &config.profile,
      },
      {
        .brief = 'd',
        .name = "dry-run",
        .kind = SP_CLI_OPT_BOOLEAN,
        .summary = "Resolve the config and print the effective settings without running",
        .ptr = &config.dry_run,
      },
      {
        .brief = 'k',
        .name = "keep-going",
        .kind = SP_CLI_OPT_BOOLEAN,
        .summary = "Run every iteration instead of stopping at the first failure",
        .ptr = &config.keep_going,
      },
      {
        .brief = 'w',
        .name = "sweep",
        .kind = SP_CLI_OPT_BOOLEAN,
        .summary = "Replay each iteration per fault point, failing it transiently and then persistently",
        .ptr = &config.sweep,
      },
      {
        .brief = 'r',
        .name = "render",
        .kind = SP_CLI_OPT_CSTR,
        .summary = "Render each iteration into DIR/NNN/ with everything needed to replay it",
        .placeholder = "DIR",
        .ptr = &config.render,
      },
    },
    .handler = run,
  };

  switch (sp_cli_run((sp_cli_desc_t) {
    .root = &root,
    .args = (const c8**)args,
    .num_args = num_args,
    .user_data = &config,
  })) {
    case SP_CLI_OK:       return config.status;
    case SP_CLI_HELP:
    case SP_CLI_CONTINUE: return 0;
    case SP_CLI_ERR:      return 1;
  }
  sp_unreachable_return(1);
}
