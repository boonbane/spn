#include "sp.h"

#include "array/array.h"
#include "dag/dag.h"
#include "dag/model.h"
#include "dag/node.h"
#include "dag/run.h"
#include "fuzz/fuzz.h"
#include "paths/paths.h"
#include "sim/sim.h"
#include "simulate.h"
#include "thread_pool/thread_pool.h"

#define store_dir   ((spn_path_t) { .root = SPN_PATH_ROOT_NONE, .sub = sp_str_lit("/store") })
#define cache_dir   ((spn_path_t) { .root = SPN_PATH_ROOT_NONE, .sub = sp_str_lit("/cache") })
#define pathset_dir ((spn_path_t) { .root = SPN_PATH_ROOT_NONE, .sub = sp_str_lit("/manifests") })
#define scratch_dir ((spn_path_t) { .root = SPN_PATH_ROOT_NONE, .sub = sp_str_lit("/scratch") })
#define hints_file  ((spn_path_t) { .root = SPN_PATH_ROOT_NONE, .sub = sp_str_lit("/files") })

typedef struct {
  u64 action;
  u64 artifact;
  u64 content;
} order_t;

typedef struct {
  spn_err_t err;
  si_da(u64) executed;
  si_da(const sp_dag_model_file_t*) inputs;
  si_da(order_t) orders;
} run_t;

typedef struct {
  const sp_dag_model_graph_t* graph;
  const u64* contents;
  sp_mem_t mem;
  si_da(spn_dag_id_t) artifacts;
  run_t* run;
  u64 action;
} node_ctx_t;

typedef struct {
  u64 action;
  const sp_dag_model_file_t* inputs;
} ran_t;

static sp_str_t content_str(sp_mem_t mem, u64 content) {
  return sp_fmt(mem, "{:0>16x}", sp_fmt_uint(content)).value;
}

// A faulted run can leave any bytes on disk, and they still have to read back as some content
static u64 content_of(sp_str_t bytes) {
  u64 content = 0;
  if (bytes.len <= 16 && sp_parse_hex_ex(bytes, &content)) {
    return content;
  }
  return sp_hash_bytes(bytes.data, bytes.len, 0);
}

static sp_str_t member_path(sp_mem_t mem, u64 member) {
  if (member % 3 == 2) {
    return sp_fmt(mem, "d{}/m{}", sp_fmt_uint(member), sp_fmt_uint(member)).value;
  }
  return sp_fmt(mem, "m{}", sp_fmt_uint(member)).value;
}

static u64 tree_members(const sp_dag_model_graph_t* graph, u64 artifact) {
  return si_da_size(graph->actions[graph->artifacts[artifact].producer].inputs);
}

static sp_err_t read_tree(sp_mem_t mem, sp_path_t dir, u64 members, u64* tree) {
  sp_dag_model_file_t* files = sp_alloc_n(mem, sp_dag_model_file_t, members ? members : 1);
  sp_for(i, members) {
    sp_str_t bytes = sp_zero;
    sp_err_t err = sp_fs_read_at(mem, sp_path_join(mem, dir, member_path(mem, i)), &bytes);
    if (err && err != SP_ERR_SYS_NOT_FOUND) {
      return err;
    }
    files[i] = err ? (sp_dag_model_file_t) sp_zero : (sp_dag_model_file_t) { .present = true, .content = content_of(bytes) };
  }
  *tree = sp_dag_model_tree(files, members);
  return SP_OK;
}

static u64 read_artifact(sp_mem_t mem, const sp_dag_model_graph_t* graph, u64 artifact) {
  sp_str_t path = sp_dag_model_path(mem, graph, artifact);
  if (graph->artifacts[artifact].kind == SP_DAG_MODEL_TREE) {
    u64 tree = 0;
    read_tree(mem, sp_path_from_str(path), tree_members(graph, artifact), &tree);
    return tree;
  }
  sp_str_t bytes = sp_zero;
  sp_fs_read(mem, path, &bytes);
  return content_of(bytes);
}

