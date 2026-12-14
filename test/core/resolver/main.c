#define SP_IMPLEMENTATION
#include "sp.h"

#include "sp/sp_test.h"
#include "fixture.h"

#include "ctx/types.h"
#include "codegen/lower.h"
#include "manifest.gen.h"
#include "enum/enum.h"
#include "external/tom.h"
#include "index/cache.h"
#include "index/index.h"
#include "index/types.h"
#include "intern/intern.h"
#include "dump.h"
#include "resolve/resolve.h"
#include "resolve/types.h"
#include "semver/parser.h"
#include "spn/core.h"
#include "toml/loader.h"

static sp_mem_arena_t* arena;

typedef struct {
  sp_str_t skip;
  spn_linkage_t linkage;
  u64 budget;
  sp_da(spn_pin_t) preferences;
} fx_config_t;

typedef struct {
  spn_resolve_query_t query;
  sp_intern_t* intern;
} resolve_result_t;

static resolve_result_t execute_fixture(const fx_config_t* config, const spn_project_t* project, sp_str_t dir, sp_intern_t* intern) {
  const si_pkg_info_t* root = &project->package;
  sp_mem_t mem = sp_mem_arena_as_allocator(arena);

  si_da(si_index_place_t) indexes = sp_zero;

  sp_str_t dir_index_location = sp_fs_join_path(mem, dir, sp_str_lit("index"));
  sp_sys_file_meta_t meta = sp_zero;
  if (!sp_fs_get_link_metadata(dir_index_location, &meta) && meta.kind == SP_FS_KIND_DIR) {
    si_da_push(mem, indexes, ((si_index_place_t) {
      .format = SPN_INDEX_FORMAT_MANIFESTS,
      .at = sp_path_from_str(dir_index_location),
      .dir = dir_index_location,
    }));
  }

  sp_str_t records = sp_fs_join_path(mem, dir, sp_str_lit(".spn/index"));
  si_da_push(mem, indexes, ((si_index_place_t) { .at = sp_path_from_str(records), .dir = records }));

  spn_path_roots_t roots = sp_zero;
  spn_index_cache_t cache = sp_zero;
  si_index_cache_init(&cache, mem, intern, &roots, indexes);

  spn_pkg_registry_t registry = sp_zero;
  sp_ht_init(mem, registry);

  sp_ht_insert(registry, ((spn_pkg_id_t) { .name = root->name.id }), ((spn_registry_pkg_t) {
    .source = SPN_PKG_SOURCE_ROOT,
    .manifest = root,
  }));

  spn_pkg_config_map_t configs = sp_zero;
  spn_profile_decl_t* base = si_om_get(project->profiles, sp_intern(intern, sp_str_lit("default")).id);
  if (base) {
    configs = base->config;
  }

  spn_resolver_t resolver = {
    .mem = mem,
    .intern = intern,
    .roots = &roots,
    .index = &cache,
    .registry = &registry,
    .profile = {
      .linking.linkage = config->linkage,
      .target = { SPN_ARCH_X64, SPN_OS_LINUX, SPN_ABI_GNU },
      .config = configs,
    },
    .preferences = config->preferences,
    .budget = config->budget,
  };

  resolve_result_t result = sp_zero_s(resolve_result_t);
  result.intern = intern;
  spn_resolve_query_init(mem, &result.query);
  spn_resolve_query_add(&result.query, (spn_requested_dep_t) {
    .name = root->name,
    .source = SPN_PKG_SOURCE_ROOT,
  });

  spn_resolve_from_solver(&resolver, &result.query);
  return result;
}


static sp_str_t get_fixture_dir(sp_test_t* t, sp_mem_t mem) {
  sp_str_t name = sp_str_strip_left(sp_test_get_name(t), sp_str_lit("resolver."));
  return test_repo_path(mem, sp_fs_join_path(mem, sp_str_lit("test/core/resolver/fixtures"), name));
}

static sp_err_t load_config(sp_test_t* t, sp_mem_t mem, sp_str_t dir, fx_config_t* config) {
  sp_str_t path = sp_fs_join_path(mem, dir, sp_str_lit("fixture.toml"));
  sp_sys_file_meta_t meta = sp_zero;
  if (sp_fs_get_path_metadata(path, &meta) || meta.kind != SP_FS_KIND_FILE) {
    return SP_OK;
  }

  toml_table_t* table = spn_toml_parse(sp_path_from_str(path));
  sp_must(t, table != SP_NULLPTR);

  toml_value_t skip = toml_table_string(table, "skip");
  if (skip.ok) {
    config->skip = sp_str_copy(mem, sp_str(skip.u.s, (u32)skip.u.sl));
  }
  toml_value_t linkage = toml_table_string(table, "linkage");
  if (linkage.ok) {
    config->linkage = spn_linkage_from_str(sp_str(linkage.u.s, (u32)linkage.u.sl));
  }

  toml_value_t budget = toml_table_int(table, "budget");
  if (budget.ok) {
    config->budget = (u64)budget.u.i;
  }

  toml_array_t* prefer = toml_table_array(table, "prefer");
  u32 num_preferred = prefer ? (u32)toml_array_len(prefer) : 0;
  sp_da_init(mem, config->preferences);
  sp_for(it, num_preferred) {
    toml_table_t* entry = toml_array_table(prefer, (s32)it);
    sp_must(t, entry != SP_NULLPTR);
    toml_value_t name = toml_table_string(entry, "name");
    toml_value_t version = toml_table_string(entry, "version");
    sp_must(t, name.ok && version.ok);

    spn_pin_t pin = { .name = sp_intern(spn.intern, sp_str(name.u.s, (u32)name.u.sl)).id };
    sp_must_eq(t, SPN_OK, spn_semver_parse(sp_str(version.u.s, (u32)version.u.sl), &pin.version));
    sp_da_push(config->preferences, pin);
  }

  toml_free(table);
  return SP_OK;
}

