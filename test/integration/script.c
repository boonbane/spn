#include "harness.h"

static const command_test_t graphs [] = {
  { .name = "basic_node", .project = "test/integration/fixtures/script/basic_node", .args = { "build" } },
  { .name = "tree_output", .project = "test/integration/fixtures/script/tree_output", .args = { "build" } },
  { .name = "diamond_deps", .project = "test/integration/fixtures/script/diamond_deps", .args = { "build" } },
  { .name = "multi_output", .project = "test/integration/fixtures/script/multi_output", .args = { "build" } },
  { .name = "node_linking", .project = "test/integration/fixtures/script/node_linking", .args = { "build" } },
  { .name = "orphan_outputs", .project = "test/integration/fixtures/script/orphan_outputs", .args = { "build" }, .expect.exists = { work_file("O/O/O.h") } },
  { .name = "observed_list_root", .project = "test/integration/fixtures/script/observed_list_root", .args = { "build" } },
  { .name = "build_dep_node", .project = "test/integration/fixtures/script/build_dep_node", .args = { "build" } },
  { .name = "build_dep_build_dep", .project = "test/integration/fixtures/script/build_dep_build_dep", .args = { "build" } },
};

sp_test_each(script, graph, command_test_t, graphs) {
  return run_command_test(t, *it);
}

static const command_test_t work_trees [] = {
  { .name = "source", .project = "test/integration/fixtures/script/work_source", .args = { "build" }, .expect.exists = { exe("A") } },
  { .name = "include", .project = "test/integration/fixtures/script/work_include", .args = { "build" }, .expect.exists = { exe("A") } },
  { .name = "embed", .project = "test/integration/fixtures/script/work_embed", .args = { "build" }, .expect.exists = { exe("A") } },
  { .name = "embed_dir", .project = "test/integration/fixtures/script/work_embed_dir", .args = { "build" }, .expect.exists = { exe("A") } },
  { .name = "publish_glob", .project = "test/integration/fixtures/script/work_publish_glob", .args = { "build" }, .expect.exists = { exe("A") } },
  {
    .name = "source_glob",
    .project = "test/integration/fixtures/script/work_source_glob",
    .args = { "build" },
    .expect = {
      .exists = { exe("A") },
      .cc = { { .file = work_file("A/G/gen/a.c") }, { .file = work_file("A/G/gen/b.c") } },
    },
  },
  { .name = "source_glob_listed", .project = "test/integration/fixtures/script/work_source_glob_listed", .args = { "build" }, .expect.exists = { exe("A") } },
};

sp_test_each(script, work_tree, command_test_t, work_trees) {
  return run_command_test(t, *it);
}