static spn_err_t on_execute(const si_dag_ctx_t* handle, void* user_data) {
  node_ctx_t* c = (node_ctx_t*)user_data;
  const sp_dag_model_graph_t* graph = c->graph;
  const sp_dag_model_action_t* action = &graph->actions[c->action];
  c->run->executed[c->action]++;

  si_da_for(action->orders, i) {
    si_da_push(c->mem, c->run->orders, ((order_t) {
      .action = c->action,
      .artifact = action->orders[i],
      .content = read_artifact(c->mem, graph, action->orders[i]),
    }));
  }

  u64 count = si_da_size(action->inputs);
  sp_dag_model_file_t* inputs = sp_alloc_n(c->mem, sp_dag_model_file_t, count ? count : 1);
  si_da_for(action->inputs, i) {
    u64 artifact = action->inputs[i].artifact;
    sp_dag_model_kind_t kind = graph->artifacts[artifact].kind;
    sp_str_t bytes = sp_zero;

    if (action->inputs[i].observed) {
      sp_str_t path = sp_dag_model_path(c->mem, graph, artifact);
      spn_dag_obs_kind_t obs = SPN_DAG_OBS_FILE;
      sp_err_t read = sp_fs_read(c->mem, path, &bytes);
      if (kind == SP_DAG_MODEL_PHANTOM && read == SP_ERR_SYS_NOT_FOUND) {
        obs = SPN_DAG_OBS_ABSENT;
        inputs[i] = (sp_dag_model_file_t) sp_zero;
      }
      else if (read) {
        return SPN_ERR_DAG_ACTION;
      }
      else {
        inputs[i] = (sp_dag_model_file_t) { .present = true, .content = content_of(bytes) };
      }
      si_dag_observe(handle, (spn_dag_obs_t) { .kind = obs, .path = spn_path_make(handle->roots, path) });
      continue;
    }

    switch (kind) {
      case SP_DAG_MODEL_VALUE: {
        inputs[i] = (sp_dag_model_file_t) { .present = true, .content = c->contents[artifact] };
        break;
      }
      case SP_DAG_MODEL_SOURCE:
      case SP_DAG_MODEL_OUTPUT: {
        if (sp_fs_read_at(c->mem, si_dag_input_at(handle, c->artifacts[artifact]), &bytes)) {
          return SPN_ERR_DAG_ACTION;
        }
        inputs[i] = (sp_dag_model_file_t) { .present = true, .content = content_of(bytes) };
        break;
      }
      case SP_DAG_MODEL_TREE: {
        u64 tree = 0;
        if (read_tree(c->mem, si_dag_input_at(handle, c->artifacts[artifact]), tree_members(graph, artifact), &tree)) {
          return SPN_ERR_DAG_ACTION;
        }
        inputs[i] = (sp_dag_model_file_t) { .present = true, .content = tree };
        break;
      }
      case SP_DAG_MODEL_PHANTOM: {
        sp_unreachable_case();
      }
    }
  }

  c->run->inputs[c->action] = inputs;

  si_da(sp_dag_model_state_t) outputs = sp_dag_model_produce(c->mem, graph, c->action, inputs);
  si_da_for(action->produces, i) {
    u64 artifact = action->produces[i];
    if (graph->artifacts[artifact].kind == SP_DAG_MODEL_TREE) {
      sp_path_t dir = si_dag_output_at(handle, c->artifacts[artifact]);
      si_da_for(outputs[i].members, j) {
        if (!outputs[i].members[j].present) {
          continue;
        }
        sp_path_t path = sp_path_join(c->mem, dir, member_path(c->mem, j));
        sp_fs_create_parent_at(path);
        if (sp_fs_write_at(path, content_str(c->mem, outputs[i].members[j].content), SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms)) {
          return SPN_ERR_DAG_ACTION;
        }
      }
      continue;
    }
    if (sp_fs_write_at(si_dag_output_at(handle, c->artifacts[artifact]), content_str(c->mem, outputs[i].content), SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms)) {
      return SPN_ERR_DAG_ACTION;
    }
  }
  return SPN_OK;
}

#define must(expr, _err) do { if (!(expr)) { err = _err; goto done; } } while (0)

