#include "dag/dag_test.h"

#define HINTS_TEST_MAX_FILES 4

typedef struct {
  const c8* path;
  const c8* content;
  spn_path_root_t root;
} file_t;

typedef struct {
  const c8* name;
  file_t files [HINTS_TEST_MAX_FILES];
} test_t;

static const test_t tests [] = {
  {
    .name = "rooted_file",
    .files = { { .path = "A", .content = "a", .root = SPN_PATH_ROOT_PROJECT } }
  },
  {
    .name = "nested_sub",
    .files = { { .path = "D/E/A", .content = "a", .root = SPN_PATH_ROOT_PROJECT } }
  },
  {
    .name = "outside_roots_absolute",
    .files = { { .path = "A", .content = "a" } }
  },
  {
    .name = "mixed_roots",
    .files = {
      { .path = "A", .content = "a", .root = SPN_PATH_ROOT_PROJECT },
      { .path = "D/B", .content = "bb", .root = SPN_PATH_ROOT_PROJECT },
      { .path = "C", .content = "ccc" },
    }
  },
};

static spn_path_t make_key(dag_test_env_t* env, const file_t* file) {
  spn_path_t rooted = dag_test_env_rooted(env, sp_cstr_as_str(file->path));
  if (file->root == SPN_PATH_ROOT_NONE) {
    return (spn_path_t) { .sub = spn_path_str(&env->roots, env->mem, rooted) };
  }
  return rooted;
}

sp_test_each(dag_hints, roundtrip, test_t, tests) {
  dag_test_env_t env;
  dag_test_env_init(&env, t, (dag_test_env_config_t) sp_zero);
  spn_path_t path = dag_test_env_rooted(&env, sp_str_lit("files"));

  u32 count = 0;
  sp_carr_detect_len(it->files, count, it->files[count].path);
  sp_for(f, count) {
    dag_test_env_create(&env, sp_cstr_as_str(it->files[f].path), sp_cstr_as_str(it->files[f].content));
  }

  spn_dag_digest_t hashed [HINTS_TEST_MAX_FILES] = sp_zero;
  sp_for(f, count) {
    sp_must_eq(t, SPN_OK, spn_dag_file_cache_digest(&env.files, make_key(&env, &it->files[f]), &hashed[f]));
  }
  spn_dag_file_cache_flush(&env.files, path);

  spn_dag_stats_t stats = sp_zero;
  spn_dag_file_cache_t reloaded = sp_zero;
  spn_dag_file_cache_init(&reloaded, env.mem, &env.roots);
  reloaded.stats = &stats;
  spn_dag_file_cache_load(&reloaded, path);
  sp_for(f, count) {
    spn_dag_digest_t digest = sp_zero;
    sp_must_eq(t, SPN_OK, spn_dag_file_cache_digest(&reloaded, make_key(&env, &it->files[f]), &digest));
    sp_expect(t, spn_dag_digest_equal(digest, hashed[f]));
  }
  sp_expect_eq(t, 0u, sp_atomic_u32_load(&stats.hashed_files, SP_ATOMIC_SEQ_CST));

  return SP_OK;
}
