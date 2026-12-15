#include "dag/dag_test.h"

typedef struct {
  const c8* key;
  dag_test_obs_t obs [DAG_TEST_MAX_INPUTS];
} entry_t;

typedef struct {
  bool hit;
  dag_test_obs_t obs [DAG_TEST_MAX_INPUTS];
} expect_t;

typedef struct {
  const c8* key;
  const c8* content;
} plant_t;

typedef struct {
  const c8* name;
  dag_test_obs_t untracked;
  entry_t entries [DAG_TEST_MAX_OPS];
  plant_t plant;
  bool reload;
  const c8* key;
  expect_t expect;
} test_t;

static const test_t tests [] = {
  {
    .name = "missing_key_misses",
    .key = "K"
  },
  {
    .name = "stored_pathset_hits",
    .entries = {
      {
        .key = "K",
        .obs = {
          { .path = "/A" },
          { .kind = SPN_DAG_OBS_ABSENT, .path = "/B" }
        }
      }
    },
    .key = "K",
    .expect = {
      .hit = true,
      .obs = {
        { .path = "/A" },
        { .kind = SPN_DAG_OBS_ABSENT, .path = "/B" }
      }
    }
  },
  {
    .name = "empty_pathset_hits",
    .entries = {
      { .key = "K" }
    },
    .key = "K",
    .expect = { .hit = true }
  },
  {
    .name = "keys_are_independent",
    .entries = {
      { .key = "K", .obs = { { .path = "/A" } } },
      { .key = "K2", .obs = { { .path = "/B" } } }
    },
    .key = "K",
    .expect = {
      .hit = true,
      .obs = { { .path = "/A" } }
    }
  },
  {
    .name = "reload_roundtrips_manifest",
    .entries = {
      {
        .key = "K",
        .obs = {
          { .path = "/A" },
          { .kind = SPN_DAG_OBS_ABSENT, .path = "/B" }
        }
      }
    },
    .reload = true,
    .key = "K",
    .expect = {
      .hit = true,
      .obs = {
        { .path = "/A" },
        { .kind = SPN_DAG_OBS_ABSENT, .path = "/B" }
      }
    }
  },
  {
    .name = "corrupt_manifest_misses",
    .entries = {
      { .key = "K", .obs = { { .path = "/A" } } }
    },
    .plant = { .key = "K", .content = r("not json") },
    .reload = true,
    .key = "K"
  },
  {
    .name = "stale_version_misses",
    .entries = {
      { .key = "K", .obs = { { .path = "/A" } } }
    },
    .plant = { .key = "K", .content = r("5") r("file 0 /A") },
    .reload = true,
    .key = "K"
  },
  {
    .name = "new_pathset_replaces_existing",
    .entries = {
      { .key = "K", .obs = { { .path = "/A" } } },
      { .key = "K", .obs = { { .path = "/B" } } }
    },
    .key = "K",
    .expect = {
      .hit = true,
      .obs = { { .path = "/B" } }
    }
  },
  {
    .name = "untracked_dir_makes_no_row",
    .untracked = { .path = "/T" },
    .entries = {
      {
        .key = "K",
        .obs = {
          { .path = "/A" },
          { .path = "/T/H" },
          { .kind = SPN_DAG_OBS_ENUMERATION, .path = "/T" },
          { .path = "/TT" }
        }
      }
    },
    .key = "K",
    .expect = {
      .hit = true,
      .obs = { { .path = "/A" }, { .path = "/TT" } }
    }
  },
  {
    .name = "untracked_root_makes_no_row",
    .untracked = { .path = "", .root = SPN_PATH_ROOT_STORAGE },
    .entries = {
      {
        .key = "K",
        .obs = {
          { .path = "H", .root = SPN_PATH_ROOT_PROJECT },
          { .path = "P/H", .root = SPN_PATH_ROOT_STORAGE },
          { .path = "/X/H" }
        }
      }
    },
    .key = "K",
    .expect = {
      .hit = true,
      .obs = { { .path = "H", .root = SPN_PATH_ROOT_PROJECT }, { .path = "/X/H" } }
    }
  },
  {
    .name = "reload_roundtrips_roots",
    .entries = {
      {
        .key = "K",
        .obs = {
          { .path = "H", .root = SPN_PATH_ROOT_PROJECT },
          { .path = "P/H", .root = SPN_PATH_ROOT_STORAGE },
          { .path = "/X/H" }
        }
      }
    },
    .reload = true,
    .key = "K",
    .expect = {
      .hit = true,
      .obs = {
        { .path = "H", .root = SPN_PATH_ROOT_PROJECT },
        { .path = "P/H", .root = SPN_PATH_ROOT_STORAGE },
        { .path = "/X/H" }
      }
    }
  },
};

