#include "unit.h"

#include "paths/paths.h"

#define OBJECTS_TEST_MAX_SOURCE 4

typedef struct {
  const c8* path;
  spn_tree_t tree;
  spn_source_kind_t kind;
  const c8* node;
  const c8* exclude;
} source_t;

typedef struct {
  const c8* name;
  const c8* node;
} object_t;

typedef struct {
  const c8* name;
  const c8* files [OBJECTS_TEST_MAX_SOURCE];
  source_t source [OBJECTS_TEST_MAX_SOURCE];
  object_t expect [OBJECTS_TEST_MAX_SOURCE];
} test_t;

static const test_t tests [] = {
  {
    .name = "one_object_per_file",
    .source = { { "a.c", SPN_TREE_SOURCE }, { "b.c", SPN_TREE_SOURCE } },
    .expect = { { "a.c.o" }, { "b.c.o" } },
  },
  {
    .name = "shared_tree_dedups_both_declarations",
    .source = { { "a.c", SPN_TREE_SOURCE }, { "a.c", SPN_TREE_MANIFEST } },
    .expect = { { "a.c.o" } },
  },
  {
    .name = "same_path_under_another_root_is_another_object",
    .source = { { "manifest/x.c", SPN_TREE_SOURCE }, { "/manifest/x.c" } },
    .expect = { { "x.c.o" }, { "x.c.o" } },
  },
  {
    .name = "glob_expands_in_sorted_order",
    .files = { "b.c", "a.c", "c.h" },
    .source = { { "*.c", SPN_TREE_SOURCE, SPN_SOURCE_GLOB } },
    .expect = { { "a.c.o" }, { "b.c.o" } },
  },
  {
    .name = "glob_dedups_against_declared_files",
    .files = { "a.c", "b.c" },
    .source = { { "b.c", SPN_TREE_SOURCE }, { "*.c", SPN_TREE_SOURCE, SPN_SOURCE_GLOB } },
    .expect = { { "b.c.o" }, { "a.c.o" } },
  },
  {
    .name = "glob_exclude_makes_no_object",
    .files = { "a.c", "b.c" },
    .source = { { "*.c", SPN_TREE_SOURCE, SPN_SOURCE_GLOB, .exclude = "b.c" } },
    .expect = { { "a.c.o" } },
  },
  {
    .name = "object_keeps_the_node_its_source_names",
    .source = { { "a.c", SPN_TREE_SOURCE }, { "G.c", .node = "N" } },
    .expect = { { "a.c.o" }, { "G.c.o", .node = "N" } },
  },
  {
    .name = "node_glob_makes_no_object",
    .source = { { "a.c", SPN_TREE_SOURCE }, { "*.c", .kind = SPN_SOURCE_GLOB, .node = "N" } },
    .expect = { { "a.c.o" } },
  },
};

static const graph_t graph = { .pkgs = { { .name = "A", .nodes = { { "N" } } } } };

sp_test_each(unit_objects, create, test_t, tests, .setup = spn_test_ctx_setup, .teardown = units_teardown) {
  sp_mem_t mem = sp_test_arena(t);
  units_t* u = units_new(t, &graph);
  spn_resolved_pkg_t* resolved = units_resolved(u, "A");

  sp_str_t root = sp_fs_join_path(mem, test_dir_str(t), sp_str_lit("R"));
  sp_fs_create_dir(root);
  spn_path_t tree = spn_path_make(&u->ctx.roots, root);
  resolved->roots = (spn_tree_roots_t) { .recipe = tree, .source = tree };
  sp_carr_for(it->files, ft) {
    if (!it->files[ft]) {
      break;
    }
    sp_fs_write(sp_fs_join_path(mem, root, sp_cstr_as_str(it->files[ft])), sp_str_lit(""), SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms);
  }

  test_manifest_target(mem, units_manifest(u, "A"), sp_str_lit("X"), SPN_TARGET_KIND_EXE);
  spn_pkg_unit_t* pkg = SP_NULLPTR;
  sp_must_eq(t, SPN_OK, units_add_package(u, "A", &pkg));
  si_target_t* target = spn_pkg_get_target(&pkg->pkg, spn_intern_lit("X").id, SPN_TARGET_KIND_EXE);
  sp_must(t, target);
  sp_carr_for(it->source, st) {
    const source_t* source = &it->source[st];
    if (!source->path) {
      break;
    }
    sp_str_t path = sp_cstr_as_str(source->path);
    spn_path_base_t base = source->node
      ? (spn_path_base_t) { .kind = SPN_PATH_BASE_NODE, .node = sp_cstr_as_str(source->node) }
      : (spn_path_base_t) { .tree = source->tree };
    si_da(spn_path_t) exclude = sp_zero;
    if (source->exclude) {
      si_da_push(mem, exclude, si_tree_path(mem, &u->ctx.roots, pkg->paths.roots, base, sp_cstr_as_str(source->exclude)));
    }
    si_da_push(mem, target->source, ((spn_source_t) {
      .kind = source->kind,
      .path = source->node || source->tree
        ? si_tree_path(mem, &u->ctx.roots, pkg->paths.roots, base, path)
        : spn_path_make(&u->ctx.roots, path),
      .exclude = exclude,
      .base = base,
    }));
  }

  si_da(spn_target_unit_t*) targets = sp_zero;
  spn_target_unit_t* unit = SP_NULLPTR;
  sp_must_eq(t, SPN_OK, units_add_target(u, pkg, (graph_root_t) { "X", SPN_TARGET_KIND_EXE }, &unit));
  si_da_push(mem, targets, unit);
  sp_must_eq(t, SPN_OK, units_plan(u, targets));

  u32 count = 0;
  sp_carr_detect_len(it->expect, count, it->expect[count].name);
  sp_must_eq(t, count, (u32)si_da_size(unit->objects));
  sp_for(ot, count) {
    const object_t* expect = &it->expect[ot];
    const spn_compile_unit_t* object = unit->objects[ot];
    sp_test_kv_c(t, "object", expect->name);
    sp_expect_str_eq_c(t, object->name, expect->name);
    sp_expect_eq(t, (u32)(expect->node ? SPN_PATH_BASE_NODE : SPN_PATH_BASE_TREE), (u32)object->base.kind);
    if (expect->node) {
      sp_expect_str_eq_c(t, object->base.node, expect->node);
    }
  }
  return SP_OK;
}
