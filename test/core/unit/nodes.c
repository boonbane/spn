#include "unit.h"

#include "paths/paths.h"
#include "target/mutate.h"

typedef enum {
  USE_SOURCE,
  USE_EMBED,
  USE_INCLUDE,
  USE_PACKAGE_INCLUDE,
  USE_PUBLISH,
  USE_STAGE,
} use_t;

typedef struct {
  const c8* name;
  use_t use;
  const c8* node;
  struct {
    spn_err_t err;
  } expect;
} test_t;

static const test_t tests [] = {
  { .name = "source", .use = USE_SOURCE, .node = "N" },
  { .name = "embed", .use = USE_EMBED, .node = "N" },
  { .name = "include", .use = USE_INCLUDE, .node = "N" },
  { .name = "package_include", .use = USE_PACKAGE_INCLUDE, .node = "N" },
  { .name = "publish", .use = USE_PUBLISH, .node = "N" },
  { .name = "unknown_source", .use = USE_SOURCE, .node = "M", .expect.err = SPN_ERR_NODE_UNKNOWN },
  { .name = "unknown_embed", .use = USE_EMBED, .node = "M", .expect.err = SPN_ERR_NODE_UNKNOWN },
  { .name = "unknown_include", .use = USE_INCLUDE, .node = "M", .expect.err = SPN_ERR_NODE_UNKNOWN },
  { .name = "unknown_package_include", .use = USE_PACKAGE_INCLUDE, .node = "M", .expect.err = SPN_ERR_NODE_UNKNOWN },
  { .name = "unknown_publish", .use = USE_PUBLISH, .node = "M", .expect.err = SPN_ERR_NODE_UNKNOWN },
  { .name = "unknown_stage", .use = USE_STAGE, .node = "M", .expect.err = SPN_ERR_NODE_UNKNOWN },
};

static const graph_t graph = { .pkgs = { { .name = "A", .nodes = { { "N" } } } } };

sp_test_each(unit_nodes, plan, test_t, tests, .setup = spn_test_ctx_setup, .teardown = units_teardown) {
  sp_mem_t mem = sp_test_arena(t);
  units_t* u = units_new(t, &graph);

  si_pkg_info_t* manifest = units_manifest(u, "A");
  test_manifest_target(mem, manifest, sp_str_lit("X"), SPN_TARGET_KIND_EXE);
  spn_pkg_unit_t* pkg = SP_NULLPTR;
  sp_must_eq(t, SPN_OK, units_add_package(u, "A", &pkg));
  si_target_t* target = spn_pkg_get_target(&pkg->pkg, spn_intern_lit("X").id, SPN_TARGET_KIND_EXE);
  sp_must(t, target);

  spn_path_base_t source = { .tree = SPN_TREE_SOURCE };
  spn_path_base_t node = { .kind = SPN_PATH_BASE_NODE, .node = sp_cstr_as_str(it->node) };
  si_da_push(mem, target->source, ((spn_source_t) {
    .path = si_tree_path(mem, &u->ctx.roots, pkg->paths.roots, source, sp_str_lit("a.c")),
    .base = source,
  }));
  switch (it->use) {
    case USE_SOURCE: {
      si_da_push(mem, target->source, ((spn_source_t) {
        .path = si_tree_path(mem, &u->ctx.roots, pkg->paths.roots, node, sp_str_lit("G.c")),
        .base = node,
      }));
      break;
    }
    case USE_EMBED: {
      spn_target_add_embed(mem, target, (spn_embed_t) {
        .source = {
          .path = si_tree_path(mem, &u->ctx.roots, pkg->paths.roots, node, sp_str_lit("E.txt")),
          .base = node,
        },
        .dest = sp_str_lit("E.txt"),
      });
      break;
    }
    case USE_INCLUDE: {
      si_da_push(mem, target->include, ((spn_include_t) {
        .path = si_tree_path(mem, &u->ctx.roots, pkg->paths.roots, node, sp_str_lit("")),
        .base = node,
      }));
      break;
    }
    case USE_PACKAGE_INCLUDE: {
      si_da_push(mem, pkg->pkg.include, ((spn_include_t) {
        .path = si_tree_path(mem, &u->ctx.roots, pkg->paths.roots, node, sp_str_lit("")),
        .base = node,
      }));
      break;
    }
    case USE_PUBLISH: {
      si_da_push(mem, pkg->pkg.publish.entries, ((spn_publish_t) {
        .source = {
          .path = si_tree_path(mem, &u->ctx.roots, pkg->paths.roots, node, sp_str_lit("G.h")),
          .base = node,
        },
      }));
      break;
    }
    case USE_STAGE: {
      si_da_push(mem, manifest->stage, ((spn_stage_copy_t) { .node = node.node, .sub = sp_str_lit("G.txt"), .to = sp_str_lit("G.txt") }));
      break;
    }
  }

  si_da(spn_target_unit_t*) targets = sp_zero;
  spn_target_unit_t* unit = SP_NULLPTR;
  sp_must_eq(t, SPN_OK, units_add_target(u, pkg, (graph_root_t) { "X", SPN_TARGET_KIND_EXE }, &unit));
  si_da_push(mem, targets, unit);
  sp_must_eq(t, (u32)it->expect.err, (u32)units_plan(u, targets));
  return SP_OK;
}