static void put_entry(spn_dag_obs_table_t* discovery, const entry_t* entry) {
  spn_dag_obs_t obs [DAG_TEST_MAX_INPUTS] = sp_zero;
  u32 count = dag_test_obs_build(entry->obs, DAG_TEST_MAX_INPUTS, obs, SP_NULLPTR);
  spn_dag_obs_set_t set = { .table = discovery };
  sp_for(it, count) {
    spn_dag_observe(&set, obs[it]);
  }
  spn_dag_obs_set_put(&set, dag_test_digest(entry->key));
}

static sp_err_t expect_obs(sp_test_t* t, const spn_dag_pathset_t* set, const dag_test_obs_t* expect) {
  spn_dag_obs_t obs [DAG_TEST_MAX_INPUTS] = sp_zero;
  u32 count = dag_test_obs_build(expect, DAG_TEST_MAX_INPUTS, obs, SP_NULLPTR);
  sp_must_eq(t, count, (u32)si_da_size(set->obs));
  sp_for(it, count) {
    sp_expect_eq(t, obs[it].kind, set->obs[it].kind);
    sp_expect_eq(t, obs[it].path.root, set->obs[it].path.root);
    sp_expect_str_eq(t, set->obs[it].path.sub, obs[it].path.sub);
  }
  return SP_OK;
}

static sp_err_t check_expectations(sp_test_t* t, spn_dag_obs_table_t* discovery, const test_t* test) {
  spn_dag_pathset_t set = sp_zero;
  bool present = spn_dag_obs_table_get(discovery, dag_test_digest(test->key), &set);
  sp_must_eq(t, test->expect.hit, present);
  if (!test->expect.hit) {
    return SP_OK;
  }

  return expect_obs(t, &set, test->expect.obs);
}

sp_test_each(dag_discovery, table, test_t, tests) {
  sp_mem_t mem = sp_test_arena(t);
  sp_path_t sandbox = sp_test_dir(t);
  spn_path_roots_t roots = sp_zero;
  spn_path_roots_set(&roots, mem, SPN_PATH_ROOT_PROJECT, sandbox);
  spn_path_t dir = { .root = SPN_PATH_ROOT_PROJECT, .sub = sp_str_lit("manifests") };

  spn_dag_obs_table_t discovery = sp_zero;
  spn_dag_obs_table_init(&discovery, mem, &roots, dir);
  if (it->untracked.path) {
    si_dag_obs_table_untrack(&discovery, (spn_path_t) { .root = it->untracked.root, .sub = sp_cstr_as_str(it->untracked.path) });
  }

  sp_carr_for(it->entries, et) {
    if (!it->entries[et].key) {
      break;
    }
    put_entry(&discovery, &it->entries[et]);
  }

  if (it->plant.key) {
    sp_str_t hex = spn_dag_digest_hex(mem, dag_test_digest(it->plant.key));
    sp_path_t path = sp_path_join(mem, sandbox, sp_fmt(mem, "manifests/{}.txt", sp_fmt_str(hex)).value);
    sp_must_eq(t, SP_OK, sp_fs_write_cstr_at(path, it->plant.content, SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms));
  }

  if (it->reload) {
    spn_dag_obs_table_init(&discovery, mem, &roots, dir);
  }

  sp_err_t err = check_expectations(t, &discovery, it);
  spn_path_roots_close(&roots);
  return err;
}