static const command_test_t apis [] = {
  {
    .name = "configure_table",
    .project = "test/integration/fixtures/script/configure_table",
    .copy = { "include" },
    .args = { "build" },
    .expect.exists = { exe("configure_table") },
  },
  {
    .name = "configure_unmounted",
    .project = "test/integration/fixtures/script/configure_unmounted",
    .args = { "build" },
  },
  {
    .name = "node_roots",
    .project = "test/integration/fixtures/script/node_roots",
    .copy = { "X" },
    .args = { "build" },
    .expect.files = {
      { work_file("A/N/S"), .content = "S" },
      { work_file("A/N/M"), .content = "M" },
    },
  },
  {
    .name = "node_roots_read_only",
    .project = "test/integration/fixtures/script/node_roots_read_only",
    .copy = { "X" },
    .args = { "build" },
    .expect.files = {
      { work_file("A/N/S"), .content = "S" },
      { work_file("A/N/M"), .content = "M" },
      { lit("X"), .content = "M" },
    },
  },
  {
    .name = "node_link_mount",
    .project = "test/integration/fixtures/script/node_link_mount",
    .args = { "build" },
    .expect.files = {
      { work_file("M/L/X"), .content = "A" },
      { work_file("M/U/X"), .content = "U" },
    },
  },
  {
    .name = "program_name_context",
    .project = "test/integration/fixtures/script/module_name_collision",
    .args = { "build" },
    .expect.exists = { exe("configure") },
  },
  {
    .name = "shared_script",
    .project = "test/integration/fixtures/script/shared_script",
    .args = { "build" },
    .expect.files = { { work_file("S/gen/V.txt"), .content = "1" } },
  },
  {
    .name = "cross_package",
    .project = "test/integration/fixtures/script/cross_package",
    .args = { "build" },
    .expect = {
      .exists = { exe("cross_package") },
      .locked = { { .name = "spum" } },
    },
  },
  {
    .name = "embed_cross_linux_aarch64",
    .project = "test/integration/fixtures/target/embed",
    .copy = { "A.txt" },
    .when.target = "aarch64-linux-musl",
    .args = { "build", "--target", "aarch64-linux-musl" },
    .expect.exists = { target_exe("main", "aarch64-linux-musl") },
  },
  {
    .name = "embed_cross_windows_aarch64",
    .project = "test/integration/fixtures/target/embed",
    .copy = { "A.txt" },
    .when.target = "aarch64-windows-gnu",
    .args = { "build", "--target", "aarch64-windows-gnu" },
    .expect.exists = { target_exe("main", "aarch64-windows-gnu") },
  },
  {
    .name = "embed_cross_wasm32_wasi",
    .project = "test/integration/fixtures/target/embed",
    .copy = { "A.txt" },
    .when.target = "wasm32-wasi-musl",
    .args = { "build", "--target", "wasm32-wasi-musl" },
    .expect.exists = { target_exe("main", "wasm32-wasi-musl") },
  },
};

sp_test_each(script, api, command_test_t, apis) {
  return run_command_test(t, *it);
}

static const test_t embeds [] = {
  {
    .name = "manifest",
    .project = "test/integration/fixtures/target/embed",
    .copy = { "A.txt" },
    .actions = {
      { .kind = ACTION_RUN_CLI, .cli.cmd = "build" },
      { .kind = ACTION_RUN_BIN, .bin.file = exe("main") },
    },
  },
};

sp_test_each(script, embed, test_t, embeds) {
  return run_test(t, *it);
}

