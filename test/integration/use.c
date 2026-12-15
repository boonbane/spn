#include "harness.h"

static const command_test_t commands [] = {
  {
    .name = "dependency_uses_its_own_configs",
    .project = "test/integration/fixtures/use/dependency",
    .copy = { "packages/*" },
    .args = { "build" },
    .expect.exists = { pkg_static_lib("B", "B"), exe("A") },
  },
  {
    .name = "kitchen_sink",
    .project = "test/integration/fixtures/use/kitchen_sink",
    .copy = { "B", "C.c", "E.c", "G.c" },
    .args = { "build" },
    .expect.exists = { pkg_static_lib("A", "G"), exe("A"), test_exe("K") },
  },
  {
    .name = "prebuilt_lib_takes_nothing",
    .project = "test/integration/fixtures/use/prebuilt",
    .copy = { "B.c", "C" },
    .args = { "build" },
    .expect = {
      .exists = { exe("A") },
      .missing = { pkg_shared_lib("A", "D") },
      .files = { { lit("C/libD.so"), .content = "D" } },
    },
  },
};

sp_test_each(use, commands, command_test_t, commands) {
  return run_command_test(t, *it);
}
