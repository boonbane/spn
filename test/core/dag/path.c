#include "dag/dag_test.h"

typedef struct {
  paths_test_roots_t roots;
  spn_path_root_t root;
  const c8* sub;
} location_t;

typedef struct {
  bool equal;
} expect_t;

typedef struct {
  const c8* name;
  location_t a;
  location_t b;
  expect_t expect;
} test_t;

static const test_t tests [] = {
  {
    .name = "root_dir_changes_digest",
    .a = { .roots = { .storage = "/C" }, .root = SPN_PATH_ROOT_STORAGE, .sub = "S" },
    .b = { .roots = { .storage = "/D" }, .root = SPN_PATH_ROOT_STORAGE, .sub = "S" },
  },
  {
    .name = "sub_changes_digest",
    .a = { .roots = { .storage = "/C" }, .root = SPN_PATH_ROOT_STORAGE, .sub = "S" },
    .b = { .roots = { .storage = "/C" }, .root = SPN_PATH_ROOT_STORAGE, .sub = "T" },
  },
  {
    .name = "other_root_dir_keeps_digest",
    .a = { .roots = { .project = "/A", .storage = "/C" }, .root = SPN_PATH_ROOT_STORAGE, .sub = "S" },
    .b = { .roots = { .project = "/B", .storage = "/C" }, .root = SPN_PATH_ROOT_STORAGE, .sub = "S" },
    .expect = { .equal = true }
  },
};

static spn_dag_digest_t build_digest(const location_t* location) {
  spn_path_roots_t storage = sp_zero;
  const spn_path_roots_t* roots = paths_test_roots_build(location->roots, &storage);
  spn_digest_ctx_t ctx = sp_zero;
  spn_digest_init(&ctx);
  spn_dag_hash_path(&ctx, roots, (spn_path_t) { .root = location->root, .sub = sp_cstr_as_str(location->sub) });
  return spn_dag_hash_final(&ctx);
}

sp_test_each(dag_path, digest, test_t, tests) {
  sp_expect_eq(t, it->expect.equal, spn_dag_digest_equal(build_digest(&it->a), build_digest(&it->b)));
  return SP_OK;
}
