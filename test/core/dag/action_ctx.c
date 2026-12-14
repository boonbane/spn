#include "dag/dag_test.h"

typedef struct {
  const c8* name;
  bool declared;
  spn_dag_store_kind_t store;
} resolve_test_t;

typedef struct {
  dag_test_env_t dag;
  spn_dag_artifact_id_t middle;
  spn_dag_artifact_id_t output;
  struct {
    bool output_under_scratch;
    sp_str_t output_name;
    sp_str_t input_content;
  } seen;
} resolve_env_t;

static const resolve_test_t resolve_tests [] = {
  { .name = "store_blob_input", .store = SPN_DAG_STORE_FILESYSTEM },
  { .name = "declared_input_memory", .declared = true, .store = SPN_DAG_STORE_MEM },
  { .name = "declared_input_filesystem", .declared = true, .store = SPN_DAG_STORE_FILESYSTEM },
};

static spn_err_t produce(const si_dag_ctx_t* c, void* user_data) {
  resolve_env_t* env = (resolve_env_t*)user_data;
  return sp_fs_write_at(dag_test_at(&env->dag, si_dag_resolve_output(c, env->middle)), sp_str_lit("A"), SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms) ? SPN_ERR_DAG_ACTION : SPN_OK;
}

static spn_err_t consume(const si_dag_ctx_t* c, void* user_data) {
  resolve_env_t* env = (resolve_env_t*)user_data;
  spn_path_t input = si_dag_resolve_input(c, env->middle);
  spn_path_t output = si_dag_resolve_output(c, env->output);
  env->seen.output_under_scratch = spn_path_equal(spn_path_parent(output), c->scratch);
  env->seen.output_name = sp_str_copy(env->dag.mem, sp_fs_get_name(output.sub));
  sp_str_t content = sp_zero;
  if (sp_fs_read_at(env->dag.mem, dag_test_at(&env->dag, input), &content)) {
    return SPN_ERR_DAG_ACTION;
  }
  env->seen.input_content = sp_str_copy(env->dag.mem, content);
  return sp_fs_write_at(dag_test_at(&env->dag, output), content, SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms) ? SPN_ERR_DAG_ACTION : SPN_OK;
}

sp_test_each(dag_action_ctx, resolve, resolve_test_t, resolve_tests) {
  resolve_env_t env = sp_zero;
  dag_test_env_init(&env.dag, t, (dag_test_env_config_t) { .store = it->store });

  spn_dag_t* g = dag_test_env_graph(&env.dag);
  spn_dag_action_id_t producer = spn_dag_add_action(g, (spn_dag_action_config_t) {
    .identity = dag_test_digest("P"),
    .execute = produce,
    .user_data = &env
  });
  env.middle = it->declared
    ? spn_dag_add_file(g, dag_test_env_rooted(&env.dag, sp_str_lit("X")))
    : spn_dag_add_output(g, sp_str_lit("X"));
  sp_must_eq(t, SPN_OK, spn_dag_action_add_output(g, producer, env.middle));

  spn_dag_action_id_t consumer = spn_dag_add_action(g, (spn_dag_action_config_t) {
    .identity = dag_test_digest("C"),
    .execute = consume,
    .user_data = &env
  });
  spn_dag_action_add_input(g, consumer, env.middle);
  env.output = spn_dag_add_file(g, dag_test_env_rooted(&env.dag, sp_str_lit("Y")));
  sp_must_eq(t, SPN_OK, spn_dag_action_add_output(g, consumer, env.output));

  sp_expect_eq(t, SPN_OK, dag_test_run(&env.dag));
  sp_expect(t, env.seen.output_under_scratch);
  sp_expect_str_eq_c(t, env.seen.output_name, "Y");
  sp_expect_str_eq_c(t, env.seen.input_content, "A");
  return dag_test_expect_file(t, env.dag.mem, dag_test_env_path(&env.dag, sp_str_lit("Y")), "A");
}
