#include "model.h"

static void depend(sp_mem_t mem, const sp_dag_model_graph_t* graph, si_da(u64)* dependents, u64* degree, u64 artifact, u64 at) {
  s64 producer = graph->artifacts[artifact].producer;
  if (producer >= 0) {
    si_da_push(mem, dependents[producer], at);
    degree[at]++;
  }
}

si_da(u64) sp_dag_model_order(sp_mem_t mem, const sp_dag_model_graph_t* graph) {
  u64 actions = si_da_size(graph->actions);
  u64* degree = sp_alloc_n(mem, u64, actions ? actions : 1);
  si_da(u64)* dependents = sp_alloc_n(mem, si_da(u64), actions ? actions : 1);

  si_da_for(graph->actions, i) {
    const sp_dag_model_action_t* action = &graph->actions[i];
    si_da_for(action->inputs, it) {
      if (!action->inputs[it].observed) {
        depend(mem, graph, dependents, degree, action->inputs[it].artifact, i);
      }
    }
    si_da_for(action->orders, it) {
      depend(mem, graph, dependents, degree, action->orders[it], i);
    }
  }

  si_da(u64) order = sp_zero;
  si_da_for(graph->actions, at) {
    if (!degree[at]) {
      si_da_push(mem, order, at);
    }
  }
  for (u64 it = 0; it < si_da_size(order); it++) {
    si_da_for(dependents[order[it]], dt) {
      u64 at = dependents[order[it]][dt];
      if (!--degree[at]) {
        si_da_push(mem, order, at);
      }
    }
  }
  return order;
}

sp_str_t sp_dag_model_path(sp_mem_t mem, const sp_dag_model_graph_t* graph, u64 artifact) {
  switch (graph->artifacts[artifact].kind) {
    case SP_DAG_MODEL_SOURCE:  return sp_fmt(mem, "/src/f{}", sp_fmt_uint(artifact)).value;
    case SP_DAG_MODEL_OUTPUT:  return sp_fmt(mem, "/out/f{}", sp_fmt_uint(artifact)).value;
    case SP_DAG_MODEL_TREE:    return sp_fmt(mem, "/out/t{}", sp_fmt_uint(artifact)).value;
    case SP_DAG_MODEL_PHANTOM: return sp_fmt(mem, "/gone/g{}", sp_fmt_uint(artifact)).value;
    case SP_DAG_MODEL_VALUE:   break;
  }
  sp_unreachable_return(sp_str_lit(""));
}

void sp_dag_model_init(sp_dag_model_t* model, sp_mem_t mem, const sp_dag_model_graph_t* graph) {
  *model = (sp_dag_model_t) {
    .mem = mem,
    .graph = graph,
  };
  si_da_for(graph->artifacts, it) {
    sp_dag_model_state_t state = sp_zero;
    if (graph->artifacts[it].kind == SP_DAG_MODEL_TREE) {
      sp_for(member, si_da_size(graph->actions[graph->artifacts[it].producer].inputs)) {
        si_da_push(mem, state.members, (sp_dag_model_file_t) sp_zero);
      }
    }
    si_da_push(mem, model->artifacts, state);
  }
}

static u64 mix(u64 hash, u64 value) {
  return sp_hash_bytes(&value, sizeof(value), hash);
}

u64 sp_dag_model_tree(const sp_dag_model_file_t* members, u64 count) {
  u64 tree = 0;
  sp_for(it, count) {
    if (members[it].present) {
      tree = mix(mix(tree, it), members[it].content);
    }
  }
  return tree;
}

si_da(sp_dag_model_state_t) sp_dag_model_produce(sp_mem_t mem, const sp_dag_model_graph_t* graph, u64 at, const sp_dag_model_file_t* inputs) {
  const sp_dag_model_action_t* action = &graph->actions[at];
  u64 count = si_da_size(action->inputs);

  si_da(sp_dag_model_state_t) outputs = sp_zero;
  si_da_for(action->produces, it) {
    u64 artifact = action->produces[it];
    sp_dag_model_state_t output = { .present = true };
    if (graph->artifacts[artifact].kind == SP_DAG_MODEL_TREE) {
      sp_for(member, count) {
        sp_dag_model_file_t file = sp_zero;
        if (inputs[member].present) {
          u64 hash = mix(mix(mix(0, action->identity), inputs[member].content), artifact);
          file = (sp_dag_model_file_t) { .present = true, .content = mix(hash, member) };
        }
        si_da_push(mem, output.members, file);
      }
    }
    else {
      u64 hash = mix(mix(0, action->identity), count);
      sp_for(input, count) {
        hash = mix(mix(hash, inputs[input].present), inputs[input].content);
      }
      output.content = mix(hash, artifact);
    }
    si_da_push(mem, outputs, output);
  }
  return outputs;
}

u64 sp_dag_model_content(const sp_dag_model_t* model, u64 artifact) {
  const sp_dag_model_state_t* state = &model->artifacts[artifact];
  if (model->graph->artifacts[artifact].kind == SP_DAG_MODEL_TREE) {
    return sp_dag_model_tree(state->members, si_da_size(state->members));
  }
  return state->content;
}

void sp_dag_model_write(sp_dag_model_t* model, u64 artifact, u64 content) {
  model->artifacts[artifact] = (sp_dag_model_state_t) { .present = true, .content = content };
}

void sp_dag_model_delete(sp_dag_model_t* model, u64 artifact) {
  model->artifacts[artifact] = (sp_dag_model_state_t) sp_zero;
}

void sp_dag_model_run(sp_dag_model_t* model) {
  const sp_dag_model_graph_t* graph = model->graph;

  si_da_for(graph->order, i) {
    u64 at = graph->order[i];
    const sp_dag_model_action_t* action = &graph->actions[at];

    si_da(sp_dag_model_file_t) inputs = sp_zero;
    si_da_for(action->inputs, it) {
      u64 artifact = action->inputs[it].artifact;
      si_da_push(model->mem, inputs, ((sp_dag_model_file_t) { .present = model->artifacts[artifact].present, .content = sp_dag_model_content(model, artifact) }));
    }

    si_da(sp_dag_model_state_t) outputs = sp_dag_model_produce(model->mem, graph, at, inputs);
    si_da_for(action->produces, it) {
      u64 artifact = action->produces[it];
      sp_dag_model_state_t* state = &model->artifacts[artifact];
      state->present = true;
      if (graph->artifacts[artifact].kind == SP_DAG_MODEL_TREE) {
        si_da_for(outputs[it].members, mt) {
          state->members[mt] = outputs[it].members[mt];
        }
      }
      else {
        state->content = outputs[it].content;
      }
    }
  }
}