err_t simulate(sp_mem_t mem, const scenario_t* scenario, si_da(u64)* points) {
  *points = SP_NULLPTR;
  sp_sim_t sim = sp_zero;
  sp_sim_init(&sim, mem);
  sim.granularity = scenario->granularity;
  sim.autotick = 0;
  sp_sim_install(&sim);

  const sp_dag_model_graph_t* graph = &scenario->graph;
  sp_fuzz_prng_t schedule = scenario->schedule;

  sp_fs_create_dir(sp_str_lit("/src"));
  sp_fs_create_dir(sp_str_lit("/out"));
  sp_fs_create_dir(sp_str_lit("/scratch"));
  sp_fs_create_dir(sp_str_lit("/gone"));
  spn_path_roots_t roots = sp_zero;
  spn_path_roots_set(&roots, mem, SPN_PATH_ROOT_PROJECT, sp_path_from_str(sp_str_lit("/out")));
  spn_path_roots_set(&roots, mem, SPN_PATH_ROOT_STORAGE, sp_path_from_str(sp_str_lit("/src")));

  sp_dag_model_t model = sp_zero;
  sp_dag_model_init(&model, mem, graph);
  si_da_for(graph->artifacts, i) {
    switch (graph->artifacts[i].kind) {
      case SP_DAG_MODEL_VALUE: {
        sp_dag_model_write(&model, i, scenario->contents[i]);
        break;
      }
      case SP_DAG_MODEL_SOURCE: {
        sp_dag_model_write(&model, i, scenario->contents[i]);
        sp_fs_write(sp_dag_model_path(mem, graph, i), content_str(mem, scenario->contents[i]), SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms);
        break;
      }
      case SP_DAG_MODEL_OUTPUT:
      case SP_DAG_MODEL_TREE:
      case SP_DAG_MODEL_PHANTOM: {
        break;
      }
    }
  }

  si_da(ran_t) ran = sp_zero;
  u64 last_sys = 0;
  err_t err = OK;

  bool settled = false;
  si_da_for(scenario->steps, i) {
    const step_t* step = &scenario->steps[i];
    sp_sim_advance(&sim, step->tick);
    bool quiet = settled;
    settled = false;
    switch (step->kind) {
      case STEP_MUTATE:
      case STEP_REVERT: {
        sp_dag_model_write(&model, step->artifact, step->content);
        sp_fs_write(sp_dag_model_path(mem, graph, step->artifact), content_str(mem, step->content), SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms);
        break;
      }
      case STEP_TOUCH: {
        sp_sim_touch(&sim, sp_dag_model_path(mem, graph, step->artifact));
        break;
      }
      case STEP_DELETE: {
        if (graph->artifacts[step->artifact].kind == SP_DAG_MODEL_TREE) {
          sp_fs_remove_dir(sp_dag_model_path(mem, graph, step->artifact));
          break;
        }
        sp_fs_remove_file(sp_dag_model_path(mem, graph, step->artifact));
        break;
      }
      case STEP_MEMBER: {
        u64 members = graph->artifacts[step->artifact].kind == SP_DAG_MODEL_TREE ? tree_members(graph, step->artifact) : 0;
        if (!members) {
          break;
        }
        u64 member = step->entropy % members;
        sp_str_t dir = sp_dag_model_path(mem, graph, step->artifact);
        sp_str_t path = sp_fs_join_path(mem, dir, member_path(mem, member));
        if (model.artifacts[step->artifact].members[member].present && (step->entropy >> 32) % 2) {
          sp_fs_remove_file(path);
          break;
        }

        sp_sim_advance(&sim, scenario->granularity);
        sp_fs_create_dir(dir);
        sp_fs_create_parent_at(sp_path_from_str(path));
        sp_fs_write(path, content_str(mem, step->content), SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms);
        break;
      }
      case STEP_PHANTOM: {
        sp_str_t path = sp_dag_model_path(mem, graph, step->artifact);
        if (model.artifacts[step->artifact].present) {
          sp_dag_model_delete(&model, step->artifact);
          sp_fs_remove_file(path);
        }
        else {
          sp_dag_model_write(&model, step->artifact, step->content);
          sp_fs_write(path, content_str(mem, step->content), SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms);
        }
        break;
      }
      case STEP_FORGET: {
        sp_fs_remove_dir_at(spn_path_at(&roots, pathset_dir));
        si_da_clear(ran);
        break;
      }
      case STEP_BLOB:
      case STEP_EVICT: {
        sp_path_t dir = spn_path_at(&roots, step->kind == STEP_BLOB ? store_dir : cache_dir);
        si_da(sp_str_t) files = sp_zero;
        sp_sys_dir_t handle = sp_zero;
        if (!sp_fs_open_dir_at(dir, &handle)) {
          sp_fs_it_t walk = sp_fs_it(mem, handle);
          sp_fs_it_entry_t entry = sp_zero;
          while (sp_fs_it_next(&walk, &entry)) {
            if (entry.kind != SP_FS_KIND_DIR) {
              si_da_push(mem, files, sp_str_copy(mem, entry.path));
            }
          }
          sp_fs_it_deinit(&walk);
          sp_fs_close_dir(handle);
        }
        if (!si_da_empty(files)) {
          sp_fs_remove_file_at(sp_path_join(mem, dir, files[step->entropy % si_da_size(files)]));
        }
        si_da_clear(ran);
        break;
      }
      case STEP_RUN: {
        run_t run = sp_zero;

        switch (step->fault.kind) {
          case FAULT_NONE: {
            break;
          }
          case FAULT_EIO: {
            sp_sim_fault_eio(&sim, step->fault.eio.seed, step->fault.eio.rate);
            break;
          }
          case FAULT_AT: {
            sp_sim_fault_at(&sim, step->fault.nth);
            break;
          }
          case FAULT_FROM: {
            sp_sim_fault_from(&sim, step->fault.nth);
            break;
          }
          case FAULT_CRASH: {
            sp_sim_fault_crash(&sim, 1 + step->fault.entropy % sp_max(last_sys, 256));
            break;
          }
        }

        sp_dag_model_run(&model);

        spn_dag_t* g = spn_dag_new(mem, &roots);

        si_da(spn_dag_id_t) artifacts = sp_zero;
        si_da_for(graph->artifacts, j) {
          spn_dag_id_t id = sp_zero;
          switch (graph->artifacts[j].kind) {
            case SP_DAG_MODEL_VALUE: {
              sp_str_t content = content_str(mem, scenario->contents[j]);
              id = spn_dag_add_value(g, content.data, content.len);
              break;
            }
            case SP_DAG_MODEL_SOURCE:
            case SP_DAG_MODEL_OUTPUT: {
              id = spn_dag_add_file(g, spn_path_make(&roots, sp_dag_model_path(mem, graph, j)));
              break;
            }
            case SP_DAG_MODEL_TREE: {
              id = spn_dag_add_tree(g, spn_path_make(&roots, sp_dag_model_path(mem, graph, j)));
              break;
            }
            case SP_DAG_MODEL_PHANTOM: {
              continue;
            }
          }
          sp_assert(id.index == j);
          si_da_push(mem, artifacts, id);
        }

        si_da_for(graph->actions, j) {
          const sp_dag_model_action_t* action = &graph->actions[j];
          node_ctx_t* node = sp_alloc_type(mem, node_ctx_t);
          *node = (node_ctx_t) {
            .graph = graph,
            .contents = scenario->contents,
            .mem = mem,
            .artifacts = artifacts,
            .run = &run,
            .action = j,
          };

          sp_str_t identity = sp_fmt(mem, "id{}", sp_fmt_uint(action->identity)).value;
          spn_dag_id_t id = spn_dag_add_action(g, (spn_dag_action_config_t) {
            .kind = action->discover ? SPN_DAG_ACTION_DISCOVERED : SPN_DAG_ACTION_STATIC,
            .identity = spn_dag_digest(identity.data, identity.len),
            .execute = on_execute,
            .user_data = node,
          });
          sp_assert(id.index == j);

          si_da_for(action->inputs, k) {
            if (!action->inputs[k].observed) {
              spn_dag_action_add_input(g, id, artifacts[action->inputs[k].artifact]);
            }
          }
          si_da_for(action->orders, k) {
            spn_dag_action_add_order(g, id, artifacts[action->orders[k]]);
          }
          si_da_for(action->produces, k) {
            spn_err_t add_err = spn_dag_action_add_output(g, id, artifacts[action->produces[k]]);
            sp_assert(!add_err);
          }
          si_da_push(mem, run.executed, 0);
          si_da_push(mem, run.inputs, SP_NULLPTR);
        }

        spn_dag_store_t store = sp_zero;
        spn_dag_store_init(&store, (spn_dag_store_config_t) {
          .kind = SPN_DAG_STORE_FILESYSTEM,
          .mem = mem,
          .roots = &roots,
          .dir = store_dir,
        });
        spn_dag_file_cache_t files = sp_zero;
        spn_dag_file_cache_init(&files, mem, &roots);
        spn_dag_file_cache_load(&files, hints_file);
        spn_dag_action_cache_t cache = sp_zero;
        spn_dag_action_cache_init(&cache, mem, &roots, cache_dir);
        spn_dag_obs_table_t discovery = sp_zero;
        spn_dag_obs_table_init(&discovery, mem, &roots, pathset_dir);

        spn_dag_run_t dag_run = {
          .g = g,
          .mem = mem,
          .files = &files,
          .cache = &cache,
          .store = &store,
          .discovery = &discovery,
          .scratch = scratch_dir,
        };

        u64 syscalls = sim.syscalls;
        u64 fail_points = sim.fail_points;
        if (scenario->run_ex) {
          sp_mem_arena_marker_t s = sp_mem_begin_scratch();
          run.err = spn_dag_run_begin(&dag_run, s.mem);
          if (!run.err) {
            u64 actions = si_da_size(graph->actions);
            spn_dag_id_t* ids = sp_alloc_n(s.mem, spn_dag_id_t, actions ? actions : 1);
            u64 n = 0;
            while (true) {
              bool fire = n && sp_fuzz_below(&schedule, 2);
              if (!fire) {
                spn_dag_id_t next = spn_dag_run_next(&dag_run);
                if (next.occupied) {
                  ids[n++] = next;
                  continue;
                }
                if (!n) {
                  break;
                }
              }
              u64 pick = sp_fuzz_below(&schedule, n);
              spn_dag_id_t id = ids[pick];
              ids[pick] = ids[--n];
              spn_dag_run_attempt(&dag_run, id);
              spn_dag_run_complete(&dag_run, id);
            }
            run.err = spn_dag_run_end(&dag_run);
          }
          sp_mem_end_scratch(s);
        }
        else {
          spn_thread_pool_t pool = sp_zero;
          spn_thread_pool_init(&pool, mem, (spn_thread_pool_config_t) sp_zero);
          run.err = spn_dag_run(&dag_run, &pool);
          spn_thread_pool_deinit(&pool);
        }
        spn_dag_file_cache_flush(&files, hints_file);

        si_da_push(mem, *points, sim.fail_points - fail_points);
        last_sys = sim.syscalls - syscalls;

        if (step->fault.kind != FAULT_NONE) {
          sp_sim_fault_clear(&sim);
          sp_sim_crash_restore(&sim);
          si_da_clear(ran);
          break;
        }

        if (scenario->cyclic) {
          must(run.err, ERR_RUN_CYCLIC);
          break;
        }

        must(!run.err, ERR_RUN_FAILED);
        si_da_for(graph->artifacts, j) {
          if (graph->artifacts[j].producer < 0) {
            continue;
          }
          must(sp_dag_model_content(&model, j) == read_artifact(mem, graph, j), ERR_STALE_OUTPUT);
        }
        si_da_for(run.orders, j) {
          must(sp_dag_model_content(&model, run.orders[j].artifact) == run.orders[j].content, ERR_ORDER);
        }

        si_da_for(graph->actions, j) {
          if (!run.executed[j]) {
            continue;
          }
          const sp_dag_model_action_t* action = &graph->actions[j];
          bool spurious = quiet || run.executed[j] > 1;
          ran_t* latest = SP_NULLPTR;
          si_da_for(ran, k) {
            ran_t* prior = &ran[k];
            if (prior->action != j) {
              continue;
            }
            bool same = true;
            si_da_for(action->inputs, l) {
              same = same && prior->inputs[l].present == run.inputs[j][l].present && prior->inputs[l].content == run.inputs[j][l].content;
            }
            spurious = spurious || same;
            latest = prior;
          }
          must(!spurious, ERR_EXEC_SPURIOUS);
          if (action->discover && latest) {
            latest->inputs = run.inputs[j];
          }
          else {
            si_da_push(mem, ran, ((ran_t) { .action = j, .inputs = run.inputs[j] }));
          }
        }
        settled = true;
        break;
      }
      case STEP_COUNT: {
        break;
      }
    }
  }

done:
  sp_sim_remove(&sim);
  return err;
}
