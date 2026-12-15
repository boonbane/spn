#include "dag/dag_test.h"
#include "thread_pool/thread_pool.h"

typedef struct {
  const c8* path;
  const c8* content;
} source_t;

typedef struct {
  const c8* identity;
  const c8* inputs [DAG_TEST_MAX_INPUTS];
  const c8* output;
  bool fails;
} action_t;

typedef struct {
  source_t sources [DAG_TEST_MAX_INPUTS];
  spn_err_t expect_err;
  u32 expect_runs;
} build_t;

typedef struct {
  const c8* name;
  action_t actions [DAG_TEST_MAX_OPS];
  build_t builds [DAG_TEST_MAX_OPS];
} test_t;

typedef struct {
  dag_test_env_t dag;
  sp_atomic_s32_t runs;
} env_t;

typedef struct {
  env_t* env;
  const action_t* spec;
  spn_dag_artifact_id_t inputs [DAG_TEST_MAX_INPUTS];
  spn_dag_artifact_id_t output;
} ctx_t;

sp_test_suite(dag_parallel, .serial = true);

static const test_t tests [] = {
  {
    .name = "independent_actions_all_run",
    .actions = {
      { .identity = "A", .inputs = { "S" }, .output = "OA" },
      { .identity = "B", .inputs = { "S" }, .output = "OB" },
      { .identity = "C", .inputs = { "S" }, .output = "OC" },
      { .identity = "D", .inputs = { "S" }, .output = "OD" },
      { .identity = "E", .inputs = { "S" }, .output = "OE" },
      { .identity = "F", .inputs = { "S" }, .output = "OF" },
      { .identity = "G", .inputs = { "S" }, .output = "OG" },
    },
    .builds = {
      { .sources = { { "S", "1" } }, .expect_runs = 7 },
      { .sources = { { "S", "1" } }, .expect_runs = 7 },
    }
  },
  {
    .name = "diamond_selective_rebuild",
    .actions = {
      { .identity = "A", .inputs = { "S" }, .output = "X" },
      { .identity = "B", .inputs = { "T" }, .output = "Y" },
      { .identity = "C", .inputs = { "X", "Y" }, .output = "Z" },
    },
    .builds = {
      { .sources = { { "S", "1" }, { "T", "1" } }, .expect_runs = 3 },
      { .sources = { { "S", "2" }, { "T", "1" } }, .expect_runs = 4 },
    }
  },
  {
    .name = "failing_action_stops_build",
    .actions = {
      { .identity = "A", .inputs = { "S" }, .output = "X", .fails = true },
      { .identity = "B", .inputs = { "X" }, .output = "Y" },
    },
    .builds = {
      { .sources = { { "S", "1" } }, .expect_err = SPN_ERR_DAG_ACTION },
    }
  },
};

static spn_err_t execute_graph(const si_dag_ctx_t* c, void* user_data) {
  ctx_t* ctx = (ctx_t*)user_data;
  if (ctx->spec->fails) {
    return SPN_ERR_DAG_ACTION;
  }

  sp_carr_for(ctx->spec->inputs, it) {
    if (!ctx->spec->inputs[it]) {
      break;
    }
    sp_sys_file_meta_t meta = sp_zero;
    if (sp_fs_get_path_metadata_at(si_dag_input_at(c, ctx->inputs[it]), &meta)) {
      return SPN_ERR_DAG_ACTION;
    }
  }

  sp_atomic_s32_add(&ctx->env->runs, 1, SP_ATOMIC_SEQ_CST);
  sp_str_t content = sp_cstr_as_str(ctx->spec->identity);
  return sp_fs_write_at(si_dag_output_at(c, ctx->output), content, SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms) ? SPN_ERR_DAG_ACTION : SPN_OK;
}

static sp_err_t build_graph(sp_test_t* t, env_t* env, spn_dag_t* g, const test_t* test) {
  sp_carr_for(test->actions, ai) {
    const action_t* spec = &test->actions[ai];
    if (!spec->identity) {
      break;
    }

    ctx_t* ctx = sp_alloc_type(env->dag.mem, ctx_t);
    ctx->env = env;
    ctx->spec = spec;

    spn_dag_action_id_t action = spn_dag_add_action(g, (spn_dag_action_config_t) {
      .identity = dag_test_digest(spec->identity),
      .execute = execute_graph,
      .user_data = ctx
    });
    sp_carr_for(spec->inputs, ii) {
      if (!spec->inputs[ii]) {
        break;
      }
      ctx->inputs[ii] = spn_dag_add_file(g, dag_test_env_rooted(&env->dag, sp_cstr_as_str(spec->inputs[ii])));
      spn_dag_action_add_input(g, action, ctx->inputs[ii]);
    }
    ctx->output = spn_dag_add_file(g, dag_test_env_rooted(&env->dag, sp_cstr_as_str(spec->output)));
    sp_must_eq(t, SPN_OK, spn_dag_action_add_output(g, action, ctx->output));
  }

  return SP_OK;
}

static sp_err_t check_expectations(sp_test_t* t, env_t* env, const test_t* test) {
  sp_carr_for(test->actions, ai) {
    const action_t* spec = &test->actions[ai];
    if (!spec->identity) {
      break;
    }
    sp_path_t path = dag_test_env_path(&env->dag, sp_cstr_as_str(spec->output));
    sp_err_t err = dag_test_expect_file(t, env->dag.mem, path, spec->identity);
    if (err) {
      return err;
    }
  }
  return SP_OK;
}

static sp_err_t build_all(sp_test_t* t, spn_dag_store_kind_t kind, const test_t* test) {
  sp_test_kv_c(t, "store", dag_test_store_name(kind));

  env_t env = sp_zero;
  dag_test_env_init(&env.dag, t, (dag_test_env_config_t) {
    .sub = dag_test_store_name(kind),
    .store = kind
  });

  spn_thread_pool_t pool = sp_zero;
  spn_thread_pool_init(&pool, env.dag.mem, (spn_thread_pool_config_t) {
    .workers = 4,
  });

  sp_err_t result = SP_OK;
  sp_carr_for(test->builds, b) {
    const build_t* build = &test->builds[b];
    if (!build->expect_runs && !build->expect_err) {
      break;
    }

    spn_dag_file_cache_invalidate_all(&env.dag.files);
    sp_carr_for(build->sources, si) {
      if (!build->sources[si].path) {
        break;
      }
      dag_test_env_create(&env.dag, sp_cstr_as_str(build->sources[si].path), sp_cstr_as_str(build->sources[si].content));
    }

    spn_dag_t* g = dag_test_env_graph(&env.dag);
    result = build_graph(t, &env, g, test);
    if (result) {
      break;
    }

    spn_err_t err = spn_dag_run(&env.dag.run, &pool);
    sp_expect_eq(t, build->expect_err, err);
    sp_expect_eq(t, build->expect_runs, (u32)sp_atomic_s32_load(&env.runs, SP_ATOMIC_SEQ_CST));

    if (!err && !build->expect_err) {
      result = check_expectations(t, &env, test);
      if (result) {
        break;
      }
    }
  }

  spn_thread_pool_deinit(&pool);
  return result;
}

sp_test_each(dag_parallel, builds, test_t, tests) {
  sp_carr_for(dag_test_store_kinds, kind) {
    sp_err_t err = build_all(t, dag_test_store_kinds[kind], it);
    if (err) {
      return err;
    }
  }
  return SP_OK;
}
