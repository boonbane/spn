#ifndef SP_DAG_MODEL_H
#define SP_DAG_MODEL_H

#include "sp.h"

#include "array/array.h"

typedef enum {
  SP_DAG_MODEL_VALUE,
  SP_DAG_MODEL_SOURCE,
  SP_DAG_MODEL_OUTPUT,
  SP_DAG_MODEL_TREE,
  SP_DAG_MODEL_PHANTOM,
} sp_dag_model_kind_t;

typedef struct {
  sp_dag_model_kind_t kind;
  s64 producer;
} sp_dag_model_artifact_t;

typedef struct {
  u64 artifact;
  bool observed;
} sp_dag_model_input_t;

typedef struct {
  bool discover;
  u64 identity;
  si_da(sp_dag_model_input_t) inputs;
  si_da(u64) orders;
  si_da(u64) produces;
} sp_dag_model_action_t;

typedef struct {
  si_da(sp_dag_model_artifact_t) artifacts;
  si_da(sp_dag_model_action_t) actions;
  si_da(u64) order;
} sp_dag_model_graph_t;

typedef struct {
  bool present;
  u64 content;
} sp_dag_model_file_t;

typedef struct {
  bool present;
  union {
    u64 content;
    si_da(sp_dag_model_file_t) members;
  };
} sp_dag_model_state_t;

typedef struct {
  sp_mem_t mem;
  const sp_dag_model_graph_t* graph;
  si_da(sp_dag_model_state_t) artifacts;
} sp_dag_model_t;

si_da(u64) sp_dag_model_order(sp_mem_t mem, const sp_dag_model_graph_t* graph);
sp_str_t   sp_dag_model_path(sp_mem_t mem, const sp_dag_model_graph_t* graph, u64 artifact);
void       sp_dag_model_init(sp_dag_model_t* model, sp_mem_t mem, const sp_dag_model_graph_t* graph);
u64        sp_dag_model_tree(const sp_dag_model_file_t* members, u64 count);
si_da(sp_dag_model_state_t) sp_dag_model_produce(sp_mem_t mem, const sp_dag_model_graph_t* graph, u64 action, const sp_dag_model_file_t* inputs);
u64        sp_dag_model_content(const sp_dag_model_t* model, u64 artifact);
void       sp_dag_model_write(sp_dag_model_t* model, u64 artifact, u64 content);
void       sp_dag_model_delete(sp_dag_model_t* model, u64 artifact);
void       sp_dag_model_run(sp_dag_model_t* model);

#endif
