#include "dag/dag_test.h"

typedef struct {
  const c8* path;
  const c8* content;
} header_t;

typedef struct {
  header_t headers [DAG_TEST_MAX_INPUTS];
  const c8* probes [DAG_TEST_MAX_INPUTS];
  const c8* missing [DAG_TEST_MAX_INPUTS];
  const c8* removed [DAG_TEST_MAX_INPUTS];
  const c8* created [DAG_TEST_MAX_INPUTS];
  bool discover_fails;
  bool cold;
  bool manifest_stable;
  const c8* output;
  spn_err_t expect_err;
  u32 expect_runs;
} run_t;

typedef struct {
  const c8* name;
  const c8* input;
  run_t runs [DAG_TEST_MAX_OPS];
} test_t;

typedef struct {
  dag_test_env_t dag;
  const run_t* run;
  spn_dag_artifact_id_t output;
} env_t;

static const test_t tests [] = {
  {
    .name = "unchanged_header_hits",
    .input = "A",
    .runs = {
      { .headers = { { "H", "A" } }, .expect_runs = 1 },
      { .headers = { { "H", "A" } }, .expect_runs = 1 },
    }
  },
  {
    .name = "changed_header_reruns",
    .input = "A",
    .runs = {
      { .headers = { { "H", "A" } }, .expect_runs = 1 },
      { .headers = { { "H", "B" } }, .expect_runs = 2 },
    }
  },
  {
    .name = "removed_header_reruns",
    .input = "A",
    .runs = {
      { .headers = { { "H", "A" } }, .expect_runs = 1 },
      { .removed = { "H" }, .expect_runs = 2 },
    }
  },
  {
    .name = "changed_set_refreshes_pathset",
    .input = "A",
    .runs = {
      { .headers = { { "H", "A" } }, .expect_runs = 1 },
      { .headers = { { "H", "B" }, { "I", "B" } }, .expect_runs = 2 },
      { .headers = { { "H", "B" }, { "I", "B" } }, .expect_runs = 2 },
    }
  },
  {
    .name = "no_discovered_inputs_hits",
    .input = "A",
    .runs = {
      { .expect_runs = 1 },
      { .expect_runs = 1 },
    }
  },
  {
    .name = "discover_failure_not_cached",
    .input = "A",
    .runs = {
      { .discover_fails = true, .expect_err = SPN_ERROR, .expect_runs = 1 },
      { .headers = { { "H", "A" } }, .expect_runs = 2 },
    }
  },
  {
    .name = "shadowing_header_reruns",
    .input = "A",
    .runs = {
      { .headers = { { "X/H", "A" } }, .probes = { "Y/H" }, .expect_runs = 1 },
      { .headers = { { "X/H", "A" } }, .probes = { "Y/H" }, .expect_runs = 1 },
      { .headers = { { "X/H", "A" } }, .probes = { "Y/H" }, .created = { "Y/H" }, .expect_runs = 2 },
    }
  },
  {
    .name = "probe_still_absent_hits",
    .input = "A",
    .runs = {
      { .headers = { { "X/H", "A" } }, .probes = { "Y/H" }, .expect_runs = 1 },
      { .headers = { { "X/H", "A" } }, .probes = { "Y/H" }, .expect_runs = 1 },
    }
  },
  {
    .name = "reverted_header_hits_prior_entry",
    .input = "A",
    .runs = {
      { .headers = { { "H", "A" } }, .expect_runs = 1 },
      { .headers = { { "H", "B" } }, .expect_runs = 2 },
      { .headers = { { "H", "A" } }, .expect_runs = 2 },
    }
  },
  {
    .name = "discover_order_canonicalized",
    .input = "A",
    .runs = {
      { .headers = { { "I", "B" }, { "H", "A" } }, .expect_runs = 1 },
      { .headers = { { "H", "C" }, { "I", "B" } }, .expect_runs = 2 },
      { .headers = { { "H", "A" }, { "I", "B" } }, .expect_runs = 2 },
    }
  },
  {
    .name = "missing_discovered_input_reruns_until_present",
    .input = "A",
    .runs = {
      { .missing = { "H" }, .expect_runs = 1, .output = "1" },
      { .missing = { "H" }, .expect_runs = 2, .output = "2" },
      { .headers = { { "H", "A" } }, .expect_runs = 3, .output = "3" },
      { .headers = { { "H", "A" } }, .expect_runs = 3, .output = "3" },
    }
  },
  {
    .name = "hit_restores_deleted_output",
    .input = "A",
    .runs = {
      { .headers = { { "H", "A" } }, .expect_runs = 1 },
      { .removed = { "O" }, .expect_runs = 1, .output = "1" },
    }
  },
  {
    .name = "manifest_reloaded_across_cold_start",
    .input = "A",
    .runs = {
      { .headers = { { "H", "A" } }, .expect_runs = 1 },
      { .headers = { { "H", "A" } }, .cold = true, .expect_runs = 1 },
    }
  },
  {
    .name = "manifest_flush_skipped_when_unchanged",
    .input = "A",
    .runs = {
      { .headers = { { "H", "A" } }, .expect_runs = 1 },
      { .expect_runs = 1, .manifest_stable = true },
      { .cold = true, .expect_runs = 1, .manifest_stable = true },
    }
  },
};