static sp_err_t load_manifest(sp_test_t* t, sp_mem_t mem, sp_str_t dir, spn_project_t* project) {
  sp_str_t manifest = sp_fs_join_path(mem, dir, sp_str_lit("spn.toml"));
  sp_sys_file_meta_t meta = sp_zero;
  sp_must_ok(t, sp_fs_get_path_metadata(manifest, &meta));
  sp_must_eq(t, meta.kind, SP_FS_KIND_FILE);

  spn_path_roots_t roots = sp_zero;
  spn_toml_loader_t loader = spn_toml_loader(mem, spn.intern, &roots);
  spn_cg_manifest_t cg = sp_zero;
  spn_toml_load_manifest(&loader, (spn_path_t) { .sub = manifest }, &cg);
  si_project_lower(&loader, &cg, project);
  sp_must_eq(t, 0, sp_da_size(loader.issues));
  return SP_OK;
}

static sp_str_t dump_query(sp_mem_t mem, resolve_result_t* result) {
  spn_cg_resolve_t dump = spn_resolve_dump(mem, result->intern, &result->query);
  return spn_resolve_write(mem, &dump);
}

static sp_err_t run_fixture(sp_test_t* t) {
  sp_mem_t mem = sp_mem_arena_as_allocator(arena);

  sp_str_t dir = get_fixture_dir(t, mem);

  fx_config_t config = sp_zero;
  sp_try(load_config(t, mem, dir, &config));
  if (!sp_str_empty(config.skip)) {
    return sp_test_skip(t, "{}", sp_fmt_str(config.skip));
  }

  spn_project_t project = sp_zero;
  sp_try(load_manifest(t, mem, dir, &project));

  resolve_result_t result = execute_fixture(&config, &project, dir, spn.intern);
  sp_str_t dump = dump_query(mem, &result);
  sp_str_t golden = test_repo_path(mem, sp_fmt(mem, "test/core/resolver/goldens/{}.json", sp_fmt_str(sp_test_get_name(t))).value);
  sp_expect_golden(t, golden, dump);

  return SP_OK;
}

s32 main(s32 argc, const c8** argv) {
  arena = sp_mem_arena_new(sp_mem_os_new());
  sp_mem_t mem = sp_mem_arena_as_allocator(arena);

  spn.intern = sp_intern_new(sp_mem_os_new());

  sp_da(sp_str_t) fixtures = sp_da_new(mem, sp_str_t);
  sp_sys_dir_t dir = sp_zero;
  if (!sp_fs_open_dir_at(sp_path_from_str(test_repo_path(mem, sp_str_lit("test/core/resolver/fixtures"))), &dir)) {
    SP_ALIGNED u8 buf [SP_SYS_DIR_MIN_BUF];
    sp_fs_dir_it_t listing = sp_fs_dir_it(dir);
    sp_fs_dir_entry_t entry = sp_zero;
    while (sp_fs_dir_it_next(&listing, sp_mem_slice(buf, sizeof(buf)), &entry)) {
      if (entry.kind != SP_FS_KIND_DIR) {
        continue;
      }
      if (sp_str_starts_with(entry.name, sp_str_lit("."))) {
        continue;
      }
      sp_da_push(fixtures, sp_str_copy(mem, entry.name));
    }
    sp_fs_dir_it_close(&listing);
    sp_fs_close_dir(dir);
  }
  sp_da_sort(fixtures, sp_str_sort_kernel_alphabetical);

  sp_da(sp_test_entry_t) tests = sp_da_new(mem, sp_test_entry_t);
  sp_da_push(tests, ((sp_test_entry_t) {
    .kind = SP_TEST_ENTRY_SUITE,
    .suite = { .name = "resolver", .serial = true },
  }));
  sp_da_for(fixtures, it) {
    sp_da_push(tests, ((sp_test_entry_t) {
      .kind = SP_TEST_ENTRY_TEST,
      .decl = {
        .suite = "resolver",
        .name = sp_str_to_cstr(mem, fixtures[it]),
        .kind = SP_TEST_DECL_FN,
        .fn = run_fixture,
      },
    }));
  }
  sp_da_push(tests, sp_zero_s(sp_test_entry_t));

  s32 result = sp_test_main(argc, argv, tests);

  sp_mem_arena_destroy(arena);
  return result;
}
