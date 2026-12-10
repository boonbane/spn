#include "model.h"

void sp_dag_model_init(sp_dag_model_t* model, sp_mem_t mem, const sp_dag_model_graph_t* graph) {
  *model = (sp_dag_model_t) {
    .mem = mem,
    .graph = graph,
    .files = sp_da_new(mem, sp_dag_model_file_t),
    .phantoms = sp_da_new(mem, sp_dag_model_file_t),
    .pathsets = sp_da_new(mem, sp_dag_model_pathset_t),
    .entries = sp_da_new(mem, sp_dag_model_entry_t),
    .blobs = sp_da_new(mem, sp_dag_model_blob_t),
  };
  sp_da_for(graph->artifacts, it) {
    sp_da_push(model->files, (sp_dag_model_file_t) sp_zero);
  }
  sp_for(it, graph->phantoms) {
    sp_da_push(model->phantoms, (sp_dag_model_file_t) sp_zero);
  }
}

sp_str_t sp_dag_model_output(sp_mem_t mem, u64 identity, const sp_str_t* inputs, u64 count, u64 artifact) {
  return (sp_str_t) sp_zero;
}

void sp_dag_model_run(sp_dag_model_t* model, bool* executed) {
}
