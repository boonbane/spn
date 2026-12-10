#ifndef SP_DAG_MODEL_H
#define SP_DAG_MODEL_H

#include "sp.h"

typedef enum {
  SP_DAG_MODEL_VALUE,
  SP_DAG_MODEL_SOURCE,
  SP_DAG_MODEL_OUTPUT,
} sp_dag_model_kind_t;

typedef struct {
  sp_dag_model_kind_t kind;
  s64 producer;
} sp_dag_model_artifact_t;

typedef struct {
  bool probe;
  u64 artifact;
  u64 phantom;
} sp_dag_model_obs_t;

typedef struct {
  bool discover;
  u64 identity;
  sp_da(u64) consumes;
  sp_da(u64) orders;
  sp_da(u64) produces;
  sp_da(sp_dag_model_obs_t) obs;
} sp_dag_model_action_t;

typedef struct {
  sp_da(sp_dag_model_artifact_t) artifacts;
  sp_da(sp_dag_model_action_t) actions;
  sp_da(u64) order;
  u64 phantoms;
} sp_dag_model_graph_t;

typedef struct {
  bool present;
  sp_str_t bytes;
} sp_dag_model_file_t;

typedef struct {
  u64 action;
  sp_da(sp_str_t) consumed;
  sp_da(bool) file;
} sp_dag_model_pathset_t;

typedef struct {
  u64 action;
  sp_da(sp_str_t) consumed;
  sp_da(sp_dag_model_file_t) observed;
  sp_da(sp_str_t) outputs;
} sp_dag_model_entry_t;

typedef struct {
  u64 artifact;
  sp_str_t bytes;
} sp_dag_model_blob_t;

typedef struct {
  sp_mem_t mem;
  const sp_dag_model_graph_t* graph;
  sp_da(sp_dag_model_file_t) files;
  sp_da(sp_dag_model_file_t) phantoms;
  sp_da(sp_dag_model_pathset_t) pathsets;
  sp_da(sp_dag_model_entry_t) entries;
  sp_da(sp_dag_model_blob_t) blobs;
} sp_dag_model_t;

void     sp_dag_model_init(sp_dag_model_t* model, sp_mem_t mem, const sp_dag_model_graph_t* graph);
sp_str_t sp_dag_model_output(sp_mem_t mem, u64 identity, const sp_str_t* inputs, u64 count, u64 artifact);
void     sp_dag_model_run(sp_dag_model_t* model, bool* executed);

#endif