static const rebuild_test_t reruns [] = {
  {
    .name = "source_glob_cached",
    .project = "test/integration/fixtures/script/work_source_glob",
    .first = {
      .args = { "build" },
      .expect.events = { { .event = SPN_EVENT_TARGET_BUILD_PASSED } },
    },
    .rebuilds = {
      {
        .command = {
          .args = { "build" },
          .expect.events = { { .event = SPN_EVENT_TARGET_BUILD_PASSED, .absent = true } },
        },
      },
    },
  },
  {
    .name = "source_glob_rebuild_keeps_cc",
    .project = "test/integration/fixtures/script/work_source_glob",
    .first = {
      .args = { "build" },
    },
    .rebuilds = {
      {
        .command = {
          .args = { "build" },
          .expect.cc = { { .file = work_file("A/G/gen/a.c") } },
        },
      },
    },
  },
  {
    .name = "source_glob_grows",
    .project = "test/integration/fixtures/script/work_source_glob",
    .first = {
      .args = { "build" },
      .expect.cc = { { .file = work_file("A/G/gen/c.c"), .absent = true } },
    },
    .rebuilds = {
      {
        .change.moves = { { .from = "tools/build.change.c", .to = "tools/build.c" } },
        .command = {
          .args = { "build" },
          .expect = {
            .exists = { exe("A") },
            .cc = { { .file = work_file("A/G/gen/c.c") } },
          },
        },
      },
    },
  },
  {
    .name = "chained_nodes",
    .project = "test/integration/fixtures/script/chained_nodes",
    .copy = { "a.txt", "a.change.txt", "z.txt", "z.change.txt" },
    .first = {
      .args = { "build" },
      .expect.files = { { work_file("C/B/B.txt"), .content = "2" } },
    },
    .rebuilds = {
      {
        .change.moves = { { .from = "a.change.txt", .to = "a.txt" } },
        .command = {
          .args = { "build" },
          .expect = {
            .events = { { .event = SPN_EVENT_SCRIPT_USER_FN, .key = "tag", .value = "B" } },
            .files = { { work_file("C/B/B.txt"), .content = "6" } },
          },
        },
      },
      {
        .change.moves = { { .from = "z.change.txt", .to = "z.txt" } },
        .command = {
          .args = { "build" },
          .expect = {
            .events = {
              { .event = SPN_EVENT_SCRIPT_USER_FN, .key = "tag", .value = "A" },
              { .event = SPN_EVENT_SCRIPT_USER_FN, .key = "tag", .value = "B", .absent = true },
            },
            .files = { { work_file("C/B/B.txt"), .content = "6" } },
          },
        },
      },
    },
  },
  {
    .name = "script_edit",
    .project = "test/integration/fixtures/script/script_edit",
    .first = {
      .args = { "build" },
      .expect.files = { { work_file("E/gen/V.txt"), .content = "1" } },
    },
    .rebuilds = {
      {
        .change.moves = { { .from = "tools/build.change.c", .to = "tools/build.c" } },
        .command = {
          .args = { "build" },
          .expect = {
            .events = { { .event = SPN_EVENT_SCRIPT_USER_FN, .key = "tag", .value = "gen" } },
            .files = { { work_file("E/gen/V.txt"), .content = "2" } },
          },
        },
      },
    },
  },
  {
    .name = "tree_output_cached",
    .project = "test/integration/fixtures/script/tree_output",
    .first = {
      .args = { "build" },
      .expect.events = { { .event = SPN_EVENT_SCRIPT_USER_FN } },
    },
    .rebuilds = {
      {
        .command = {
          .args = { "build" },
          .expect.events = { { .event = SPN_EVENT_SCRIPT_USER_FN, .absent = true } },
        },
      },
    },
  },
  {
    .name = "tree_output_rerun_drops_file",
    .project = "test/integration/fixtures/script/tree_output_drop",
    .copy = { "H" },
    .first = {
      .args = { "build" },
      .expect.exists = { work_file("M/gen/gen/G/a.h"), work_file("M/gen/gen/G/d.h") },
    },
    .rebuilds = {
      {
        .change.remove_files = { lit("H/d.h") },
        .command = {
          .args = { "build" },
          .expect = {
            .exists = { work_file("M/gen/gen/G/a.h") },
            .missing = { work_file("M/gen/gen/G/d.h") },
          },
        },
      },
    },
  },
  {
    .name = "build_script_regenerates_deleted_output",
    .project = "test/integration/fixtures/script/build_script",
    .copy = { "include", "vendor" },
    .first = {
      .args = { "build" },
      .expect.exists = { exe("build_script"), work_file("build_script/gen_version/version.h") },
    },
    .rebuilds = {
      {
        .change.remove_files = { work_file("build_script/gen_version/version.h") },
        .command = {
          .args = { "build" },
          .expect.exists = { work_file("build_script/gen_version/version.h") },
        },
      },
    },
  },
  {
    .name = "build_deps_replay",
    .project = "test/integration/fixtures/script/build_deps",
    .first = {
      .args = { "build" },
      .expect.exists = { exe("build_deps") },
    },
    .rebuilds = {
      {
        .change.remove_dirs = { "build" },
        .command = {
          .args = { "build" },
          .expect = {
            .events = { { .event = SPN_EVENT_TARGET_BUILD_PASSED, .absent = true } },
            .exists = { exe("build_deps") },
          },
        },
      },
    },
  },
  {
    .name = "publish_replay",
    .project = "test/integration/fixtures/script/publish_replay",
    .copy = { "packages/*" },
    .first = {
      .args = { "build" },
      .expect = {
        .events = { { .event = SPN_EVENT_SCRIPT_USER_FN } },
        .exists = { pkg_store_file("kit", "include/kit.h"), pkg_store_file("kit", "include/gen.h"), exe("main") },
      },
    },
    .rebuilds = {
      {
        .change.remove_dirs = { "build" },
        .command = {
          .args = { "build" },
          .expect = {
            .events = {
              { .event = SPN_EVENT_SCRIPT_USER_FN, .absent = true },
              { .event = SPN_EVENT_TARGET_BUILD_PASSED, .absent = true },
            },
            .exists = { pkg_store_file("kit", "include/kit.h"), pkg_store_file("kit", "include/gen.h"), exe("main") },
          },
        },
      },
    },
  },
  {
    .name = "embed_dir",
    .project = "test/integration/fixtures/script/embed_dir",
    .copy = { "H" },
    .first = {
      .args = { "build" },
      .expect = {
        .events = { { .event = SPN_EVENT_SCRIPT_USER_FN } },
        .exists = { exe("M") },
      },
    },
    .rebuilds = {
      {
        .command = {
          .args = { "build" },
          .expect.events = {
            { .event = SPN_EVENT_SCRIPT_USER_FN, .absent = true },
            { .event = SPN_EVENT_TARGET_BUILD_PASSED, .absent = true },
          },
        },
      },
      {
        .change.moves = { { .from = "H/a.change.h", .to = "H/a.h" } },
        .command = {
          .args = { "build" },
          .expect.events = {
            { .event = SPN_EVENT_SCRIPT_USER_FN },
            { .event = SPN_EVENT_EMBED_PASSED },
          },
        },
      },
    },
    .watches = {
      { .file = exe("M"), .mtime = REBUILD_MTIME_CHANGED },
    },
  },
  {
    .name = "observed_read",
    .project = "test/integration/fixtures/script/observed_read",
    .copy = { "X" },
    .first = {
      .args = { "build" },
      .expect.files = { { work_file("A/N/N.h"), .content = "#define A\n" } },
    },
    .rebuilds = {
      {
        .change.writes = { { .file = "X", .content = "B" } },
        .command = {
          .args = { "build" },
          .expect = {
            .events = {
              { .event = SPN_EVENT_SCRIPT_USER_FN, .key = "tag", .value = "N" },
              { .event = SPN_EVENT_TARGET_BUILD_PASSED, .key = "subject.target", .value = "M" },
            },
            .files = { { work_file("A/N/N.h"), .content = "#define B\n" } },
          },
        },
      },
    },
  },
  {
    .name = "observed_list",
    .project = "test/integration/fixtures/script/observed_list",
    .copy = { "D" },
    .first = {
      .args = { "build" },
      .expect.files = { { work_file("A/N/N"), .content = "A" } },
    },
    .rebuilds = {
      {
        .change.writes = { { .file = "D/B", .content = "B" } },
        .command = {
          .args = { "build" },
          .expect = {
            .events = { { .event = SPN_EVENT_SCRIPT_USER_FN, .key = "tag", .value = "N" } },
            .files = { { work_file("A/N/N"), .content = "AB" } },
          },
        },
      },
      {
        .change.remove_files = { lit("D/A") },
        .command = {
          .args = { "build" },
          .expect = {
            .events = { { .event = SPN_EVENT_SCRIPT_USER_FN, .key = "tag", .value = "N" } },
            .files = { { work_file("A/N/N"), .content = "B" } },
          },
        },
      },
    },
  },
  {
    .name = "observed_open_absent",
    .project = "test/integration/fixtures/script/observed_open_absent",
    .first = {
      .args = { "build" },
      .expect.files = { { work_file("A/N/N"), .content = "A" } },
    },
    .rebuilds = {
      {
        .change.writes = { { .file = "X", .content = "B" } },
        .command = {
          .args = { "build" },
          .expect = {
            .events = { { .event = SPN_EVENT_SCRIPT_USER_FN, .key = "tag", .value = "N" } },
            .files = { { work_file("A/N/N"), .content = "B" } },
          },
        },
      },
    },
  },
  {
    .name = "observed_stat_absent",
    .project = "test/integration/fixtures/script/observed_stat_absent",
    .first = {
      .args = { "build" },
      .expect.files = { { work_file("A/N/N"), .content = "A" } },
    },
    .rebuilds = {
      {
        .change.writes = { { .file = "X", .content = "B" } },
        .command = {
          .args = { "build" },
          .expect = {
            .events = { { .event = SPN_EVENT_SCRIPT_USER_FN, .key = "tag", .value = "N" } },
            .files = { { work_file("A/N/N"), .content = "B" } },
          },
        },
      },
    },
  },
  {
    .name = "observed_manifest_read",
    .project = "test/integration/fixtures/script/observed_manifest",
    .copy = { "X" },
    .first = {
      .args = { "build" },
      .expect.files = { { work_file("A/N/N"), .content = "A" } },
    },
    .rebuilds = {
      {
        .change.writes = { { .file = "X", .content = "B" } },
        .command = {
          .args = { "build" },
          .expect = {
            .events = { { .event = SPN_EVENT_SCRIPT_USER_FN, .key = "tag", .value = "N" } },
            .files = { { work_file("A/N/N"), .content = "B" } },
          },
        },
      },
    },
  },
  {
    .name = "observed_unrelated",
    .project = "test/integration/fixtures/script/observed_read",
    .copy = { "X", "Y" },
    .first = {
      .args = { "build" },
      .expect.events = { { .event = SPN_EVENT_SCRIPT_USER_FN, .key = "tag", .value = "N" } },
    },
    .rebuilds = {
      {
        .change.writes = { { .file = "Y", .content = "B" } },
        .command = {
          .args = { "build" },
          .expect.events = { { .event = SPN_EVENT_SCRIPT_USER_FN, .absent = true } },
        },
      },
      {
        .change.writes = { { .file = "Z", .content = "A" } },
        .command = {
          .args = { "build" },
          .expect.events = { { .event = SPN_EVENT_SCRIPT_USER_FN, .absent = true } },
        },
      },
    },
  },
};

