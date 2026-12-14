#include "unit.h"

#include "paths/paths.h"
#include "target/mutate.h"

typedef enum {
  USE_SOURCE,
  USE_EMBED,
  USE_INCLUDE,
  USE_PACKAGE_INCLUDE,
} use_t;

typedef struct {
  const c8* name;
  use_t use;
  const c8* node;
  spn_err_t err;
} test_t;

static const test_t tests [] = {
  { .name = "source", .use = USE_SOURCE, .node = "N" },
  { .name = "embed", .use = USE_EMBED, .node = "N" },
  { .name = "include", .use = USE_INCLUDE, .node = "N" },
  { .name = "package_include", .use = USE_PACKAGE_INCLUDE, .node = "N" },
  { .name = "unknown_source", .use = USE_SOURCE, .node = "M", .err = SPN_ERR_NODE_UNKNOWN },
  { .name = "unknown_embed", .use = USE_EMBED, .node = "M", .err = SPN_ERR_NODE_UNKNOWN },
  { .name = "unknown_include", .use = USE_INCLUDE, .node = "M", .err = SPN_ERR_NODE_UNKNOWN },
  { .name = "unknown_package_include", .use = USE_PACKAGE_INCLUDE, .node = "M", .err = SPN_ERR_NODE_UNKNOWN },
};

static const graph_t graph = { .pkgs = { { .name = "A", .nodes = { { "N" } } } } };

sp_test_each(unit_nodes, resolve, test_t, tests, .setup = spn_test_ctx_setup, .teardown = units_teardown) {
  sp_mem_t mem = sp_test_arena(t);
  units_t* u = units_new(t, &graph);

  test_manifest_target(mem, units_manifest(u, "A"), sp_str_lit("X"), SPN_TARGET_KIND_EXE);
  spn_pkg_unit_t* pkg = SP_NULLPTR;
  sp_must_eq(t, SPN_OK, units_add_package(u, "A", &pkg));
  si_target_t* target = spn_pkg_get_target(&pkg->pkg, spn_intern_lit("X").id, SPN_TARGET_KIND_EXE);
  sp_must(t, target);

  sp_str_t node = sp_cstr_as_str(it->node);
  spn_path_t dir = spn_path_join(mem, pkg->paths.work, node);
  si_da_push(mem, target->source, ((spn_source_t) {
    .kind = SPN_SOURCE_FILE,
    .path = spn_tree_path(mem, &u->ctx.roots, pkg->paths.roots, SPN_TREE_SOURCE, sp_str_lit("a.c")),
  }));
  switch (it->use) {
    case USE_SOURCE: {
      si_da_push(mem, target->source, ((spn_source_t) {
        .kind = SPN_SOURCE_FILE,
        .path = spn_path_join(mem, dir, sp_str_lit("G.c")),
        .node = node,
      }));
      break;
    }
    case USE_EMBED: {
      spn_target_add_embed(mem, target, (spn_embed_t) {
        .kind = SPN_EMBED_FILE,
        .path = spn_path_join(mem, dir, sp_str_lit("E.txt")),
        .node = node,
        .dest = sp_str_lit("E.txt"),
      });
      break;
    }
    case USE_INCLUDE: {
      si_da_push(mem, target->include, ((spn_include_t) { .path = dir, .node = node }));
      break;
    }
    case USE_PACKAGE_INCLUDE: {
      si_da_push(mem, pkg->pkg.include, ((spn_include_t) { .path = dir, .node = node }));
      break;
    }
  }

  si_da(spn_target_unit_t*) targets = sp_zero;
  spn_target_unit_t* unit = SP_NULLPTR;
  sp_must_eq(t, SPN_OK, units_add_target(u, pkg, (graph_root_t) { "X", SPN_TARGET_KIND_EXE }, &unit));
  si_da_push(mem, targets, unit);
  sp_must_eq(t, (u32)it->err, (u32)units_plan(u, targets));
  if (it->err) {
    return SP_OK;
  }

  switch (it->use) {
    case USE_SOURCE: {
      sp_must_eq(t, 2, (u32)si_da_size(unit->objects));
      sp_must(t, !unit->objects[0]->node);
      sp_must(t, unit->objects[1]->node);
      sp_expect_str_eq_c(t, unit->objects[1]->node->tag, it->node);
      sp_expect_str_eq_c(t, unit->objects[1]->name, "work/N/G.c.o");
      break;
    }
    case USE_EMBED: {
      sp_must_eq(t, 1, (u32)si_da_size(unit->embeds));
      sp_must(t, unit->embeds[0].node);
      sp_expect_str_eq_c(t, unit->embeds[0].node->tag, it->node);
      break;
    }
    case USE_INCLUDE:
    case USE_PACKAGE_INCLUDE: {
      break;
    }
  }
  return SP_OK;
}
