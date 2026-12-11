#include "unit.h"

#include "dag/model.h"

#define MODEL_TEST_MAX_ACTIONS 3
#define MODEL_TEST_MAX_OPS 8
#define MODEL_TEST_FILES 26

typedef enum {
  MODEL_OP_DONE,
  MODEL_OP_RUN,
  MODEL_OP_WRITE,
  MODEL_OP_DELETE,
} op_kind_t;

typedef struct {
  const c8* consumes;
  const c8* probes;
  const c8* trees;
} action_t;

typedef struct {
  const c8* members;
} expect_t;

typedef struct {
  op_kind_t kind;
  c8 file;
  c8 content;
  expect_t expect;
} op_t;

typedef struct {
  const c8* name;
  action_t actions [MODEL_TEST_MAX_ACTIONS];
  op_t ops [MODEL_TEST_MAX_OPS];
} test_t;

static const test_t tests [] = {
  {
    .name = "tree_members_follow_inputs",
    .actions = {
      { .consumes = "A", .probes = "P", .trees = "T" },
    },
    .ops = {
      { .kind = MODEL_OP_RUN, .expect = { .members = "T0" } },
      { .kind = MODEL_OP_WRITE, .file = 'P', .content = 'A' },
      { .kind = MODEL_OP_RUN, .expect = { .members = "T01" } },
      { .kind = MODEL_OP_DELETE, .file = 'P' },
      { .kind = MODEL_OP_RUN, .expect = { .members = "T0" } },
    },
  },
};

sp_test_each(dag_model, ops, test_t, tests) {
  sp_mem_t mem = sp_test_arena(t);
  static const c8 letters [] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";

  sp_dag_model_graph_t graph = sp_zero;
  sp_for(n, MODEL_TEST_FILES) {
    si_da_push(mem, graph.artifacts, ((sp_dag_model_artifact_t) { .kind = SP_DAG_MODEL_SOURCE, .producer = -1 }));
  }
  sp_carr_for(it->actions, n) {
    const action_t* spec = &it->actions[n];
    if (!spec->trees) {
      break;
    }
    sp_dag_model_action_t action = {
      .identity = n,
    };
    for (const c8* file = spec->consumes; file && *file; file++) {
      si_da_push(mem, action.inputs, ((sp_dag_model_input_t) { .artifact = (u64)(*file - 'A') }));
    }
    for (const c8* file = spec->probes; file && *file; file++) {
      graph.artifacts[*file - 'A'] = (sp_dag_model_artifact_t) { .kind = SP_DAG_MODEL_PHANTOM, .producer = -1 };
      si_da_push(mem, action.inputs, ((sp_dag_model_input_t) { .artifact = (u64)(*file - 'A'), .observed = true }));
    }
    for (const c8* file = spec->trees; file && *file; file++) {
      graph.artifacts[*file - 'A'] = (sp_dag_model_artifact_t) { .kind = SP_DAG_MODEL_TREE, .producer = n };
      si_da_push(mem, action.produces, (u64)(*file - 'A'));
    }
    si_da_push(mem, graph.actions, action);
  }
  graph.order = sp_dag_model_order(mem, &graph);

  sp_dag_model_t model = sp_zero;
  sp_dag_model_init(&model, mem, &graph);
  si_da_for(graph.artifacts, n) {
    if (graph.artifacts[n].kind == SP_DAG_MODEL_SOURCE) {
      sp_dag_model_write(&model, n, (u64)letters[n]);
    }
  }

  sp_carr_for(it->ops, n) {
    const op_t* op = &it->ops[n];
    switch (op->kind) {
      case MODEL_OP_DONE: {
        break;
      }
      case MODEL_OP_RUN: {
        sp_dag_model_run(&model);
        si_da_for(graph.actions, at) {
          si_da_for(graph.actions[at].produces, pt) {
            sp_expect(t, model.artifacts[graph.actions[at].produces[pt]].present);
          }
        }
        if (op->expect.members) {
          const sp_dag_model_file_t* members = model.artifacts[op->expect.members[0] - 'A'].members;
          si_da_for(members, mt) {
            bool listed = false;
            for (const c8* member = op->expect.members + 1; *member; member++) {
              listed = listed || (u64)(*member - '0') == mt;
            }
            sp_expect_eq(t, listed, members[mt].present);
          }
        }
        break;
      }
      case MODEL_OP_WRITE: {
        sp_dag_model_write(&model, op->file - 'A', (u64)op->content);
        break;
      }
      case MODEL_OP_DELETE: {
        sp_dag_model_delete(&model, op->file - 'A');
        break;
      }
    }
  }

  return SP_OK;
}