sp_test_each(script, rerun, rebuild_test_t, reruns) {
  return run_rebuild_test(t, *it);
}

static const identity_test_t identities [] = {
  {
    .name = "build_deps_lock",
    .project = "test/integration/fixtures/script/build_deps",
    .builds = { { "build" } },
    .expect.locked = { { .name = "spum" } },
  },
  {
    .name = "build_deps_get_one_store_entry",
    .project = "test/integration/fixtures/script/build_deps",
    .builds = { { "build" } },
    .expect.store = { { "spum", 1 } },
  },
  {
    .name = "build_deps_configure",
    .project = "test/integration/fixtures/script/build_deps",
    .builds = { { "build" } },
    .expect.configured = { { "spum", 1 } },
  },
  {
    .name = "build_dep_closure_locks",
    .project = "test/integration/fixtures/script/build_dep_closure",
    .builds = { { "build" } },
    .expect.locked = { { .name = "alpha" }, { .name = "beta" } },
  },
  {
    .name = "build_dep_closure_gets_one_store_entry_each",
    .project = "test/integration/fixtures/script/build_dep_closure",
    .builds = { { "build" } },
    .expect.store = { { "alpha", 1 }, { "beta", 1 } },
  },
  {
    .name = "build_dep_static_gets_one_store_entry",
    .project = "test/integration/fixtures/script/build_dep_static",
    .builds = { { "build" } },
    .expect.store = { { "spum", 1 } },
  },
  {
    .name = "build_dep_identity_ignores_profile",
    .project = "test/integration/fixtures/script/build_dep_static",
    .builds = { { "build" }, { "build", "-m", "release" } },
    .expect.store = { { "spum", 1 } },
  },
  {
    .name = "dual_membership_gets_two_store_entries",
    .project = "test/integration/fixtures/script/dual_ctx",
    .builds = { { "build" } },
    .expect.store = { { "gamma", 2 } },
  },
  {
    .name = "dual_membership_configures_per_build",
    .project = "test/integration/fixtures/script/dual_ctx",
    .builds = { { "build" } },
    .expect.configured = { { "gamma", 2 } },
  },
  {
    .name = "scripted_root_configures_once",
    .project = "test/integration/fixtures/script/scripted_root",
    .builds = { { "build" } },
    .expect.configured = { { "A", 1 } },
  },
};

