#ifndef SPN_GRAPH_DAG_H
#define SPN_GRAPH_DAG_H

#include "dag/dag.h"
#include "core/types.h"
#include "graph/nodes/nodes.h"
#include "hash_table/hash_table.h"
#include "unit/types.h"

typedef struct {
  spn_dag_artifact_id_t archive;
  spn_dag_artifact_id_t link;
  spn_dag_artifact_id_t implib;
  spn_dag_artifact_id_t pdb;
} spn_dag_target_ids_t;

typedef struct {
  spn_dag_action_id_t action;
  spn_dag_artifact_id_t object;
  spn_dag_artifact_id_t header;
} spn_dag_embed_ids_t;

typedef struct {
  spn_dag_artifact_id_t include;
  si_da(spn_dag_artifact_id_t) nodes;
} si_dag_pkg_ids_t;

typedef struct {
  spn_dag_artifact_id_t libc;
  spn_dag_artifact_id_t stdinc [SPN_LANG_COUNT];
} si_dag_build_ids_t;

typedef enum {
  SPN_DAG_LOG_COMPILE,
  SPN_DAG_LOG_LINK,
} spn_dag_log_kind_t;

typedef struct {
  spn_dag_log_kind_t kind;
  spn_event_subject_t subject;
  union {
    spn_path_t source;
    sp_str_t file_name;
  };
  spn_dag_artifact_id_t artifact;
} spn_dag_log_t;

typedef struct {
  sp_str_t key;
  spn_path_t to;
  spn_dag_artifact_id_t artifact;
} spn_dag_stage_t;

typedef struct {
  spn_dag_artifact_id_t tree;
  sp_str_t sub;
  spn_path_t to;
} si_dag_stage_copy_t;

typedef struct {
  spn_dag_build_t* build;
  const spn_build_plan_t* plan;
} spn_dag_lowered_t;

struct spn_dag_build_t {
  spn_session_t* session;
  sp_mem_t mem;
  spn_dag_t* graph;

  struct {
    sp_ht(spn_target_unit_t*, spn_dag_target_ids_t) targets;
    sp_ht(spn_target_unit_t*, spn_dag_embed_ids_t) embeds;
    si_om(spn_pkg_unit_t*, si_dag_pkg_ids_t) packages;
    si_ht(spn_build_unit_t*, si_dag_build_ids_t) builds;
    sp_ht(spn_dag_digest_t, spn_dag_artifact_id_t) warm;
    si_ht(spn_dag_digest_t, spn_dag_artifact_id_t) stdinc;
  } ids;
  struct {
    si_da(spn_dag_stage_t) profile;
    si_da(si_dag_stage_copy_t) checkout;
  } stages;
  si_da(spn_dag_log_t) logs;
  si_om(spn_dag_action_id_t, si_expansion_t*) expansions;
  spn_dag_run_t run;
};

spn_dag_build_t* si_dag_build_new(spn_op_t* op);
spn_err_t        si_dag_build_lower(spn_dag_build_t* b, const spn_build_plan_t* plan);
spn_err_t        si_dag_build_add_compile(spn_dag_build_t* b, const si_compile_edges_t* edges, const spn_compile_unit_t* object, spn_dag_artifact_id_t* id);
spn_err_t        si_dag_build_run(spn_dag_build_t* b, u32 workers);
spn_err_t        spn_dag_build_write_compile_commands(spn_session_t* session, const spn_dag_lowered_t* lowered, u32 count);

#endif
