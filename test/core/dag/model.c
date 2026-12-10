#include "unit.h"

#include "dag/model.h"

#define MODEL_TEST_MAX_ACTIONS 2
#define MODEL_TEST_MAX_OPS 6
#define MODEL_TEST_FILES 26

typedef enum {
  MODEL_OP_DONE,
  MODEL_OP_RUN,
  MODEL_OP_WRITE,
  MODEL_OP_PHANTOM,
  MODEL_OP_VANISH,
  MODEL_OP_DELETE,
  MODEL_OP_EVICT_ENTRY,
  MODEL_OP_EVICT_BLOB,
  MODEL_OP_FORGET,
} op_kind_t;

typedef struct {
  bool discover;
  const c8* consumes;
  const c8* orders;
  const c8* observes;
  const c8* probes;
  const c8* produces;
} action_t;

typedef struct {
  bool executed [MODEL_TEST_MAX_ACTIONS];
} expect_t;

typedef struct {
  op_kind_t kind;
  c8 file;
  const c8* bytes;
  expect_t expect;
} op_t;

typedef struct {
  const c8* name;
  action_t actions [MODEL_TEST_MAX_ACTIONS];
  op_t ops [MODEL_TEST_MAX_OPS];
} test_t;

static const test_t tests [] = {
  {
    .name = "cold_executes",
    .actions = {
      { .consumes = "A", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
    },
  },
  {
    .name = "warm_hits",
    .actions = {
      { .consumes = "A", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_RUN },
    },
  },
  {
    .name = "changed_input_executes",
    .actions = {
      { .consumes = "A", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_WRITE, .file = 'A', .bytes = "B" },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
    },
  },
  {
    .name = "reverted_input_hits",
    .actions = {
      { .consumes = "A", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_WRITE, .file = 'A', .bytes = "B" },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_WRITE, .file = 'A', .bytes = "A" },
      { .kind = MODEL_OP_RUN },
    },
  },
  {
    .name = "deleted_output_hits",
    .actions = {
      { .consumes = "A", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_DELETE, .file = 'X' },
      { .kind = MODEL_OP_RUN },
    },
  },
  {
    .name = "evicted_entry_executes",
    .actions = {
      { .consumes = "A", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_EVICT_ENTRY },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
    },
  },
  {
    .name = "evicted_blob_hits_while_output_settled",
    .actions = {
      { .consumes = "A", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_EVICT_BLOB },
      { .kind = MODEL_OP_RUN },
    },
  },
  {
    .name = "evicted_blob_executes_once_output_deleted",
    .actions = {
      { .consumes = "A", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_EVICT_BLOB },
      { .kind = MODEL_OP_DELETE, .file = 'X' },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
    },
  },
  {
    .name = "changed_input_executes_downstream",
    .actions = {
      { .consumes = "A", .produces = "X" },
      { .consumes = "X", .produces = "Y" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true, true } } },
      { .kind = MODEL_OP_WRITE, .file = 'A', .bytes = "B" },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true, true } } },
    },
  },
  {
    .name = "order_edge_is_not_keyed",
    .actions = {
      { .consumes = "A", .produces = "X" },
      { .consumes = "B", .orders = "X", .produces = "Y" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true, true } } },
      { .kind = MODEL_OP_WRITE, .file = 'A', .bytes = "B" },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true, false } } },
    },
  },
  {
    .name = "discovered_warm_hits",
    .actions = {
      { .discover = true, .consumes = "A", .observes = "B", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_RUN },
    },
  },
  {
    .name = "observed_change_executes",
    .actions = {
      { .discover = true, .consumes = "A", .observes = "B", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_WRITE, .file = 'B', .bytes = "C" },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
    },
  },
  {
    .name = "appeared_probe_executes",
    .actions = {
      { .discover = true, .consumes = "A", .probes = "P", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_PHANTOM, .file = 'P', .bytes = "A" },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
    },
  },
  {
    .name = "changed_probe_executes",
    .actions = {
      { .discover = true, .consumes = "A", .probes = "P", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_PHANTOM, .file = 'P', .bytes = "A" },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_PHANTOM, .file = 'P', .bytes = "B" },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
    },
  },
  {
    .name = "vanished_probe_executes",
    .actions = {
      { .discover = true, .consumes = "A", .probes = "P", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_PHANTOM, .file = 'P', .bytes = "A" },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_VANISH, .file = 'P' },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
    },
  },
  {
    .name = "pathset_follows_last_execution",
    .actions = {
      { .discover = true, .consumes = "A", .probes = "P", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_PHANTOM, .file = 'P', .bytes = "A" },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_RUN },
    },
  },
  {
    .name = "forgotten_pathset_executes",
    .actions = {
      { .discover = true, .consumes = "A", .observes = "B", .produces = "X" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
      { .kind = MODEL_OP_FORGET },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true } } },
    },
  },
  {
    .name = "observed_output_change_executes",
    .actions = {
      { .consumes = "A", .produces = "X" },
      { .discover = true, .orders = "X", .observes = "X", .produces = "Y" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true, true } } },
      { .kind = MODEL_OP_WRITE, .file = 'A', .bytes = "B" },
      { .kind = MODEL_OP_RUN, .expect = { .executed = { true, true } } },
    },
  },
};