static spn_err_t execute_action(const si_dag_ctx_t* c, void* user_data) {
  env_t* env = (env_t*)user_data;
  spn_try(dag_test_exec_stamp(c, &env->dag, env->output));
  if (env->run->discover_fails) {
    return SPN_ERROR;
  }
  sp_carr_for(env->run->headers, it) {
    if (!env->run->headers[it].path) {
      break;
    }
    si_dag_observe(c, (spn_dag_obs_t) {
      .kind = SPN_DAG_OBS_FILE,
      .path = dag_test_env_rooted(&env->dag, sp_cstr_as_str(env->run->headers[it].path))
    });
  }
  sp_carr_for(env->run->missing, it) {
    if (!env->run->missing[it]) {
      break;
    }
    si_dag_observe(c, (spn_dag_obs_t) {
      .kind = SPN_DAG_OBS_FILE,
      .path = dag_test_env_rooted(&env->dag, sp_cstr_as_str(env->run->missing[it]))
    });
  }
  sp_carr_for(env->run->probes, it) {
    if (!env->run->probes[it]) {
      break;
    }
    si_dag_observe(c, (spn_dag_obs_t) {
      .kind = SPN_DAG_OBS_ABSENT,
      .path = dag_test_env_rooted(&env->dag, sp_cstr_as_str(env->run->probes[it]))
    });
  }
  return SPN_OK;
}

static void prepare_run(env_t* env, const run_t* run) {
  sp_carr_for(run->headers, it) {
    if (!run->headers[it].path) {
      break;
    }
    dag_test_env_create(&env->dag, sp_cstr_as_str(run->headers[it].path), sp_cstr_as_str(run->headers[it].content));
  }
  sp_carr_for(run->removed, it) {
    if (!run->removed[it]) {
      break;
    }
    sp_fs_remove_file_at(dag_test_env_path(&env->dag, sp_cstr_as_str(run->removed[it])));
  }
  sp_carr_for(run->created, it) {
    if (!run->created[it]) {
      break;
    }
    dag_test_env_create(&env->dag, sp_cstr_as_str(run->created[it]), sp_str_lit("S"));
  }
}

static sp_sys_file_meta_t manifest_meta(env_t* env) {
  sp_sys_file_meta_t meta = sp_zero;
  u32 count = 0;
  sp_sys_dir_t dir = sp_zero;
  if (sp_fs_open_dir_at(dag_test_env_path(&env->dag, sp_str_lit("manifests")), &dir)) {
    return meta;
  }
  SP_ALIGNED u8 buf [SP_SYS_DIR_MIN_BUF];
  sp_fs_dir_it_t it = sp_fs_dir_it(dir);
  sp_fs_dir_entry_t entry = sp_zero;
  while (sp_fs_dir_it_next(&it, sp_mem_slice(buf, sizeof(buf)), &entry)) {
    count++;
    sp_sys_get_path_metadata_s(dir, entry.name, &meta);
  }
  sp_fs_dir_it_close(&it);
  sp_fs_close_dir(dir);
  return count == 1 ? meta : (sp_sys_file_meta_t) sp_zero;
}

sp_test_each(dag_discover_exec, runs, test_t, tests) {
  env_t env = sp_zero;
  dag_test_env_init(&env.dag, t, (dag_test_env_config_t) { .store = SPN_DAG_STORE_MEM });

  sp_carr_for(it->runs, r) {
    const run_t* run = &it->runs[r];
    if (!run->expect_runs) {
      break;
    }

    env.run = run;
    if (run->cold) {
      dag_test_env_cold(&env.dag);
    }
    spn_dag_file_cache_invalidate_all(&env.dag.files);
    prepare_run(&env, run);

    spn_dag_t* g = dag_test_env_graph(&env.dag);
    spn_dag_action_id_t action = spn_dag_add_action(g, (spn_dag_action_config_t) {
      .kind = SPN_DAG_ACTION_DISCOVERED,
      .identity = dag_test_digest(it->input),
      .execute = execute_action,
      .user_data = &env
    });
    spn_dag_action_add_input(g, action, spn_dag_add_value(g, it->input, sp_cstr_len(it->input)));
    env.output = spn_dag_add_file(g, dag_test_env_rooted(&env.dag, sp_str_lit("O")));
    sp_must_eq(t, SPN_OK, spn_dag_action_add_output(g, action, env.output));

    sp_sys_file_meta_t before = sp_zero;
    if (run->manifest_stable) {
      before = manifest_meta(&env);
    }

    spn_err_t err = dag_test_run(&env.dag);

    if (run->manifest_stable) {
      sp_sys_file_meta_t after = manifest_meta(&env);
      sp_expect_eq(t, before.device, after.device);
      sp_expect_eq(t, before.id, after.id);
      sp_expect_eq(t, before.mtime.tv_sec, after.mtime.tv_sec);
      sp_expect_eq(t, before.mtime.tv_nsec, after.mtime.tv_nsec);
    }

    sp_expect_eq(t, run->expect_err, err);
    sp_expect_eq(t, run->expect_runs, env.dag.runs);

    if (run->output) {
      sp_err_t file_err = dag_test_expect_file(t, env.dag.mem, dag_test_env_path(&env.dag, sp_str_lit("O")), run->output);
      if (file_err) {
        return file_err;
      }
    }
  }

  return SP_OK;
}
