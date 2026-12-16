#include "harness.h"

static const rebuild_test_t rebuilds [] = {
  {
    .name = "source_glob_recurses_and_sees_new_dirs",
    .project = "test/integration/fixtures/glob/source",
    .copy = { "src", "two.c", "main.two.c" },
    .first = {
      .args = { "build" },
      .expect.exists = { exe("main") },
    },
    .rebuilds = {
      {
        .change.moves = {
          { .from = "two.c", .to = "src/b/two.c" },
          { .from = "main.two.c", .to = "main.c" },
        },
        .command = {
          .args = { "build" },
          .expect.exists = { exe("main") },
        },
      },
    },
    .watches = { { exe("main"), REBUILD_MTIME_CHANGED } },
  },
  {
    .name = "publish_glob_observes_new_files",
    .project = "test/integration/fixtures/glob/publish",
    .copy = { "packages/*", "c.h", "main.new.c" },
    .first = {
      .args = { "build" },
      .expect.exists = { exe("main"), pkg_store_file("D", "include/D/deep/b.h") },
    },
    .rebuilds = {
      {
        .change.moves = {
          { .from = "c.h", .to = "packages/D/include/new/c.h" },
          { .from = "main.new.c", .to = "main.c" },
        },
        .command = {
          .args = { "build" },
          .expect.exists = { exe("main"), pkg_store_file("D", "include/D/new/c.h") },
        },
      },
    },
  },
};

sp_test_each(glob, rebuild, rebuild_test_t, rebuilds) {
  return run_rebuild_test(t, *it);
}

static const command_test_t commands [] = {
  {
    .name = "exclude_leaves_out_sources_and_embeds",
    .project = "test/integration/fixtures/glob/exclude",
    .copy = { "src", "data" },
    .args = { "build" },
    .expect.exists = { exe("main") },
  },
  {
    .name = "source_glob_matches_nothing",
    .project = "test/integration/fixtures/glob/empty",
    .args = { "build" },
    .expect = { .rc = 1, .err = SPN_ERR_TARGET_SOURCE_EMPTY },
  },
};

sp_test_each(glob, commands, command_test_t, commands) {
  return run_command_test(t, *it);
}

static const identity_test_t identities [] = {
  {
    .name = "configure_glob_links_nested_sources_and_runs_once",
    .project = "test/integration/fixtures/glob/configure",
    .builds = { { "build" } },
    .expect.configured = { { "A", 1 } },
  },
};

sp_test_each(glob, identity, identity_test_t, identities) {
  return run_identity_test(t, *it);
}