sp_test_each(dag_model, ops, test_t, tests) {
  sp_mem_t mem = sp_test_arena(t);
  static const c8 letters [] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";

  sp_dag_model_graph_t graph = {
    .artifacts = sp_da_new(mem, sp_dag_model_artifact_t),
    .actions = sp_da_new(mem, sp_dag_model_action_t),
    .order = sp_da_new(mem, u64),
    .phantoms = MODEL_TEST_FILES,
  };
  sp_for(n, MODEL_TEST_FILES) {
    sp_da_push(graph.artifacts, ((sp_dag_model_artifact_t) { .kind = SP_DAG_MODEL_SOURCE, .producer = -1 }));
  }
  sp_carr_for(it->actions, n) {
    const action_t* spec = &it->actions[n];
    if (!spec->produces) {
      break;
    }
    sp_dag_model_action_t action = {
      .discover = spec->discover,
      .identity = n,
      .consumes = sp_da_new(mem, u64),
      .orders = sp_da_new(mem, u64),
      .produces = sp_da_new(mem, u64),
      .obs = sp_da_new(mem, sp_dag_model_obs_t),
    };
    for (const c8* file = spec->consumes; file && *file; file++) {
      sp_da_push(action.consumes, (u64)(*file - 'A'));
    }
    for (const c8* file = spec->orders; file && *file; file++) {
      sp_da_push(action.orders, (u64)(*file - 'A'));
    }
    for (const c8* file = spec->observes; file && *file; file++) {
      sp_da_push(action.obs, ((sp_dag_model_obs_t) { .artifact = (u64)(*file - 'A') }));
    }
    for (const c8* file = spec->probes; file && *file; file++) {
      sp_da_push(action.obs, ((sp_dag_model_obs_t) { .probe = true, .phantom = (u64)(*file - 'A') }));
    }
    for (const c8* file = spec->produces; *file; file++) {
      graph.artifacts[*file - 'A'] = (sp_dag_model_artifact_t) { .kind = SP_DAG_MODEL_OUTPUT, .producer = n };
      sp_da_push(action.produces, (u64)(*file - 'A'));
    }
    sp_da_push(graph.actions, action);
    sp_da_push(graph.order, (u64)n);
  }

  sp_dag_model_t model = sp_zero;
  sp_dag_model_init(&model, mem, &graph);
  sp_da_for(graph.artifacts, n) {
    if (graph.artifacts[n].kind == SP_DAG_MODEL_SOURCE) {
      model.files[n] = (sp_dag_model_file_t) { .present = true, .bytes = { .data = &letters[n], .len = 1 } };
    }
  }

  sp_carr_for(it->ops, n) {
    const op_t* op = &it->ops[n];
    switch (op->kind) {
      case MODEL_OP_DONE: {
        break;
      }
      case MODEL_OP_RUN: {
        bool executed [MODEL_TEST_MAX_ACTIONS] = sp_zero;
        sp_dag_model_run(&model, executed);
        sp_da_for(graph.actions, at) {
          sp_expect_eq(t, op->expect.executed[at], executed[at]);
          sp_da_for(graph.actions[at].produces, pt) {
            sp_expect(t, model.files[graph.actions[at].produces[pt]].present);
          }
        }
        break;
      }
      case MODEL_OP_WRITE: {
        model.files[op->file - 'A'] = (sp_dag_model_file_t) { .present = true, .bytes = sp_cstr_as_str(op->bytes) };
        break;
      }
      case MODEL_OP_PHANTOM: {
        model.phantoms[op->file - 'A'] = (sp_dag_model_file_t) { .present = true, .bytes = sp_cstr_as_str(op->bytes) };
        break;
      }
      case MODEL_OP_VANISH: {
        model.phantoms[op->file - 'A'] = (sp_dag_model_file_t) sp_zero;
        break;
      }
      case MODEL_OP_DELETE: {
        model.files[op->file - 'A'] = (sp_dag_model_file_t) sp_zero;
        break;
      }
      case MODEL_OP_EVICT_ENTRY: {
        sp_must(t, !sp_da_empty(model.entries));
        model.entries[0] = *sp_da_back(model.entries);
        sp_da_pop(model.entries);
        break;
      }
      case MODEL_OP_EVICT_BLOB: {
        sp_must(t, !sp_da_empty(model.blobs));
        model.blobs[0] = *sp_da_back(model.blobs);
        sp_da_pop(model.blobs);
        break;
      }
      case MODEL_OP_FORGET: {
        sp_da_clear(model.pathsets);
        break;
      }
    }
  }

  return SP_OK;
}