sp_test_each(script, identity, identity_test_t, identities) {
  return run_identity_test(t, *it);
}

static const command_test_t rejections [] = {
  { .name = "handle_null", .project = "test/integration/fixtures/script/handle_null", .args = { "build" } },
  { .name = "handle_kind", .project = "test/integration/fixtures/script/handle_kind", .args = { "build" } },
  { .name = "node_fn_without_build_script", .project = "test/integration/fixtures/script/node_fn_without_build_script", .args = { "build" } },
  { .name = "fmt_missing_arg", .project = "test/integration/fixtures/script/fmt_missing_arg", .args = { "build" } },
  { .name = "fmt_bad_placeholder", .project = "test/integration/fixtures/script/fmt_bad_placeholder", .args = { "build" } },
  { .name = "fmt_null_passed_on", .project = "test/integration/fixtures/script/fmt_null_passed_on", .args = { "build" } },
  { .name = "str_null", .project = "test/integration/fixtures/script/str_null", .args = { "build" } },
  { .name = "out_misaligned", .project = "test/integration/fixtures/script/out_misaligned", .args = { "build" } },
};

sp_test_each(script, rejection, command_test_t, rejections) {
  return run_command_test(t, *it);
}

static const command_test_t failures [] = {
  { .name = "configure_error", .project = "test/integration/fixtures/script/configure_error", .args = { "build" }, .expect = { .rc = 1, .err = SPN_ERR_WASM_SCRIPT_ERROR } },
  { .name = "propagated_error", .project = "test/integration/fixtures/script/propagated_error", .args = { "build" }, .expect = { .rc = 1, .err = SPN_ERR_NODE_NO_SCRIPT } },
  { .name = "missing_node_fn", .project = "test/integration/fixtures/script/missing_node_fn", .args = { "build" }, .expect = { .rc = 1, .err = SPN_ERR_WASM_EXPORT_NOT_FOUND } },
  { .name = "unknown_node", .project = "test/integration/fixtures/script/unknown_node", .args = { "build" }, .expect = { .rc = 1, .err = SPN_ERR_NODE_UNKNOWN } },
  { .name = "name_separator_node", .project = "test/integration/fixtures/script/name_separator_node", .args = { "build" }, .expect = { .rc = 1, .err = SPN_ERR_NODE_TAG } },
  { .name = "duplicate_node", .project = "test/integration/fixtures/script/duplicate_node", .args = { "build" }, .expect = { .rc = 1, .err = SPN_ERR_NODE_DUPLICATE } },
  { .name = "missing_embed", .project = "test/integration/fixtures/script/missing_embed", .args = { "build" }, .expect = { .rc = 1, .err = SPN_ERR_DAG_MISSING_INPUT } },
  { .name = "source_glob_empty", .project = "test/integration/fixtures/script/work_source_glob_empty", .args = { "build" }, .expect = { .rc = 1, .err = SPN_ERR_TARGET_SOURCE_EMPTY } },
};

sp_test_each(script, failure, command_test_t, failures) {
  return run_command_test(t, *it);
}
