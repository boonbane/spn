#include "spn_test.h"

#include "intern/intern.h"
#include "codegen/codegen.h"
#include "codegen/lower.h"
#include "manifest.gen.h"
#include "manifest.h"
#include "target/types.h"
#include "profile/types.h"
#include "index/types.h"
#include "arg.h"
#include "toolchain/types.h"
#include "toml/loader.h"
#include "semver/compare.h"
#include "triple/triple.h"
#include "when/when.h"

////////////////
// DESCRIPTOR //
////////////////
typedef struct {
  const c8* value;
  const c8* when;
  spn_tree_t tree;
  const c8* node;
} gated_t;

typedef struct {
  const c8* value;
  const c8* when;
  spn_tree_t tree;
  const c8* node;
  spn_source_kind_t kind;
  const c8* exclude [3];
} source_t;

typedef struct {
  const c8* pattern;
  const c8* dest;
  const c8* when;
  spn_tree_t tree;
  const c8* node;
  spn_publish_root_t root;
  spn_source_kind_t kind;
  const c8* exclude [3];
} publish_t;

typedef struct {
  const c8* path;
  const c8* stub;
  const c8* when;
  spn_tree_t tree;
} prebuilt_t;

typedef struct {
  const c8* sub;
  const c8* to;
  const c8* node;
} stage_t;

typedef struct {
  const c8* path;
  const c8* dest;
  const c8* data_type;
  const c8* size_type;
  const c8* when;
  spn_tree_t tree;
  const c8* node;
  spn_source_kind_t kind;
  const c8* exclude [3];
} embed_t;

typedef struct {
  const c8* name;
  spn_linkage_set_t linkages;
  bool no_link;
  source_t source [4];
  publish_t publish [4];
  gated_t include [4];
  gated_t define [4];
  gated_t flags [4];
  gated_t link_flags [4];
  gated_t linker_script [4];
  prebuilt_t prebuilt [4];
  gated_t system_deps [4];
  gated_t host_deps [4];
  gated_t deps [4];
  gated_t frameworks [4];
  embed_t embed [6];
  spn_cxx_decl_t cxx;
  const c8* when;
} target_t;

typedef struct {
  const c8* name;
  spn_pkg_source_t source;
  const c8* file;
  u8 build;
  u8 test;
  u8 tool;
  u8 public;
  const c8* when;
  const c8* options;
} dep_t;

typedef struct {
  const c8* when;
  const c8* value;
} option_default_t;

typedef struct {
  const c8* name;
  spn_option_type_t type;
  bool additive;
  bool public;
  const c8* define;
  const c8* values [4];
  option_default_t defaults [4];
} option_t;

typedef struct {
  spn_triple_t triple;
  spn_sdk_source_t source;
  test_arg_t sdk;
  struct {
    spn_runtime_set_t supported;
    test_arg_t c [2];
    test_arg_t cxx [2];
  } runtime;
  struct {
    spn_sanitizer_set_t supported;
    struct {
      spn_sanitizer_t sanitizer;
      test_arg_t files [2];
    } files [si_sanitizer_count];
  } sanitizers;
} toolchain_target_t;

typedef struct {
  const c8* name;
  const c8* url;
  const c8* sha256;
  const c8* mirrors;
  test_arg_t compiler;
  const c8* args [8];
  test_arg_t archiver;
  test_arg_t cxx;
  const c8* cxx_args [8];
  spn_cc_driver_t driver;
  bool lld;
  bool host_row;
  const c8* link_args [2];
  spn_triple_t hosts [2];
  toolchain_target_t targets [5];
} toolchain_t;

typedef struct {
  const c8* key;
  spn_linkage_t kind;
  const c8* options;
  bool defaults_declined;
} profile_dep_t;

typedef struct {
  const c8* name;
  gated_t toolchain [4];
  gated_t standard [4];
  gated_t mode [4];
  gated_t opt [4];
  gated_t strip [4];
  gated_t abi [4];
  spn_sanitizer_set_t sanitizers;
  bool sanitizers_set;
  spn_linkage_set_t emit;
  bool emit_set;
  bool static_deps;
  bool static_deps_set;
  spn_os_t os;
  spn_arch_t arch;
  const c8* options;
  profile_dep_t deps [2];
  struct {
    const c8* toolset;
    const c8* sdk;
  } msvc;
} profile_t;

typedef struct {
  const c8* name;
  const c8* url;
  const c8* path;
  spn_index_protocol_t protocol;
  spn_index_format_t format;
  spn_index_kind_t kind;
} index_t;

typedef struct {
  spn_err_t code;
  const c8* path;
  const c8* either;
} issue_t;

typedef struct {
  const c8* name;
  const c8* files [4];
} patch_t;

typedef struct {
  const c8* name;
  const c8* manifest;
  const c8* pkg_name;
  const c8* url;
  const c8* repo;
  const c8* author;
  const c8* maintainer;
  spn_semver_t version;
  const c8* commit;
  gated_t include [4];
  source_t build_source [4];
  gated_t build_include [4];
  gated_t build_define [4];
  gated_t build_flags [4];
  gated_t define [8];
  gated_t system_deps [8];
  gated_t host_deps [8];
  gated_t frameworks [4];
  struct {
    publish_t entries [4];
    gated_t define [4];
    gated_t system_deps [4];
    gated_t frameworks [4];
  } publish;
  stage_t stage [4];
  issue_t issues [16];
  target_t libs [8];
  target_t exes [8];
  target_t tools [8];
  target_t tests [8];
  target_t examples [8];
  dep_t deps [8];
  toolchain_t toolchains [4];
  profile_t profiles [4];
  index_t indexes [4];
  option_t options [4];
  patch_t patches [4];
} test_t;

///////////
// CASES //
///////////
static const test_t tests [] = {
  {
    .name = "lib_shared",
    .manifest = "shared_lib",
    .libs = {
      { .name = "t", .linkages = { .shared = true }, .source = { { "a.c" } } }
    }
  },
  {
    .name = "lib_default_kinds",
    .manifest = "default_kinds_lib",
    .libs = {
      { .name = "B", .linkages = { .static_lib = true }, .source = { { "C.c" } } }
    }
  },
  {
    .name = "lib_source_glob",
    .manifest = "source_glob",
    .libs = {
      { .name = "t", .linkages = { .static_lib = true }, .source = { { "a.c" }, { "src/*.c", .kind = SPN_SOURCE_GLOB } } }
    }
  },
  {
    .name = "lib_no_link",
    .manifest = "no_link_lib",
    .libs = {
      { .name = "t", .linkages = { .static_lib = true }, .no_link = true, .source = { { "a.c" } } }
    }
  },
  {
    .name = "lib_link_true",
    .manifest = "link_true_lib",
    .libs = {
      { .name = "t", .linkages = { .static_lib = true }, .source = { { "a.c" } } }
    }
  },
  {
    .name = "lib_shared_file",
    .manifest = "shared_file_lib",
    .libs = {
      { .name = "B", .linkages = { .shared = true }, .prebuilt = {
        { "B.dll", "B.lib", "os = \"windows\"", SPN_TREE_MANIFEST },
        { "libB.so" },
        { .stub = "libB.tbd", .when = "os = \"macos\"" },
      } }
    }
  },
  {
    .name = "backslashes_are_separators",
    .manifest = "paths_backslash",
    .include = { { "C/D" } },
    .publish.entries = { { "C/*.h", "D/E", .kind = SPN_SOURCE_GLOB } },
    .stage = { { "C/G.txt", "D/G.txt", "N" } },
    .libs = {
      {
        .name = "B",
        .linkages = { .shared = true },
        .source = { { "C/b.c" } },
        .include = { { "C/D" } },
        .linker_script = { { "C/b.ld" } },
        .embed = { { "C/b.bin", .dest = "D/b.bin" } },
      },
      {
        .name = "F",
        .linkages = { .shared = true },
        .prebuilt = { { "C/F.dll", "C/F.lib" } },
      },
    }
  },
  {
    .name = "lib_all_fields",
    .manifest = "lib_all_fields",
    .libs = {
      {
        .name = "t",
        .linkages = { .static_lib = true, .shared = true },
        .source = { { "main.c" } },
        .publish = { { "header.h", "" } },
        .include = { { "include/dir" } },
        .define = { { "SPUM" } },
        .flags = { { "-flag" } },
        .link_flags = { { "-A" } },
        .linker_script = { { "a.ld" } },
        .deps = { { "spum" } },
      }
    }
  },
  {
    .name = "exe",
    .manifest = "exe",
    .exes = {
      { .name = "t" }
    }
  },
  {
    .name = "exe_publish_share",
    .manifest = "exe_publish_share",
    .exes = {
      { .name = "t", .publish = { { "data/*", "d", .root = SPN_PUBLISH_ROOT_SHARE, .kind = SPN_SOURCE_GLOB } } }
    }
  },
  {
    .name = "validate_exe_publish_include",
    .manifest = "validate_exe_publish_include",
    .exes = {
      { .name = "t", .publish = { { "t.h", "" } } }
    },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "bin[0].publish.include" },
    }
  },
  {
    .name = "tool",
    .manifest = "tool",
    .tools = {
      { .name = "t" }
    }
  },
  {
    .name = "test",
    .manifest = "target_test",
    .tests = {
      { .name = "t" }
    }
  },
  {
    .name = "example",
    .manifest = "target_example",
    .examples = {
      { .name = "t" }
    }
  },
  {
    .name = "target_gated",
    .manifest = "target_gated",
    .exes = {
      { .name = "A", .when = "os = \"linux\"" }
    }
  },
  {
    .name = "dep_index",
    .manifest = "dep_index",
    .deps = {
      { .name = "foo", .source = SPN_PKG_SOURCE_INDEX }
    }
  },
  {
    .name = "dep_file",
    .manifest = "dep_file",
    .deps = {
      { .name = "foo", .source = SPN_PKG_SOURCE_FILE, .file = "/abs/foo/spn.toml" }
    }
  },
  {
    .name = "dep_file_relative",
    .manifest = "dep_file_relative",
    .deps = {
      { .name = "foo", .source = SPN_PKG_SOURCE_FILE, .file = "vendor/foo/spn.toml" }
    }
  },
  {
    .name = "dep_test",
    .manifest = "dep_test",
    .deps = {
      { .name = "bar", .source = SPN_PKG_SOURCE_INDEX, .test = 1 }
    }
  },
  {
    .name = "dep_build",
    .manifest = "dep_build",
    .deps = {
      { .name = "baz", .source = SPN_PKG_SOURCE_INDEX, .build = 1 }
    }
  },
  {
    .name = "dep_tool",
    .manifest = "dep_tool",
    .deps = {
      { .name = "A", .source = SPN_PKG_SOURCE_INDEX, .tool = 1 }
    }
  },
  {
    .name = "dep_public",
    .manifest = "dep_public",
    .deps = {
      { .name = "foo", .source = SPN_PKG_SOURCE_INDEX, .public = 1 }
    }
  },
  // The same name under two kinds must survive as two requests, not collapse
  {
    .name = "dep_dual_kind",
    .manifest = "dep_dual_kind",
    .deps = {
      { .name = "foo", .source = SPN_PKG_SOURCE_INDEX },
      { .name = "foo", .source = SPN_PKG_SOURCE_INDEX, .build = 1 }
    }
  },
  {
    .name = "cxx_lib",
    .manifest = "cxx_lib",
    .libs = {
      {
        .name = "t",
        .linkages = { .static_lib = true },
        .source = { { "spum.cpp" } },
        .cxx = { .standard = SPN_CXX14, .exceptions = SPN_CXX_EXCEPTIONS_OFF, .no_rtti = true },
      }
    }
  },
  {
    .name = "cxx_exceptions",
    .manifest = "cxx_exceptions",
    .libs = {
      {
        .name = "t",
        .linkages = { .static_lib = true },
        .source = { { "spum.cpp" } },
        .cxx = { .exceptions = SPN_CXX_EXCEPTIONS_ON },
      }
    }
  },
  {
    .name = "cxx_lib_defaults",
    .manifest = "cxx_lib_defaults",
    .libs = {
      {
        .name = "t",
        .linkages = { .static_lib = true },
        .source = { { "spum.cpp" } },
      }
    }
  },
  {
    .name = "validate_cxx_bad_standard",
    .manifest = "validate_cxx_bad_standard",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].cxx.standard" }
    }
  },
  {
    .name = "validate_relative_path",
    .manifest = "validate_relative_path",
    .issues = {
      { SPN_ERR_CODEGEN_PATH },
      { SPN_ERR_CODEGEN_PATH },
    },
    .exes = {
      {
        .name = "t",
        .source = { { "c.c" } },
      }
    }
  },
  {
    .name = "validate_absolute_path",
    .manifest = "validate_absolute_path",
    .issues = {
      { SPN_ERR_CODEGEN_ABSOLUTE },
      { SPN_ERR_CODEGEN_ABSOLUTE },
    },
    .exes = {
      {
        .name = "t",
        .source = { { "c.c" } },
      }
    }
  },
  {
    .name = "validate_root_source",
    .manifest = "validate_root_source",
    .issues = {
      { SPN_ERR_CODEGEN_PATH },
    },
    .exes = {
      {
        .name = "t",
        .source = { { "c.c" } },
      }
    }
  },
  {
    .name = "validate_root_nested",
    .manifest = "validate_root_nested",
    .issues = {
      { SPN_ERR_CODEGEN_PATH },
      { SPN_ERR_CODEGEN_PATH },
    },
    .exes = {
      { .name = "t" }
    }
  },
  {
    .name = "validate_empty_path",
    .manifest = "validate_empty_path",
    .issues = {
      { SPN_ERR_CODEGEN_PATH },
    },
  },
  {
    .name = "validate_build_path",
    .manifest = "validate_build_path",
    .issues = {
      { SPN_ERR_CODEGEN_IN_BUILD, "package.include[0]" },
      { SPN_ERR_CODEGEN_IN_BUILD, "package.publish.include[0].from" },
      { SPN_ERR_CODEGEN_IN_BUILD, "lib[0].source[0]" },
      { SPN_ERR_CODEGEN_IN_BUILD, "lib[0].linker_script[0]" },
      { SPN_ERR_CODEGEN_IN_BUILD, "lib[0].embed[0]" },
      { SPN_ERR_CODEGEN_IN_BUILD, "lib[1].publish.include[0].from" },
      { SPN_ERR_CODEGEN_IN_BUILD, "lib[2].include[0]" },
      { SPN_ERR_CODEGEN_IN_BUILD, "lib[3].shared[0].path" },
      { SPN_ERR_CODEGEN_IN_BUILD, "lib[3].shared[0].stub" },
    },
    .libs = {
      {
        .name = "B",
        .linkages = { .shared = true },
        .source = { { "builder/b.c" }, { "build/b.c", .node = "N" } },
      },
    }
  },
  {
    .name = "validate_source_extension",
    .manifest = "validate_source_extension",
    .build_source = { { "tools/build.c" } },
    .issues = {
      { SPN_ERR_CODEGEN_EXTENSION, "package.build.source[1]" },
      { SPN_ERR_CODEGEN_EXTENSION, "lib[0].source[2]" },
      { SPN_ERR_CODEGEN_EXTENSION, "lib[0].source[3]" },
      { SPN_ERR_CODEGEN_EXTENSION, "lib[0].source[4]" },
      { SPN_ERR_CODEGEN_EXTENSION, "lib[0].source[5]" },
      { SPN_ERR_CODEGEN_EXTENSION, "lib[0].source[6]" },
      { SPN_ERR_CODEGEN_EXTENSION, "lib[0].source[7]" },
      { SPN_ERR_CODEGEN_EXTENSION, "lib[0].source[9]" },
    },
    .libs = {
      {
        .name = "B",
        .linkages = { .static_lib = true },
        .source = { { "b.c" }, { "b.m" }, { "src/**/*.cc", .kind = SPN_SOURCE_GLOB } },
      },
    }
  },
  {
    .name = "validate_name_package",
    .manifest = "validate_name_package",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "package.name" },
    },
  },
  {
    .name = "validate_name_target",
    .manifest = "validate_name_target",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].name" },
      { SPN_ERR_CODEGEN_INVALID, "bin[0].name" },
      { SPN_ERR_CODEGEN_INVALID, "tool[0].name" },
      { SPN_ERR_CODEGEN_INVALID, "test[0].name" },
      { SPN_ERR_CODEGEN_INVALID, "example[0].name" },
    },
  },
  {
    .name = "validate_name_profile",
    .manifest = "validate_name_profile",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "profile.A/B" },
    },
  },
  {
    .name = "validate_name_key",
    .manifest = "validate_name_key",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "A/B" },
      { SPN_ERR_CODEGEN_INVALID, "patch.A/B" },
    },
  },
  {
    .name = "target_dep_gated",
    .manifest = "target_dep_gated",
    .exes = {
      { .name = "B", .deps = { { "A", "os = \"linux\"" } } }
    },
  },
  {
    .name = "validate_target_dep_not_lib",
    .manifest = "validate_target_dep_not_lib",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "bin[1].deps[0]" },
    },
  },
  {
    .name = "validate_target_dep_package",
    .manifest = "validate_target_dep_package",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "bin[0].deps[0]" },
    },
  },
  {
    .name = "validate_cxx_source_on_build_script",
    .manifest = "validate_cxx_source_on_build_script",
    .build_source = { { "tools/build.cpp" } },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "package.build.source" }
    }
  },
  {
    .name = "toolchain_cxx",
    .manifest = "toolchain_cxx",
    .toolchains = {
      {
        .name = "custom",
        .compiler = { .name = "cc" },
        .archiver = { .name = "ar" },
        .cxx = { .name = "g++" },
        .cxx_args = { "-pthread" },
        .driver = SPN_CC_DRIVER_GCC,
      },
    },
  },
  {
    .name = "validate_lib_kind_unknown",
    .manifest = "validate_lib_kind_unknown",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].kinds[1]" }
    }
  },
  {
    .name = "validate_lib_source_missing",
    .manifest = "validate_lib_source_missing",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "lib[0].source" }
    }
  },
  {
    .name = "validate_link_inputs_on_static_lib",
    .manifest = "validate_link_inputs_on_static_lib",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].link_flags" },
      { SPN_ERR_CODEGEN_INVALID, "lib[0].linker_script" },
    }
  },
  {
    .name = "validate_link_on_bin",
    .manifest = "validate_link_on_bin",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "bin[0].link" }
    }
  },
  {
    .name = "validate_link_on_tool",
    .manifest = "validate_link_on_tool",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "tool[0].link" }
    }
  },
  {
    .name = "validate_link_on_test",
    .manifest = "validate_link_on_test",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "test[0].link" }
    }
  },
  {
    .name = "validate_when_on_lib",
    .manifest = "validate_when_on_lib",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].when" }
    }
  },
  {
    .name = "validate_target_when",
    .manifest = "validate_target_when",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "bin[0].when.os" }
    }
  },
  {
    .name = "validate_shared_with_source",
    .manifest = "validate_shared_with_source",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].source" }
    }
  },
  {
    .name = "validate_shared_with_kinds",
    .manifest = "validate_shared_with_kinds",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].kinds" }
    }
  },
  {
    .name = "validate_link_inputs_on_shared_file_lib",
    .manifest = "validate_link_inputs_on_shared_file_lib",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].link_flags" },
      { SPN_ERR_CODEGEN_INVALID, "lib[0].linker_script" },
    }
  },
  {
    .name = "validate_shared_on_bin",
    .manifest = "validate_shared_on_bin",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "bin[0].shared" }
    }
  },
  {
    .name = "validate_shared_glob",
    .manifest = "validate_shared_glob",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].shared[0].path" },
      { SPN_ERR_CODEGEN_INVALID, "lib[0].shared[1].stub" },
    }
  },
  {
    .name = "validate_shared_without_file",
    .manifest = "validate_shared_without_file",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "lib[0].shared[0].path", "stub" }
    }
  },
  {
    .name = "validate_shared_stub_escapes",
    .manifest = "validate_shared_stub_escapes",
    .issues = {
      { SPN_ERR_CODEGEN_PATH, "lib[0].shared[0].stub" }
    }
  },
  {
    .name = "validate_shared_tree_invalid",
    .manifest = "validate_shared_tree_invalid",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].shared[0].tree" }
    }
  },
  {
    .name = "validate_toolchain_incomplete",
    .manifest = "toolchain_incomplete",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "compiler" }
    }
  },
  {
    .name = "validate_toolchain_name_auto",
    .manifest = "toolchain_name_auto",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "name" }
    }
  },
  {
    .name = "validate_toolchain_target_abi",
    .manifest = "toolchain_target_abi",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "target[0].abi" }
    }
  },
  {
    .name = "validate_toolchain_target_os",
    .manifest = "toolchain_target_os",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "target[0].os" }
    }
  },
  {
    .name = "validate_toolchain_target_foreign_arch",
    .manifest = "toolchain_target_arch",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "target[0].arch" }
    }
  },
  {
    .name = "validate_toolchain_target_beyond_driver",
    .manifest = "toolchain_target_driver",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "target[0]" }
    }
  },
  {
    .name = "validate_toolchain_linker_rejected",
    .manifest = "toolchain_linker_rejected",
    .issues = {
      { SPN_ERR_CODEGEN_LINKER, "linker" },
    }
  },
  {
    .name = "validate_toolchain_without_driver_skips_targets",
    .manifest = "toolchain_no_driver",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "driver" }
    }
  },
  {
    .name = "toolchain_linker_lld",
    .manifest = "toolchain_linkers",
    .toolchains = {
      {
        .name = "llvm",
        .compiler = { .name = "clang" },
        .archiver = { .name = "llvm-ar" },
        .driver = SPN_CC_DRIVER_CLANG,
        .lld = true,
        .targets = {
          { SPN_ARCH_X64, SPN_OS_LINUX, SPN_ABI_GNU },
          { .triple = { SPN_ARCH_X64, SPN_OS_WINDOWS, SPN_ABI_GNU } },
          { .triple = { SPN_ARCH_X64, SPN_OS_WINDOWS, SPN_ABI_MSVC }, .source = SPN_SDK_SOURCE_INSTALL },
          { SPN_ARCH_ARM64, SPN_OS_MACOS, SPN_ABI_APPLE },
          { .triple = { SPN_ARCH_WASM32, SPN_OS_WASI, SPN_ABI_MUSL } },
        },
      },
    },
  },
  {
    .name = "toolchain_link_args",
    .manifest = "toolchain_link_args",
    .toolchains = {
      {
        .name = "custom",
        .compiler = { .name = "gcc" },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_GCC,
        .link_args = { "-fuse-ld=mold", "-A" },
      },
    },
  },
  {
    .name = "toolchain_program_project",
    .manifest = "toolchain_program_project",
    .toolchains = {
      {
        .name = "T",
        .compiler = { .path = "T/cc", .root = SPN_PATH_ROOT_PROJECT },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_GCC,
      },
    },
  },
  {
    .name = "toolchain_program_artifact",
    .manifest = "toolchain_program_artifact",
    .toolchains = {
      {
        .name = "T",
        .compiler = { .name = "bin/cc" },
        .archiver = { .name = "bin/ar" },
        .driver = SPN_CC_DRIVER_GCC,
        .url = "https://tc",
        .sha256 = "deadbeef",
      },
    },
  },
  {
    .name = "toolchain_sdk",
    .manifest = "toolchain_sdk",
    .toolchains = {
      {
        .name = "L",
        .compiler = { .name = "cc" },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_GCC,
        .targets = { { .triple = { SPN_ARCH_ARM64, SPN_OS_LINUX, SPN_ABI_GNU }, .source = SPN_SDK_SOURCE_PATH, .sdk = { .path = "S", .root = SPN_PATH_ROOT_PROJECT } } },
      },
      {
        .name = "D",
        .compiler = { .name = "cc" },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_CLANG,
        .url = "https://tc",
        .sha256 = "deadbeef",
        .targets = {
          { .triple = { SPN_ARCH_ARM64, SPN_OS_LINUX, SPN_ABI_GNU }, .source = SPN_SDK_SOURCE_PATH, .sdk = { "S" } },
          { .triple = { SPN_ARCH_X64, SPN_OS_WINDOWS, SPN_ABI_MSVC }, .source = SPN_SDK_SOURCE_PATH, .sdk = { "X" } },
        },
      },
    },
  },
  {
    .name = "toolchain_sdk_on_elf",
    .manifest = "toolchain_sdk_elf",
    .toolchains = {
      {
        .name = "T",
        .compiler = { .name = "clang" },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_CLANG,
        .targets = { { .triple = { SPN_ARCH_X64, SPN_OS_FREESTANDING, SPN_ABI_ELF }, .source = SPN_SDK_SOURCE_PATH, .sdk = { .path = "/S" } } },
      },
    },
  },
  {
    .name = "toolchain_target_caps",
    .manifest = "toolchain_caps",
    .toolchains = {
      {
        .name = "T",
        .compiler = { .name = "clang" },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_CLANG,
        .targets = {
          { .triple = { SPN_ARCH_X64, SPN_OS_LINUX, SPN_ABI_GNU }, .sanitizers.supported = SPN_SANITIZER_ADDRESS | SPN_SANITIZER_UNDEFINED },
          { .triple = { SPN_ARCH_WASM32, SPN_OS_WASI, SPN_ABI_MUSL } },
        },
      },
    },
  },
  {
    .name = "toolchain_target_sanitizer_files",
    .manifest = "toolchain_sanitizer_files",
    .toolchains = {
      {
        .name = "T",
        .compiler = { .name = "clang" },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_CLANG,
        .targets = {
          {
            .triple = { SPN_ARCH_X64, SPN_OS_LINUX, SPN_ABI_GNU },
            .sanitizers = {
              .supported = SPN_SANITIZER_ADDRESS | SPN_SANITIZER_THREAD | SPN_SANITIZER_UNDEFINED | SPN_SANITIZER_MEMORY | SPN_SANITIZER_LEAK,
              .files = {
                { SPN_SANITIZER_ADDRESS,   { { .path = "/A" }, { .path = "/B" } } },
                { SPN_SANITIZER_THREAD,    { { .path = "/C" } } },
                { SPN_SANITIZER_UNDEFINED, { { .path = "/D" } } },
                { SPN_SANITIZER_MEMORY,    { { .path = "/E" } } },
                { SPN_SANITIZER_LEAK,      { { .path = "/F" } } },
              },
            },
          },
        },
      },
    },
  },
  {
    .name = "toolchain_target_runtime",
    .manifest = "toolchain_runtime",
    .toolchains = {
      {
        .name = "T",
        .compiler = { .name = "cc" },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_GCC,
        .targets = {
          {
            .triple = { SPN_ARCH_X64, SPN_OS_WINDOWS, SPN_ABI_GNU },
            .runtime = {
              .supported = si_runtime_bit(SPN_RUNTIME_STATIC) | si_runtime_bit(SPN_RUNTIME_SHARED),
              .c = { { .path = "/A" } },
              .cxx = { { .path = "/B" }, { .path = "/C" } },
            },
          },
        },
      },
    },
  },
  {
    .name = "toolchain_target_runtime_floor",
    .manifest = "toolchain_runtime_floor",
    .toolchains = {
      {
        .name = "T",
        .compiler = { .name = "clang" },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_CLANG,
        .targets = {
          { .triple = { SPN_ARCH_X64, SPN_OS_LINUX, SPN_ABI_GNU }, .runtime.supported = si_runtime_bit(SPN_RUNTIME_STATIC) },
          { .triple = { SPN_ARCH_ARM64, SPN_OS_MACOS, SPN_ABI_APPLE }, .runtime.supported = si_runtime_bit(SPN_RUNTIME_SHARED) },
        },
      },
    },
  },
  {
    .name = "toolchain_target_runtime_zig_is_static_off_msvc",
    .manifest = "toolchain_runtime_zig",
    .toolchains = {
      {
        .name = "T",
        .compiler = { .name = "zig" },
        .archiver = { .name = "zig" },
        .args = { "cc" },
        .driver = SPN_CC_DRIVER_ZIG,
        .targets = {
          { .triple = { SPN_ARCH_ARM64, SPN_OS_MACOS, SPN_ABI_APPLE }, .runtime.supported = si_runtime_bit(SPN_RUNTIME_STATIC) },
          { .triple = { SPN_ARCH_X64, SPN_OS_WINDOWS, SPN_ABI_MSVC }, .source = SPN_SDK_SOURCE_INSTALL, .runtime.supported = si_runtime_bit(SPN_RUNTIME_STATIC) },
          { .triple = { SPN_ARCH_ARM64, SPN_OS_WINDOWS, SPN_ABI_MSVC }, .source = SPN_SDK_SOURCE_INSTALL, .runtime.supported = si_runtime_bit(SPN_RUNTIME_STATIC) | si_runtime_bit(SPN_RUNTIME_SHARED) },
        },
      },
    },
  },
  {
    .name = "toolchain_target_runtime_files_on_the_shared_floor",
    .manifest = "toolchain_runtime_macos_files",
    .toolchains = {
      {
        .name = "T",
        .compiler = { .name = "clang" },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_CLANG,
        .targets = { { .triple = { SPN_ARCH_ARM64, SPN_OS_MACOS, SPN_ABI_APPLE }, .runtime.c = { { .path = "/A" } } } },
      },
    },
  },
  {
    .name = "toolchain_sdk_absent_off_host",
    .manifest = "toolchain_sdk_absent",
    .toolchains = {
      {
        .name = "T",
        .compiler = { .name = "clang" },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_CLANG,
        .targets = { { .triple = { SPN_ARCH_X64, SPN_OS_WINDOWS, SPN_ABI_GNU } } },
      },
    },
  },
  {
    .name = "toolchain_without_target_is_host",
    .manifest = "toolchain_no_target",
    .toolchains = {
      {
        .name = "T",
        .compiler = { .name = "clang" },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_CLANG,
        .host_row = true,
      },
    },
  },
  {
    .name = "toolchain_host_beside_a_list",
    .manifest = "toolchain_host",
    .toolchains = {
      {
        .name = "T",
        .compiler = { .name = "clang" },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_CLANG,
        .host_row = true,
        .targets = { { .triple = { SPN_ARCH_X64, SPN_OS_FREESTANDING, SPN_ABI_BARE } } },
      },
    },
  },
  {
    .name = "validate_toolchain_host_with_fields",
    .manifest = "toolchain_host_fields",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "target[0].kind" }
    },
  },
  {
    .name = "validate_toolchain_row_kind_unknown",
    .manifest = "toolchain_kind_unknown",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "target[0].kind" }
    },
  },
  {
    .name = "validate_toolchain_target_duplicate",
    .manifest = "toolchain_target_duplicate",
    .issues = {
      { SPN_ERR_CODEGEN_DUPLICATE_KEY, "target[1]" },
    },
  },
  {
    .name = "validate_toolchain_bare_reports_every_field",
    .manifest = "toolchain_bare_fields",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "target[0].sanitizers" },
      { SPN_ERR_CODEGEN_INVALID, "target[0].sdk" },
    },
  },
  {
    .name = "validate_toolchain_host_with_tables",
    .manifest = "toolchain_host_tables",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "target[0].kind" }
    },
  },
  {
    .name = "validate_toolchain_runtime_files_without_shared",
    .manifest = "toolchain_runtime_static_files",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "target[0].runtime.c" },
      { SPN_ERR_CODEGEN_INVALID, "target[0].runtime.cxx" },
    },
  },
  {
    .name = "validate_toolchain_shared_runtime_without_files",
    .manifest = "toolchain_runtime_shared_no_files",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "target[0].runtime.c", "cxx" },
      { SPN_ERR_CODEGEN_MISSING_KEY, "target[1].runtime.c", "cxx" },
    },
  },
  {
    .name = "validate_toolchain_detected_with_files",
    .manifest = "toolchain_detected_files",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "target[0].sanitizers.address" },
      { SPN_ERR_CODEGEN_INVALID, "target[0].runtime.c" },
      { SPN_ERR_CODEGEN_INVALID, "target[0].runtime.cxx" },
    },
  },
  {
    .name = "validate_toolchain_zig_runtime_shared_off_msvc",
    .manifest = "toolchain_runtime_zig_shared",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "target[0].runtime.supported" },
      { SPN_ERR_CODEGEN_INVALID, "target[2].runtime.supported" },
    },
  },
  {
    .name = "validate_toolchain_runtime_file_malformed",
    .manifest = "toolchain_runtime_malformed",
    .issues = {
      { SPN_ERR_CODEGEN_PATH, "target[0].runtime.cxx[1]" }
    },
  },
  {
    .name = "validate_toolchain_sanitizer_key_unsupported",
    .manifest = "toolchain_sanitizer_unsupported",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "target[0].sanitizers.address" }
    },
  },
  {
    .name = "validate_toolchain_sanitizers_list",
    .manifest = "toolchain_sanitizers_list",
    .issues = {
      { SPN_ERR_CODEGEN_EXPECTED_OBJECT, "toolchain[0].target[0].sanitizers" }
    },
  },
  {
    .name = "validate_toolchain_sdk_malformed",
    .manifest = "toolchain_sdk_malformed",
    .issues = {
      { SPN_ERR_CODEGEN_PATH, "target[0].sdk" }
    },
  },
  {
    .name = "validate_toolchain_program_malformed",
    .manifest = "toolchain_program_malformed",
    .issues = {
      { SPN_ERR_CODEGEN_PATH, "compiler" }
    },
  },
  {
    .name = "validate_toolchain_url_without_sha",
    .manifest = "toolchain_no_sha",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "host.x86_64-linux.sha256" }
    }
  },
  {
    .name = "validate_toolchain_sha_without_url",
    .manifest = "toolchain_sha_without_url",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "host.x86_64-linux.url" }
    }
  },
  {
    .name = "validate_toolchain_host_invalid",
    .manifest = "toolchain_host_invalid",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "host.x86-linux" }
    }
  },
  {
    .name = "validate_toolchain_host_requires_os",
    .manifest = "toolchain_host_no_os",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "host.x86_64" }
    }
  },
  {
    .name = "validate_toolchain_host_mixed",
    .manifest = "toolchain_host_mixed",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "host.aarch64-macos.url" }
    }
  },
  {
    .name = "validate_toolchain_target_foreign_abi",
    .manifest = "toolchain_target_foreign_abi",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "target[0].abi" }
    }
  },
  {
    .name = "toolchain_host_restriction",
    .manifest = "toolchain_host_pin",
    .toolchains = {
      {
        .name = "pin",
        .compiler = { .name = "cc" },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_GCC,
        .hosts = { { SPN_ARCH_X64, SPN_OS_LINUX } },
      },
    },
  },
  {
    .name = "validate_duplicate_name",
    .manifest = "validate_duplicate_name",
    .exes = { { .name = "t" } },
    .tools = { { .name = "t" } },
    .issues = {
      { SPN_ERR_CODEGEN_DUPLICATE_KEY, "tool[0]" }
    }
  },
  {
    .name = "validate_reserved_name",
    .manifest = "validate_reserved_name",
    .exes = { { .name = "test" } },
    .tools = { { .name = "store" } },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "bin[0].name" },
      { SPN_ERR_CODEGEN_INVALID, "tool[0].name" },
    }
  },
  {
    .name = "validate_upstream_url_only",
    .manifest = "validate_upstream_url_only",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "package.upstream.commit" }
    }
  },
  {
    .name = "validate_upstream_commit_only",
    .manifest = "validate_upstream_commit_only",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "package.upstream.url" }
    }
  },
  {
    .name = "validate_upstream_url_unnamed",
    .manifest = "validate_upstream_url_unnamed",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "package.upstream.url" }
    }
  },
  {
    .name = "target_tree",
    .manifest = "target_tree",
    .libs = {
      {
        .name = "t",
        .linkages = { .static_lib = true, .shared = true },
        .source = { { "a.c" }, { "b.c", .tree = SPN_TREE_MANIFEST }, { "c.c", .tree = SPN_TREE_SOURCE } },
        .publish = { { "a.h", "" }, { "b.h", "", .tree = SPN_TREE_MANIFEST }, { "c.h", "", .tree = SPN_TREE_SOURCE } },
        .include = { { "inc", .tree = SPN_TREE_MANIFEST } },
        .linker_script = { { "a.ld", .tree = SPN_TREE_MANIFEST } },
      }
    }
  },
  {
    .name = "target_embed",
    .manifest = "target_embed",
    .exes = {
      {
        .name = "t",
        .embed = {
          { "a.txt", .dest = "a.txt" },
          { "b.txt", .dest = "c/b.txt", .tree = SPN_TREE_MANIFEST, .data_type = "u8", .size_type = "u64", .when = "os = \"linux\"" },
          { "d/**", .dest = "e", .kind = SPN_SOURCE_GLOB },
          { "f/*.txt", .dest = "f", .kind = SPN_SOURCE_GLOB },
          { "*.bin", .dest = "", .kind = SPN_SOURCE_GLOB },
        },
      }
    }
  },
  {
    .name = "validate_tree_invalid",
    .manifest = "validate_tree_invalid",
    .include = { { "inc" } },
    .build_source = { { "b.c" } },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "package.include[0].tree" },
      { SPN_ERR_CODEGEN_INVALID, "package.build.source[0].tree" },
      { SPN_ERR_CODEGEN_INVALID, "package.configure.include[0].tree" },
      { SPN_ERR_CODEGEN_INVALID, "lib[0].source[0].tree" },
      { SPN_ERR_CODEGEN_INVALID, "lib[0].linker_script[0].tree" },
      { SPN_ERR_CODEGEN_INVALID, "lib[0].embed[0].tree" },
    }
  },
  {
    .name = "node",
    .manifest = "node",
    .include = { { "I", .node = "N" } },
    .publish.entries = {
      { "H.h", "", .node = "N" },
      { "S/*", "", .node = "M", .root = SPN_PUBLISH_ROOT_SHARE, .kind = SPN_SOURCE_GLOB },
    },
    .exes = {
      {
        .name = "B",
        .source = { { "C.c", .node = "N" }, { "G/*.c", .node = "N", .kind = SPN_SOURCE_GLOB } },
        .include = { { "I", .node = "N" }, { "", .node = "M" } },
        .embed = {
          { "E.txt", .dest = "E.txt", .node = "N" },
          { "D/**", .dest = "D", .node = "M", .kind = SPN_SOURCE_GLOB },
        },
      }
    }
  },
  {
    .name = "validate_node_unsupported",
    .manifest = "validate_node_unsupported",
    .build_source = { { "C.c", .node = "N" } },
    .build_include = { { "I", .node = "N" } },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].linker_script[0].node" },
      { SPN_ERR_CODEGEN_INVALID, "package.build.source[0].node" },
      { SPN_ERR_CODEGEN_INVALID, "package.build.include[0].node" },
      { SPN_ERR_CODEGEN_INVALID, "package.configure.source[0].node" },
      { SPN_ERR_CODEGEN_INVALID, "package.configure.include[0].node" },
    }
  },
  {
    .name = "validate_node_tree",
    .manifest = "validate_node_tree",
    .include = { { "I", .node = "N" } },
    .publish.entries = { { "H.h", "", .node = "N" } },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "bin[0].source[0].tree" },
      { SPN_ERR_CODEGEN_INVALID, "bin[0].include[0].tree" },
      { SPN_ERR_CODEGEN_INVALID, "bin[0].embed[0].tree" },
      { SPN_ERR_CODEGEN_INVALID, "bin[0].publish.share[0].tree" },
      { SPN_ERR_CODEGEN_INVALID, "package.include[0].tree" },
      { SPN_ERR_CODEGEN_INVALID, "package.publish.include[0].tree" },
    }
  },
  {
    .name = "validate_node_tag",
    .manifest = "validate_node_tag",
    .include = { { "I", .node = "." } },
    .publish.entries = { { "H.h", "", .node = "." } },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "bin[0].source[0].node" },
      { SPN_ERR_CODEGEN_INVALID, "bin[0].include[0].node" },
      { SPN_ERR_CODEGEN_INVALID, "bin[0].embed[0].node" },
      { SPN_ERR_CODEGEN_INVALID, "bin[0].publish.share[0].node" },
      { SPN_ERR_CODEGEN_INVALID, "package.include[0].node" },
      { SPN_ERR_CODEGEN_INVALID, "package.publish.include[0].node" },
    }
  },
  {
    .name = "script_tree",
    .manifest = "script_tree",
    .build_source = { { "b.c", .tree = SPN_TREE_MANIFEST }, { "c.c", .when = "os = \"linux\"" } },
    .build_include = { { "inc", .tree = SPN_TREE_MANIFEST } },
  },
  {
    .name = "validate_metaprogram_when_option",
    .manifest = "validate_metaprogram_when_option",
    .build_source = { { "b.c", .when = "tls = true" } },
    .options = {
      {
        .name = "tls",
        .type = SPN_OPTION_TYPE_BOOL,
      },
    },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "package.build.source[0].when.tls" },
    }
  },
  {
    .name = "metaprogram_values_gated",
    .manifest = "metaprogram_values_gated",
    .build_source = { { "b.c" } },
    .build_define = { { "A" }, { "B", "os = \"windows\"" } },
    .build_flags = { { "-g", "mode = \"debug\"" } },
  },
  {
    .name = "validate_metaprogram_value_when_option",
    .manifest = "validate_metaprogram_value_when_option",
    .build_source = { { "b.c" } },
    .build_define = { { "A", "tls = true" } },
    .build_flags = { { "-g", "tls = true" } },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "package.build.define[0].when.tls" },
      { SPN_ERR_CODEGEN_INVALID, "package.build.flags[0].when.tls" },
    }
  },
  {
    .name = "package",
    .manifest = "package",
    .pkg_name = "p",
    .url = "u",
    .repo = "r",
    .author = "a",
    .maintainer = "m",
    .version = { 1, 2, 3 },
    .commit = "abc",
    .include = { { "inc" } },
    .define = { { "SPUM" } },
    .system_deps = { { "z" } },
  },
  {
    .name = "upstream_url_verbatim",
    .manifest = "upstream_url",
    .url = "git@github.com:A/B.git",
  },
  {
    .name = "package_include_tree",
    .manifest = "package_include_tree",
    .include = { { "inc", .tree = SPN_TREE_MANIFEST }, { "src" }, { "gen", .when = "os = \"linux\"" } },
  },
  {
    .name = "include_root",
    .manifest = "include_root",
    .include = { { "" } },
    .build_source = { { "b.c" } },
    .build_include = { { "" } },
    .exes = {
      { .name = "t", .include = { { "" }, { "", .tree = SPN_TREE_MANIFEST } } }
    },
  },
  {
    .name = "toolchain_inline",
    .manifest = "toolchain_inline",
    .toolchains = {
      {
        .name = "zig",
        .url = "https://tc",
        .sha256 = "deadbeef",
        .mirrors = "https://mirrors",
        .compiler = { .name = "zig" },
        .args = { "cc", "-target", "x86_64-linux-gnu" },
        .archiver = { .name = "ar" },
        .driver = SPN_CC_DRIVER_CLANG,
        .lld = true,
        .targets = { { SPN_ARCH_ARM64, SPN_OS_MACOS, SPN_ABI_APPLE } },
      },
    },
  },
  {
    .name = "profile",
    .manifest = "profiles",
    .profiles = {
      {
        .name = "release",
        .toolchain = { { "zig" } },
        .standard = { { "c99" } },
        .mode = { { "release" } },
        .opt = { { "3" } },
        .strip = { { "symbols" } },
        .sanitizers = SPN_SANITIZER_ADDRESS | SPN_SANITIZER_UNDEFINED,
        .sanitizers_set = true,
        .emit = { .shared = true, .static_lib = true },
        .emit_set = true,
        .static_deps = true,
        .static_deps_set = true,
        .os = SPN_OS_LINUX,
        .arch = SPN_ARCH_X64,
        .abi = { { "gnu" } },
      },
      {
        .name = "clean",
        .sanitizers_set = true,
        .emit_set = true,
        .static_deps_set = true,
      },
    },
  },
  {
    .name = "profile_gated",
    .manifest = "profile_gated",
    .profiles = {
      {
        .name = "default",
        .toolchain = { { "clang", "os = \"macos\"" } },
        .mode = { { "debug" } },
        .abi = {
          { "gnu", "os = \"linux\"" },
          { "msvc", "os = \"windows\", arch != \"aarch64\"" },
          { "musl" },
        },
      },
    },
  },
  {
    .name = "profile_msvc",
    .manifest = "profile_msvc",
    .profiles = {
      { .name = "A", .msvc = { .toolset = "v142", .sdk = "10.0.22621" } },
    },
  },
  {
    .name = "validate_profile_msvc_toolset",
    .manifest = "validate_profile_msvc_toolset",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "profile[0].msvc.toolset" },
    },
  },
  {
    .name = "validate_profile_msvc_sdk",
    .manifest = "validate_profile_msvc_sdk",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "profile[0].msvc.sdk" },
    },
  },
  {
    .name = "validate_profile_candidate_value",
    .manifest = "validate_profile_candidate_value",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "profile[0].runtime[0].value" },
      { SPN_ERR_CODEGEN_INVALID, "profile[0].runtime[1].value" },
      { SPN_ERR_CODEGEN_INVALID, "profile[0].libc[0].value" },
      { SPN_ERR_CODEGEN_INVALID, "profile[0].standard[0].value" },
      { SPN_ERR_CODEGEN_INVALID, "profile[0].mode[0].value" },
      { SPN_ERR_CODEGEN_INVALID, "profile[0].opt[0].value" },
      { SPN_ERR_CODEGEN_INVALID, "profile[0].strip[0].value" },
      { SPN_ERR_CODEGEN_INVALID, "profile[0].abi[0].value" },
    },
  },
  {
    .name = "validate_profile_candidate_unreachable",
    .manifest = "validate_profile_candidate_unreachable",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "profile[0].toolchain[0].when" },
      { SPN_ERR_CODEGEN_MISSING_KEY, "profile[0].abi[0].when" },
    },
  },
  {
    .name = "validate_profile_gated_when_key",
    .manifest = "validate_profile_gated_when_key",
    .options = {
      { .name = "tls", .type = SPN_OPTION_TYPE_BOOL },
    },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "profile[0].toolchain[0].when.tls" },
      { SPN_ERR_CODEGEN_INVALID, "profile[0].abi[0].when.abi" },
    },
  },
  {
    .name = "validate_profile_gated_when_value",
    .manifest = "validate_profile_gated_when_value",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "profile[0].opt[0].when.arch" },
      { SPN_ERR_CODEGEN_INVALID, "profile[0].abi[0].when.os" },
    },
  },
  {
    .name = "validate_profile_platform",
    .manifest = "validate_profile_platform",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "profile.a.os" },
      { SPN_ERR_CODEGEN_INVALID, "profile.a.arch" },
    },
  },
  {
    .name = "index",
    .manifest = "indexes",
    .indexes = {
      {
        .name = "main",
        .url = "https://x",
        .protocol = SPN_INDEX_PROTOCOL_HTTP,
        .kind = SPN_INDEX_KIND_WORKSPACE,
      },
      {
        .name = "mirror",
        .url = "https://y",
        .kind = SPN_INDEX_KIND_WORKSPACE,
      },
      {
        .name = "local",
        .path = "index",
        .protocol = SPN_INDEX_PROTOCOL_DIR,
        .kind = SPN_INDEX_KIND_WORKSPACE,
      },
    },
  },
  {
    .name = "validate_index_url_unnamed",
    .manifest = "index_url_unnamed",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "index[0].url" },
      { SPN_ERR_CODEGEN_INVALID, "index[1].url" },
    }
  },
  {
    .name = "validate_index_sources",
    .manifest = "index_sources",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "index[4].protocol" },
      { SPN_ERR_CODEGEN_INVALID, "index[0].url" },
      { SPN_ERR_CODEGEN_MISSING_KEY, "index[1].url" },
      { SPN_ERR_CODEGEN_INVALID, "index[2].path" },
      { SPN_ERR_CODEGEN_MISSING_KEY, "index[2].url" },
      { SPN_ERR_CODEGEN_INVALID, "index[3].url" },
      { SPN_ERR_CODEGEN_INVALID, "index[3].rev" },
      { SPN_ERR_CODEGEN_MISSING_KEY, "index[3].path" },
    }
  },
  {
    .name = "validate_package_bad_version",
    .manifest = "package_bad_version",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "package.version" }
    }
  },
  {
    .name = "profile_deps",
    .manifest = "profile_deps",
    .profiles = {
      { .name = "default", .deps = { { .key = "foo", .kind = SPN_LIB_KIND_STATIC } } },
    },
  },
  {
    .name = "when_dep",
    .manifest = "when_dep",
    .deps = {
      { .name = "openssl", .source = SPN_PKG_SOURCE_INDEX, .when = "tls = \"openssl\"" },
      { .name = "zstd", .source = SPN_PKG_SOURCE_INDEX, .when = "zstd = true, os != \"wasi\"" },
    },
  },
  {
    .name = "when_new_facts",
    .manifest = "when_new_facts",
    .deps = {
      { .name = "fast", .source = SPN_PKG_SOURCE_INDEX, .when = "opt = \"3\"" },
      { .name = "asan", .source = SPN_PKG_SOURCE_INDEX, .when = "sanitize_address = true" },
      { .name = "tidy", .source = SPN_PKG_SOURCE_INDEX, .when = "driver = \"clang\"" },
      { .name = "icf", .source = SPN_PKG_SOURCE_INDEX, .when = "linker = \"lld\"" },
    },
  },
  {
    .name = "validate_when_bad_new_facts",
    .manifest = "validate_when_bad_new_facts",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "deps.package[0].when.opt" },
      { SPN_ERR_CODEGEN_INVALID, "deps.package[1].when.sanitize_address" },
      { SPN_ERR_CODEGEN_INVALID, "deps.package[2].when.driver" },
      { SPN_ERR_CODEGEN_INVALID, "deps.package[3].when.linker" },
    },
  },
  {
    .name = "validate_profile_sanitize_conflict",
    .manifest = "validate_profile_sanitize_conflict",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "profile[0].sanitize" },
    },
  },
  {
    .name = "validate_profile_bad_sanitizer",
    .manifest = "validate_profile_bad_sanitizer",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "profile.dev.sanitize[0]" },
    },
  },
  {
    .name = "validate_profile_bad_emit",
    .manifest = "validate_profile_bad_emit",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "profile.dev.emit[0]" },
    },
  },
  {
    .name = "options",
    .manifest = "options",
    .options = {
      {
        .name = "tls",
        .type = SPN_OPTION_TYPE_ENUM,
        .values = { "schannel", "openssl", "off" },
        .defaults = {
          { .when = "os = \"windows\"", .value = "\"schannel\"" },
          { .when = "os != \"wasi\"", .value = "\"openssl\"" },
          { .value = "\"off\"" },
        },
      },
      {
        .name = "zstd",
        .type = SPN_OPTION_TYPE_BOOL,
        .defaults = {
          { .value = "false" },
        },
      },
    },
  },
  {
    .name = "target_when_gated",
    .manifest = "target_when",
    .libs = {
      {
        .name = "t",
        .linkages = { .static_lib = true, .shared = true },
        .source = { { "a.c" }, { "b.c", "os = \"linux\"" } },
        .define = { { "X" }, { "Y", "os = \"windows\"" } },
        .flags = { { "-g", "mode = \"debug\"" } },
        .link_flags = { { "-A", "os = \"linux\"" } },
        .linker_script = { { "a.ld", "arch = \"x86_64\"" } },
        .system_deps = { { "ws2_32", "os = \"windows\"" } },
        .host_deps = { { "A", "os = \"linux\"" } },
      },
    },
  },
  {
    .name = "option_extras",
    .manifest = "option_extras",
    .options = {
      {
        .name = "audio",
        .type = SPN_OPTION_TYPE_BOOL,
        .additive = true,
        .public = true,
        .define = "HAS_AUDIO",
        .defaults = { { .value = "false" } },
      },
    },
    .deps = {
      { .name = "codec", .source = SPN_PKG_SOURCE_INDEX, .options = "audio = true, backend != \"vk\"" },
    },
    .profiles = {
      {
        .name = "full",
        .options = "audio = true",
        .deps = { { .key = "codec", .options = "audio = true", .defaults_declined = true } },
      },
    },
  },
  {
    .name = "package_system_deps_gated",
    .manifest = "package_system_deps_gated",
    .system_deps = { { "m" }, { "ws2_32", "os = \"windows\"" } },
  },
  {
    .name = "package_host_deps_gated",
    .manifest = "package_host_deps_gated",
    .host_deps = { { "A" }, { "B", "os = \"linux\"" } },
  },
  {
    .name = "validate_host_deps_when_unknown_key",
    .manifest = "validate_host_deps_when_unknown_key",
    .host_deps = { { "A", "simd = \"avx2\"" } },
    .libs = {
      {
        .name = "t",
        .linkages = { .static_lib = true },
        .source = { { "a.c" } },
        .host_deps = { { "B", "simd = \"avx2\"" } },
      },
    },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].host_deps[0].when.simd" },
      { SPN_ERR_CODEGEN_INVALID, "package.host_deps[0].when.simd" },
    },
  },
  {
    .name = "validate_host_deps_framework",
    .manifest = "validate_host_deps_framework",
    .issues = {
      { SPN_ERR_CODEGEN_UNKNOWN_KEY, "lib[0].host_deps[0]" },
      { SPN_ERR_CODEGEN_MISSING_KEY, "lib[0].host_deps[0].lib" },
    },
  },
  {
    .name = "package_define_gated",
    .manifest = "package_define_gated",
    .define = { { "A" }, { "B", "os = \"windows\"" } },
  },
  {
    .name = "frameworks_gated",
    .manifest = "frameworks_gated",
    .frameworks = { { "Cocoa" }, { "GSS", "negotiate = true" } },
    .libs = {
      {
        .name = "t",
        .linkages = { .static_lib = true },
        .source = { { "a.c" } },
        .frameworks = { { "Metal" }, { "IOKit", "os = \"macos\"" } },
      },
    },
  },
  {
    .name = "validate_frameworks_when_unknown_key",
    .manifest = "validate_frameworks_when_unknown_key",
    .frameworks = { { "GSS", "simd = \"avx2\"" } },
    .libs = {
      {
        .name = "t",
        .linkages = { .static_lib = true },
        .source = { { "a.c" } },
        .frameworks = { { "Metal", "simd = \"avx2\"" } },
      },
    },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].system_deps[0].when.simd" },
      { SPN_ERR_CODEGEN_INVALID, "package.system_deps[0].when.simd" },
    },
  },
  {
    .name = "system_deps_framework",
    .manifest = "system_deps_framework",
    .system_deps = { { "A" } },
    .frameworks = { { "B" } },
  },
  {
    .name = "target_system_deps",
    .manifest = "target_system_deps",
    .libs = {
      {
        .name = "t",
        .linkages = { .static_lib = true },
        .source = { { "a.c" } },
        .system_deps = { { "A" }, { "B" } },
      },
    },
  },
  {
    .name = "validate_system_deps_both",
    .manifest = "validate_system_deps_both",
    .system_deps = { { "A" } },
    .frameworks = { { "B" } },
    .publish = {
      .system_deps = { { "A" } },
      .frameworks = { { "B" } },
    },
    .libs = {
      {
        .name = "t",
        .linkages = { .static_lib = true },
        .source = { { "a.c" } },
        .system_deps = { { "A" } },
        .frameworks = { { "B" } },
      },
    },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].system_deps[0].framework" },
      { SPN_ERR_CODEGEN_INVALID, "package.system_deps[0].framework" },
      { SPN_ERR_CODEGEN_INVALID, "package.publish.system_deps[0].framework" },
    },
  },
  {
    .name = "validate_system_deps_neither",
    .manifest = "validate_system_deps_neither",
    .libs = {
      {
        .name = "t",
        .linkages = { .static_lib = true },
        .source = { { "a.c" } },
      },
    },
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "lib[0].system_deps[0].lib", "framework" },
      { SPN_ERR_CODEGEN_MISSING_KEY, "package.system_deps[0].lib", "framework" },
      { SPN_ERR_CODEGEN_MISSING_KEY, "package.publish.system_deps[0].lib", "framework" },
    },
  },
  {
    .name = "publish_gated",
    .manifest = "publish_gated",
    .publish.entries = {
      { "a.h", "" },
      { "b.h", "b", "os = \"windows\"" },
    },
  },
  {
    .name = "publish_glob_dest",
    .manifest = "publish_glob_dest",
    .publish.entries = { { "sub/*.h", "s", .kind = SPN_SOURCE_GLOB } },
  },
  {
    .name = "publish_manifest_tree",
    .manifest = "publish_manifest_tree",
    .publish.entries = { { "gen/a.h", "", .tree = SPN_TREE_MANIFEST } },
  },
  {
    .name = "publish_roots",
    .manifest = "publish_roots",
    .publish.entries = {
      { "a.h", "" },
      { "data/*", "d", .root = SPN_PUBLISH_ROOT_SHARE, .kind = SPN_SOURCE_GLOB },
    },
  },
  {
    .name = "publish_system_deps",
    .manifest = "publish_system_deps",
    .publish = {
      .system_deps = { { "A" } },
      .frameworks = { { "B" } },
    },
  },
  {
    .name = "publish_define",
    .manifest = "publish_define",
    .publish.define = { { "A" }, { "B", "os = \"windows\"" } },
  },
  {
    .name = "validate_target_publish_package_keys",
    .manifest = "validate_target_publish_package_keys",
    .issues = {
      { SPN_ERR_CODEGEN_UNKNOWN_KEY, "lib[0].publish" },
      { SPN_ERR_CODEGEN_UNKNOWN_KEY, "lib[0].publish" },
    },
  },
  {
    .name = "stage_copy",
    .manifest = "stage_copy",
    .stage = { { "G.txt", "gen/G.txt", "N" } },
  },
  {
    .name = "validate_stage_node",
    .manifest = "validate_stage_node",
    .stage = {
      { "G.txt", "gen/G.txt", "" },
      { "H.txt", "gen/H.txt", "N" },
      { "I.txt", "gen/I.txt", "a/b" },
    },
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "stage.copy[0].node" },
      { SPN_ERR_CODEGEN_UNKNOWN_KEY, "stage.copy[1]" },
      { SPN_ERR_CODEGEN_INVALID, "stage.copy[2].node" },
    },
  },
  {
    .name = "validate_stage_from_empty",
    .manifest = "validate_stage_from_empty",
    .issues = { { SPN_ERR_CODEGEN_PATH, "stage.copy[0].from" } },
  },
  {
    .name = "validate_stage_from_glob",
    .manifest = "validate_stage_from_glob",
    .issues = { { SPN_ERR_CODEGEN_INVALID, "stage.copy[0].from" } },
  },
  {
    .name = "validate_stage_to_absolute",
    .manifest = "validate_stage_to_absolute",
    .issues = { { SPN_ERR_CODEGEN_ABSOLUTE, "stage.copy[0].to" } },
  },
  {
    .name = "validate_stage_to_dotdot",
    .manifest = "validate_stage_to_dotdot",
    .issues = { { SPN_ERR_CODEGEN_PATH, "stage.copy[0].to" } },
  },
  {
    .name = "validate_stage_to_backslash",
    .manifest = "validate_stage_to_backslash",
    .issues = { { SPN_ERR_CODEGEN_PATH, "stage.copy[0].to" } },
  },
  {
    .name = "validate_publish_tree_invalid",
    .manifest = "validate_publish_tree_invalid",
    .publish.entries = { { "a.h", "" } },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "package.publish.include[0].tree" },
    },
  },
  {
    .name = "exclude",
    .manifest = "exclude",
    .publish.entries = { { "inc/*.h", "", .kind = SPN_SOURCE_GLOB, .exclude = { "inc/internal.h" } } },
    .exes = {
      {
        .name = "t",
        .source = { { "src/*.c", .kind = SPN_SOURCE_GLOB, .exclude = { "src/win.c", "**/test" } } },
        .embed = { { "data/**", .dest = "data", .kind = SPN_SOURCE_GLOB, .exclude = { "**/build" } } },
      }
    }
  },
  {
    .name = "validate_exclude",
    .manifest = "validate_exclude",
    .publish.entries = { { "a.h", "" } },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "package.publish.include[0].exclude" },
      { SPN_ERR_CODEGEN_INVALID, "bin[0].source[0].exclude" },
      { SPN_ERR_CODEGEN_INVALID, "bin[0].source[1].exclude[0]" },
      { SPN_ERR_CODEGEN_PATH, "bin[0].source[1].exclude[1]" },
      { SPN_ERR_CODEGEN_INVALID, "bin[0].include[0].exclude" },
      { SPN_ERR_CODEGEN_INVALID, "bin[0].linker_script[0].exclude" },
      { SPN_ERR_CODEGEN_INVALID, "bin[0].embed[0].exclude" },
    },
  },
  {
    .name = "validate_embed_glob",
    .manifest = "validate_embed_glob",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "bin[0].embed[0]" },
    },
  },
  {
    .name = "validate_publish_from_glob",
    .manifest = "validate_publish_from_glob",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "package.publish.include[0].from" },
    },
  },
  {
    .name = "validate_publish_paths",
    .manifest = "validate_publish_paths",
    .issues = {
      { SPN_ERR_CODEGEN_PATH, "package.publish.include[0].from" },
      { SPN_ERR_CODEGEN_PATH, "package.publish.include[0].to" },
    },
  },
  {
    .name = "validate_publish_when_unknown_key",
    .manifest = "validate_publish_when_unknown_key",
    .publish = {
      .entries = { { "a.h", "", "simd = \"avx2\"" } },
      .define = { { "B", "simd = \"avx2\"" } },
      .system_deps = { { "A", "simd = \"avx2\"" } },
    },
    .libs = {
      {
        .name = "t",
        .linkages = { .static_lib = true },
        .source = { { "a.c" } },
        .publish = { { "data/*", "", "simd = \"avx2\"", .root = SPN_PUBLISH_ROOT_SHARE, .kind = SPN_SOURCE_GLOB } },
      },
    },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].publish.share[0].when.simd" },
      { SPN_ERR_CODEGEN_INVALID, "package.publish.include[0].when.simd" },
      { SPN_ERR_CODEGEN_INVALID, "package.publish.system_deps[0].when.simd" },
      { SPN_ERR_CODEGEN_INVALID, "package.publish.define[0].when.simd" },
    },
  },
  {
    .name = "validate_package_define_when_unknown_key",
    .manifest = "validate_package_define_when_unknown_key",
    .define = { { "A" }, { "B", "simd = \"avx2\"" } },
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "package.define[1].when.simd" }
    },
  },
  {
    .name = "validate_option_define_on_enum",
    .manifest = "validate_option_define_on_enum",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "options[0].define" }
    },
  },
  {
    .name = "validate_profile_deps_negated_option",
    .manifest = "validate_profile_deps_negated_option",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "profile[0].deps[0].options.ssl" }
    },
  },
  {
    .name = "validate_profile_unknown_option",
    .manifest = "validate_profile_unknown_option",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "profile[0].options.nosuch" }
    },
  },
  {
    .name = "validate_when_unknown_key",
    .manifest = "validate_when_unknown_key",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "deps.package[0].when.simd" }
    },
  },
  {
    .name = "validate_tool_dep_when_unknown_key",
    .manifest = "validate_tool_dep_when_unknown_key",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "deps.tool[0].when.B" }
    },
  },
  {
    .name = "validate_when_bad_fact",
    .manifest = "validate_when_bad_fact",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].source[0].when.os" },
      { SPN_ERR_CODEGEN_INVALID, "lib[0].source[1].when.mode" },
      { SPN_ERR_CODEGEN_INVALID, "lib[0].source[2].when.abi" },
      { SPN_ERR_CODEGEN_INVALID, "lib[0].link_flags[0].when.os" },
      { SPN_ERR_CODEGEN_INVALID, "lib[0].linker_script[0].when.os" },
    },
  },
  {
    .name = "validate_when_kind_mismatch",
    .manifest = "validate_when_kind_mismatch",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "deps.package[0].when.zstd" }
    },
  },
  {
    .name = "validate_when_bad_option_value",
    .manifest = "validate_when_bad_option_value",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "deps.package[0].when.tls" }
    },
  },
  {
    .name = "validate_when_in_default",
    .manifest = "validate_when_in_default",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "options[0].default[0].when.simd" }
    },
  },
  {
    .name = "validate_option_bad_type",
    .manifest = "validate_option_bad_type",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "options.tls.type" }
    },
  },
  {
    .name = "validate_option_missing_type",
    .manifest = "validate_option_missing_type",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "options.tls.type" }
    },
  },
  {
    .name = "validate_option_enum_no_values",
    .manifest = "validate_option_enum_no_values",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "options[0].values" }
    },
  },
  {
    .name = "validate_option_default_kind",
    .manifest = "validate_option_default_kind",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "options[0].default[0].value" }
    },
  },
  {
    .name = "validate_option_default_not_in_values",
    .manifest = "validate_option_default_not_in_values",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "options[0].default[0].value" }
    },
  },
  {
    .name = "validate_option_default_bad_index",
    .manifest = "validate_option_default_bad_index",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "options[0].default[1].value" }
    },
  },
  {
    .name = "validate_option_shadows_fact",
    .manifest = "validate_option_shadows_fact",
    .issues = {
      { SPN_ERR_CODEGEN_DUPLICATE_KEY, "options[0]" }
    },
  },
  {
    .name = "validate_option_bool_values",
    .manifest = "validate_option_bool_values",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "options[0].values" }
    },
  },
  {
    .name = "patch_table",
    .manifest = "patch_table",
    .patches = {
      { .name = "q", .files = { "patches/a.patch", "patches/b.patch" } },
    },
  },
  {
    .name = "validate_patch_files_empty",
    .manifest = "validate_patch_files_empty",
    .issues = {
      { SPN_ERR_CODEGEN_MISSING_KEY, "patch.q.files" },
    },
  },
  {
    .name = "validate_option_default_unknown_key",
    .manifest = "validate_option_default_unknown_key",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "options.tls.default[0].whne" }
    },
  },
  {
    .name = "config_all_fields",
    .manifest = "config_all_fields",
    .exes = {
      {
        .name = "N",
        .source = { { "C.c" } },
        .include = { { "D" } },
        .define = { { "E" } },
        .flags = { { "-F" } },
        .link_flags = { { "-G" } },
        .linker_script = { { "H.ld" } },
        .system_deps = { { "I" } },
        .host_deps = { { "K" } },
        .deps = { { "L" } },
        .frameworks = { { "J" } },
        .embed = { { "M", .dest = "M" } },
      },
    },
  },
  {
    .name = "config_use_per_target",
    .manifest = "config_use_per_target",
    .libs = {
      { .name = "E", .linkages = { .static_lib = true }, .source = { { "E.c" } }, .define = { { "B" } } },
    },
    .exes = {
      { .name = "F", .define = { { "B" }, { "C" } } },
    },
    .tools = {
      { .name = "G", .define = { { "C" } } },
    },
    .tests = {
      { .name = "H", .define = { { "C" } } },
    },
    .examples = {
      { .name = "I" },
    },
  },
  {
    .name = "config_use_order",
    .manifest = "config_use_order",
    .exes = {
      { .name = "E", .define = { { "B" }, { "D" }, { "C" }, { "E" } } },
    },
  },
  {
    .name = "config_package_use",
    .manifest = "config_package_use",
    .build_source = { { "C.c" } },
    .libs = {
      { .name = "D", .linkages = { .static_lib = true }, .source = { { "D.c" } }, .define = { { "B" } } },
    },
    .exes = {
      { .name = "E", .define = { { "B" } } },
    },
    .tools = {
      { .name = "F", .define = { { "B" } } },
    },
    .tests = {
      { .name = "G", .define = { { "B" } } },
    },
    .examples = {
      { .name = "H", .define = { { "B" } } },
    },
  },
  {
    .name = "config_when_gated",
    .manifest = "config_when_gated",
    .exes = {
      {
        .name = "O",
        .source = { { "C.c", "mode = \"debug\"" } },
        .include = { { "D", "mode = \"debug\"" } },
        .define = { { "E", "mode = \"debug\"" }, { "F", "mode = \"debug\", os = \"linux\"" } },
        .flags = { { "-G", "mode = \"debug\"" } },
        .link_flags = { { "-H", "mode = \"debug\"" } },
        .linker_script = { { "I.ld", "mode = \"debug\"" } },
        .system_deps = { { "J", "mode = \"debug\"" } },
        .host_deps = { { "L", "mode = \"debug\"" } },
        .deps = { { "M", "mode = \"debug\"" } },
        .frameworks = { { "K", "mode = \"debug\"" } },
        .embed = { { "N", .dest = "N", .when = "mode = \"debug\"" } },
      },
    },
  },
  {
    .name = "config_source_satisfies_lib",
    .manifest = "config_source_satisfies_lib",
    .libs = {
      { .name = "C", .linkages = { .static_lib = true }, .source = { { "B.c" } } },
    },
  },
  {
    .name = "config_link_inputs_on_static_lib",
    .manifest = "config_link_inputs_on_static_lib",
    .libs = {
      {
        .name = "C",
        .linkages = { .static_lib = true },
        .source = { { "C.c" } },
        .link_flags = { { "-B" } },
        .linker_script = { { "B.ld" } },
      },
    },
  },
  {
    .name = "config_skips_prebuilt_lib",
    .manifest = "config_skips_prebuilt_lib",
    .libs = {
      { .name = "C", .linkages = { .shared = true }, .prebuilt = { { "libC.so" } } },
    },
    .exes = {
      { .name = "D", .source = { { "B.c" } }, .define = { { "B" } } },
    },
  },
  {
    .name = "validate_use_unknown",
    .manifest = "validate_use_unknown",
    .issues = {
      { SPN_ERR_CODEGEN_USE_UNKNOWN, "bin[0].use[0]" },
    },
  },
  {
    .name = "validate_package_use_unknown",
    .manifest = "validate_package_use_unknown",
    .issues = {
      { SPN_ERR_CODEGEN_USE_UNKNOWN, "package.use[0]" },
    },
  },
  {
    .name = "validate_use_duplicate",
    .manifest = "validate_use_duplicate",
    .issues = {
      { SPN_ERR_CODEGEN_DUPLICATE_KEY, "bin[0].use[1]" },
    },
  },
  {
    .name = "validate_use_repeats_package_use",
    .manifest = "validate_use_repeats_package_use",
    .issues = {
      { SPN_ERR_CODEGEN_DUPLICATE_KEY, "bin[0].use[0]" },
    },
  },
  {
    .name = "validate_use_on_prebuilt_lib",
    .manifest = "validate_use_on_prebuilt_lib",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "lib[0].use" },
    },
  },
  {
    .name = "validate_config_target_only_keys",
    .manifest = "validate_config_target_only_keys",
    .issues = {
      { SPN_ERR_CODEGEN_UNKNOWN_KEY, "config.B" },
      { SPN_ERR_CODEGEN_UNKNOWN_KEY, "config.B" },
      { SPN_ERR_CODEGEN_UNKNOWN_KEY, "config.B" },
      { SPN_ERR_CODEGEN_UNKNOWN_KEY, "config.B" },
      { SPN_ERR_CODEGEN_UNKNOWN_KEY, "config.B" },
      { SPN_ERR_CODEGEN_UNKNOWN_KEY, "config.B" },
      { SPN_ERR_CODEGEN_UNKNOWN_KEY, "config.B" },
      { SPN_ERR_CODEGEN_UNKNOWN_KEY, "config.B" },
      { SPN_ERR_CODEGEN_UNKNOWN_KEY, "config.B" },
    },
  },
  {
    .name = "validate_config_when",
    .manifest = "validate_config_when",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "config[0].when.os" },
      { SPN_ERR_CODEGEN_INVALID, "config[1].when.os" },
    },
  },
  {
    .name = "validate_config_entry_when",
    .manifest = "validate_config_entry_when",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "config[0].define[0].when.os" },
    },
  },
  {
    .name = "validate_config_dep_not_lib",
    .manifest = "validate_config_dep_not_lib",
    .issues = {
      { SPN_ERR_CODEGEN_INVALID, "config[0].deps[0]" },
    },
  },
};

//////////////
// EXECUTOR //
//////////////
static sp_err_t check_gated_list(sp_test_t* t, spn_gated_list_t actual, const gated_t* expected, u32 n) {
  sp_must_eq(t, n, (u32)si_da_size(actual));
  sp_for(i, n) {
    sp_expect_str_eq_c(t, actual[i].value, expected[i].value);
    sp_expect_str_eq_c(t, spn_when_to_str(sp_test_arena(t), &actual[i].when), expected[i].when ? expected[i].when : "always");
  }
  return SP_OK;
}

static sp_err_t check_base(sp_test_t* t, spn_path_base_t actual, spn_tree_t tree, const c8* node) {
  if (node) {
    sp_must_eq(t, (u32)SPN_PATH_BASE_NODE, (u32)actual.kind);
    sp_expect_str_eq_c(t, actual.node, node);
    return SP_OK;
  }
  sp_must_eq(t, (u32)SPN_PATH_BASE_TREE, (u32)actual.kind);
  sp_expect_eq(t, (u32)(tree ? tree : SPN_TREE_SOURCE), (u32)actual.tree);
  return SP_OK;
}

static sp_err_t check_exclude_list(sp_test_t* t, si_da(sp_str_t) actual, const c8* const* expected, u32 n) {
  sp_must_eq(t, n, (u32)si_da_size(actual));
  sp_for(it, n) {
    sp_expect_str_eq_c(t, actual[it], expected[it]);
  }
  return SP_OK;
}

#define check_exclude(t, actual, expected) do { \
  u32 num_exclude = 0; \
  sp_carr_detect_len(expected, num_exclude, (expected)[num_exclude]); \
  sp_try(check_exclude_list(t, actual, expected, num_exclude)); \
} while (0)

static sp_err_t check_publish_list(sp_test_t* t, si_da(spn_gated_publish_t) actual, const publish_t* expected, u32 n) {
  sp_must_eq(t, n, (u32)si_da_size(actual));
  sp_for(it, n) {
    sp_expect_eq(t, (u32)expected[it].root, (u32)actual[it].root);
    sp_expect_eq(t, (u32)expected[it].kind, (u32)actual[it].source.kind);
    sp_try(check_base(t, actual[it].source.base, expected[it].tree, expected[it].node));
    sp_expect_str_eq_c(t, actual[it].source.path, expected[it].pattern);
    check_exclude(t, actual[it].source.exclude, expected[it].exclude);
    sp_expect_str_eq_c(t, actual[it].dest, expected[it].dest);
    sp_expect_str_eq_c(t, spn_when_to_str(sp_test_arena(t), &actual[it].source.when), expected[it].when ? expected[it].when : "always");
  }
  return SP_OK;
}

#define check_publish(t, actual, expected) do { \
  u32 num_publish = 0; \
  sp_carr_detect_len(expected, num_publish, (expected)[num_publish].pattern); \
  sp_try(check_publish_list(t, actual, expected, num_publish)); \
} while (0)

static sp_err_t check_stage_list(sp_test_t* t, si_da(spn_stage_copy_t) actual, const stage_t* expected, u32 n) {
  sp_must_eq(t, n, (u32)si_da_size(actual));
  sp_for(it, n) {
    sp_expect_str_eq_c(t, actual[it].node, expected[it].node);
    sp_expect_str_eq_c(t, actual[it].sub, expected[it].sub);
    sp_expect_str_eq_c(t, actual[it].to, expected[it].to);
  }
  return SP_OK;
}

#define check_stage(t, actual, expected) do { \
  u32 num_stage = 0; \
  sp_carr_detect_len(expected, num_stage, (expected)[num_stage].sub); \
  sp_try(check_stage_list(t, actual, expected, num_stage)); \
} while (0)

static sp_err_t check_gated_path_list(sp_test_t* t, spn_gated_path_list_t actual, const gated_t* expected, u32 n) {
  sp_must_eq(t, n, (u32)si_da_size(actual));
  sp_for(it, n) {
    sp_expect_str_eq_c(t, actual[it].path, expected[it].value);
    sp_try(check_base(t, actual[it].base, expected[it].tree, expected[it].node));
    sp_expect_str_eq_c(t, spn_when_to_str(sp_test_arena(t), &actual[it].when), expected[it].when ? expected[it].when : "always");
  }
  return SP_OK;
}

static sp_err_t check_arg_list(sp_test_t* t, si_da(spn_arg_t) actual, const test_arg_t* expected, u32 n) {
  sp_must_eq(t, n, (u32)si_da_size(actual));
  sp_for(it, n) {
    sp_try(test_check_arg(t, actual[it], expected[it]));
  }
  return SP_OK;
}

#define check_args(t, actual, expected) do { \
  u32 num_args = 0; \
  sp_carr_detect_len(expected, num_args, (expected)[num_args].name || (expected)[num_args].path); \
  sp_try(check_arg_list(t, actual, expected, num_args)); \
} while (0)

#define check_gated(t, actual, expected) do { \
  u32 num_gated = 0; \
  sp_carr_detect_len(expected, num_gated, (expected)[num_gated].value); \
  sp_try(check_gated_list(t, actual, expected, num_gated)); \
} while (0)

static sp_err_t check_requires_list(sp_test_t* t, si_da(spn_gated_requirement_t) actual, spn_requirement_kind_t kind, const gated_t* expected, u32 n) {
  u32 at = 0;
  si_da_for_ptr(actual, entry) {
    if (entry->kind != kind) {
      continue;
    }
    sp_must(t, at < n);
    sp_expect_str_eq_c(t, entry->name, expected[at].value);
    sp_expect_str_eq_c(t, spn_when_to_str(sp_test_arena(t), &entry->when), expected[at].when ? expected[at].when : "always");
    at++;
  }
  sp_must_eq(t, n, at);
  return SP_OK;
}

#define check_requires(t, actual, kind, expected) do { \
  u32 num_requires = 0; \
  sp_carr_detect_len(expected, num_requires, (expected)[num_requires].value); \
  sp_try(check_requires_list(t, actual, kind, expected, num_requires)); \
} while (0)

static sp_err_t check_gated_source_list(sp_test_t* t, si_da(spn_gated_source_t) actual, const source_t* expected, u32 n) {
  sp_must_eq(t, n, (u32)si_da_size(actual));
  sp_for(it, n) {
    sp_expect_eq(t, (u32)expected[it].kind, (u32)actual[it].kind);
    sp_expect_str_eq_c(t, actual[it].path, expected[it].value);
    check_exclude(t, actual[it].exclude, expected[it].exclude);
    sp_try(check_base(t, actual[it].base, expected[it].tree, expected[it].node));
    sp_expect_str_eq_c(t, spn_when_to_str(sp_test_arena(t), &actual[it].when), expected[it].when ? expected[it].when : "always");
  }
  return SP_OK;
}

#define check_gated_paths(t, actual, expected) do { \
  u32 num_gated = 0; \
  sp_carr_detect_len(expected, num_gated, (expected)[num_gated].value); \
  sp_try(check_gated_path_list(t, actual, expected, num_gated)); \
} while (0)

#define check_gated_sources(t, actual, expected) do { \
  u32 num_gated = 0; \
  sp_carr_detect_len(expected, num_gated, (expected)[num_gated].value); \
  sp_try(check_gated_source_list(t, actual, expected, num_gated)); \
} while (0)

static const si_target_info_t* get_target(const si_pkg_info_t* manifest, sp_str_t name, spn_target_kind_t kind) {
  si_target_id_t id = { .name = spn_intern(name).id, .kind = kind };
  return si_om_get(manifest->targets, id);
}

static sp_err_t check_targets(sp_test_t* t, si_pkg_info_t* pkg, const target_t* arr, u32 n, spn_target_kind_t kind) {
  for (u32 i = 0; i < n; i++) {
    if (!arr[i].name) break;
    const si_target_info_t* info = get_target(pkg, sp_cstr_as_str(arr[i].name), kind);
    sp_must(t, info);
    sp_expect_eq(t, (u32)kind, (u32)info->kind);
    sp_expect_str_eq_c(t, spn_when_to_str(sp_test_arena(t), &info->when), arr[i].when ? arr[i].when : "always");
    sp_expect_eq(t, arr[i].linkages.shared, info->linkages.shared);
    sp_expect_eq(t, arr[i].linkages.static_lib, info->linkages.static_lib);
    sp_expect_eq(t, arr[i].no_link, info->no_link);
    check_gated_sources(t, info->source, arr[i].source);
    check_publish(t, info->publish, arr[i].publish);
    check_gated_paths(t, info->include, arr[i].include);
    check_gated(t, info->define, arr[i].define);
    check_gated(t, info->flags, arr[i].flags);
    check_gated(t, info->link_flags, arr[i].link_flags);
    check_gated_paths(t, info->linker_script, arr[i].linker_script);
    u32 num_prebuilt = 0;
    sp_carr_detect_len(arr[i].prebuilt, num_prebuilt, arr[i].prebuilt[num_prebuilt].path || arr[i].prebuilt[num_prebuilt].stub);
    sp_must_eq(t, num_prebuilt, (u32)si_da_size(info->prebuilt));
    sp_for(pt, num_prebuilt) {
      const prebuilt_t* expected = &arr[i].prebuilt[pt];
      spn_gated_prebuilt_t* actual = &info->prebuilt[pt];
      sp_expect_str_eq_c(t, actual->path, expected->path ? expected->path : "");
      sp_expect_str_eq_c(t, actual->stub, expected->stub ? expected->stub : "");
      sp_try(check_base(t, actual->base, expected->tree, SP_NULLPTR));
      sp_expect_str_eq_c(t, spn_when_to_str(sp_test_arena(t), &actual->when), expected->when ? expected->when : "always");
    }
    check_requires(t, info->requires, SPN_REQUIREMENT_LIB, arr[i].system_deps);
    check_requires(t, info->requires, SPN_REQUIREMENT_HOST, arr[i].host_deps);
    u32 num_deps = 0;
    sp_carr_detect_len(arr[i].deps, num_deps, arr[i].deps[num_deps].value);
    sp_must_eq(t, num_deps, (u32)si_da_size(info->deps));
    sp_for(dt, num_deps) {
      sp_expect_str_eq_c(t, info->deps[dt].name.str, arr[i].deps[dt].value);
      sp_expect_str_eq_c(t, spn_when_to_str(sp_test_arena(t), &info->deps[dt].when), arr[i].deps[dt].when ? arr[i].deps[dt].when : "always");
    }
    check_requires(t, info->requires, SPN_REQUIREMENT_FRAMEWORK, arr[i].frameworks);
    u32 num_embeds = 0;
    sp_carr_detect_len(arr[i].embed, num_embeds, arr[i].embed[num_embeds].path);
    sp_must_eq(t, num_embeds, (u32)si_da_size(info->embed));
    sp_for(e, num_embeds) {
      const embed_t* expected = &arr[i].embed[e];
      spn_gated_embed_t* actual = &info->embed[e];
      sp_expect_eq(t, (u32)expected->kind, (u32)actual->source.kind);
      sp_expect_str_eq_c(t, actual->source.path, expected->path);
      check_exclude(t, actual->source.exclude, expected->exclude);
      sp_try(check_base(t, actual->source.base, expected->tree, expected->node));
      sp_expect_str_eq_c(t, actual->dest, expected->dest);
      sp_expect_str_eq_c(t, actual->types.data, expected->data_type ? expected->data_type : "");
      sp_expect_str_eq_c(t, actual->types.size, expected->size_type ? expected->size_type : "");
      sp_expect_str_eq_c(t, spn_when_to_str(sp_test_arena(t), &actual->source.when), expected->when ? expected->when : "always");
    }
    sp_expect_eq(t, (u32)arr[i].cxx.standard, (u32)info->cxx.standard);
    sp_expect_eq(t, (u32)arr[i].cxx.exceptions, (u32)info->cxx.exceptions);
    sp_expect_eq(t, arr[i].cxx.no_rtti, info->cxx.no_rtti);
  }
  return SP_OK;
}

sp_test_each(lower, cases, test_t, tests, .setup = spn_test_ctx_setup) {
  sp_mem_t mem = sp_test_arena(t);
  sp_intern_t* interner = sp_intern_new(mem);

  spn_path_roots_t roots = sp_zero;
  spn_toml_loader_t ctx = spn_toml_loader(mem, interner, &roots);

  sp_str_t file = sp_fmt(mem, "{}.toml", sp_fmt_cstr(it->manifest)).value;
  sp_str_t path = sp_fs_join_path(mem, test_repo_path(mem, sp_str_lit(MANIFEST_DIR)), file);

  spn_cg_manifest_t cg = sp_zero;
  spn_toml_load_manifest(&ctx, (spn_path_t) { .sub = path }, &cg);

  spn_project_t project = sp_zero;
  si_pkg_info_t* pkg = &project.package;
  si_project_lower(&ctx, &cg, &project);

  // Issues
  u32 num_issues = 0;
  sp_carr_detect_len(it->issues, num_issues, it->issues[num_issues].code);
  sp_must_eq(t, num_issues, (u32)sp_da_size(ctx.issues));
  sp_for(i, num_issues) {
    sp_expect_eq(t, (u32)it->issues[i].code, (u32)ctx.issues[i].code);
    if (it->issues[i].path) sp_expect_str_eq_c(t, spn_toml_path_str(mem, &ctx.issues[i].at), it->issues[i].path);
    if (it->issues[i].either) {
      sp_must_eq(t, 1, (u32)sp_da_size(ctx.issues[i].choices));
      sp_expect_str_eq_c(t, ctx.issues[i].choices[0], it->issues[i].either);
    }
  }

  // Package scalars
  if (it->pkg_name)   sp_expect_str_eq_c(t, pkg->name.str, it->pkg_name);
  if (it->url)        sp_expect_str_eq_c(t, pkg->upstream.git.url, it->url);
  if (it->repo)       sp_expect_str_eq_c(t, pkg->repo, it->repo);
  if (it->author)     sp_expect_str_eq_c(t, pkg->author, it->author);
  if (it->maintainer) sp_expect_str_eq_c(t, pkg->maintainer, it->maintainer);

  if (!spn_semver_is_empty(it->version)) {
    sp_expect_eq(t, it->version.major, pkg->version.major);
    sp_expect_eq(t, it->version.minor, pkg->version.minor);
    sp_expect_eq(t, it->version.patch, pkg->version.patch);
  }

  if (it->commit) {
    sp_expect_str_eq_c(t, pkg->upstream.git.rev, it->commit);
  }

  // Package arrays
  check_gated(t, pkg->define, it->define);
  check_requires(t, pkg->requires, SPN_REQUIREMENT_LIB, it->system_deps);
  check_requires(t, pkg->requires, SPN_REQUIREMENT_HOST, it->host_deps);
  check_requires(t, pkg->requires, SPN_REQUIREMENT_FRAMEWORK, it->frameworks);
  check_publish(t, pkg->publish.entries, it->publish.entries);
  check_gated(t, pkg->publish.define, it->publish.define);
  check_requires(t, pkg->publish.requires, SPN_REQUIREMENT_LIB, it->publish.system_deps);
  check_requires(t, pkg->publish.requires, SPN_REQUIREMENT_FRAMEWORK, it->publish.frameworks);
  check_stage(t, pkg->stage, it->stage);
  check_gated_paths(t, pkg->include, it->include);
  const si_target_info_t* build = get_target(pkg, sp_str_lit("build"), SPN_TARGET_KIND_BUILD_METAPROGRAM);
  check_gated_sources(t, build ? build->source : SP_NULLPTR, it->build_source);
  check_gated_paths(t, build ? build->include : SP_NULLPTR, it->build_include);
  check_gated(t, build ? build->define : SP_NULLPTR, it->build_define);
  check_gated(t, build ? build->flags : SP_NULLPTR, it->build_flags);

  // Targets
  sp_try(check_targets(t, pkg, it->libs,     SP_CARR_LEN(it->libs),     SPN_TARGET_KIND_LIB));
  sp_try(check_targets(t, pkg, it->exes,     SP_CARR_LEN(it->exes),     SPN_TARGET_KIND_EXE));
  sp_try(check_targets(t, pkg, it->tools,    SP_CARR_LEN(it->tools),    SPN_TARGET_KIND_TOOL));
  sp_try(check_targets(t, pkg, it->tests,    SP_CARR_LEN(it->tests),    SPN_TARGET_KIND_TEST));
  sp_try(check_targets(t, pkg, it->examples, SP_CARR_LEN(it->examples), SPN_TARGET_KIND_EXAMPLE));

  // Deps
  sp_carr_for(it->deps, d) {
    dep_t expected = it->deps[d];
    if (!expected.name) break;

    spn_dep_kind_t kind = expected.build ? SPN_DEP_KIND_BUILD : expected.test ? SPN_DEP_KIND_TEST : expected.tool ? SPN_DEP_KIND_TOOL : SPN_DEP_KIND_PACKAGE;

    spn_requested_dep_t* req = SP_NULLPTR;
    si_da_for(pkg->deps, j) {
      if (sp_str_equal(pkg->deps[j].name.str, sp_cstr_as_str(expected.name)) && pkg->deps[j].kind == kind) {
        req = &pkg->deps[j];
        break;
      }
    }
    sp_must(t, req);
    sp_expect_eq(t, (u32)expected.source, (u32)req->source);
    sp_expect_eq(t, expected.public != 0, req->public);

    if (expected.file) sp_expect(t, sp_str_ends_with(req->file.path.sub, sp_cstr_as_str(expected.file)));
    if (expected.when) sp_expect_str_eq_c(t, spn_when_to_str(mem, &req->when), expected.when);
    if (expected.options) sp_expect_str_eq_c(t, spn_when_to_str(mem, &req->options), expected.options);
  }

  // Options
  sp_carr_for(it->options, o) {
    option_t expected = it->options[o];
    if (!expected.name) break;

    spn_option_info_t** slot = si_om_getp(pkg->options, sp_intern(interner, sp_cstr_as_str(expected.name)).id);
    sp_must(t, slot);
    spn_option_info_t* option = *slot;
    sp_expect_str_eq_c(t, option->name.str, expected.name);
    sp_expect_eq(t, (u32)expected.type, (u32)option->type);
    sp_expect_eq(t, expected.additive, option->additive);
    sp_expect_eq(t, expected.public, option->public);
    if (expected.define) sp_expect_str_eq_c(t, option->define, expected.define);
    sp_must_strs_eq(t, option->values, si_da_size(option->values), expected.values);

    u32 num_defaults = 0;
    sp_carr_detect_len(expected.defaults, num_defaults, expected.defaults[num_defaults].value);
    sp_must_eq(t, num_defaults, (u32)si_da_size(option->defaults));
    sp_for(j, num_defaults) {
      sp_expect_str_eq_c(t, spn_when_to_str(mem, &option->defaults[j].when), expected.defaults[j].when ? expected.defaults[j].when : "always");
      sp_expect_str_eq_c(t, spn_option_value_to_str(mem, option->defaults[j].value), expected.defaults[j].value);
    }
  }

  // Toolchains
  sp_carr_for(it->toolchains, c) {
    toolchain_t expected = it->toolchains[c];
    if (!expected.name) break;

    spn_toolchain_decl_t* tc = si_om_get(project.toolchains, sp_intern(interner, sp_cstr_as_str(expected.name)).id);
    sp_must(t, tc);

    if (expected.url)      sp_expect_str_eq_c(t, tc->hosts[0].artifact.url, expected.url);
    if (expected.sha256)   sp_expect_str_eq_c(t, tc->hosts[0].artifact.sha256, expected.sha256);
    if (expected.mirrors)  sp_expect_str_eq_c(t, tc->hosts[0].artifact.mirror_list, expected.mirrors);
    if (test_check_arg(t, tc->compiler.program, expected.compiler)) return SP_ERR;
    if (test_check_arg(t, tc->archiver.program, expected.archiver)) return SP_ERR;
    sp_expect_eq(t, expected.lld, tc->lld);
    sp_expect_eq(t, expected.host_row, tc->host_row);
    sp_must_strs_eq(t, tc->link_args, si_da_size(tc->link_args), expected.link_args);
    if (test_check_arg(t, tc->cxx.program, expected.cxx)) return SP_ERR;
    if (expected.driver)   sp_expect_eq(t, (u32)expected.driver, (u32)tc->driver);

    sp_must_strs_eq(t, tc->compiler.args, si_da_size(tc->compiler.args), expected.args);
    sp_must_strs_eq(t, tc->cxx.args, si_da_size(tc->cxx.args), expected.cxx_args);

    sp_carr_for(expected.targets, r) {
      toolchain_target_t target = expected.targets[r];
      if (target.triple.arch == SPN_ARCH_NONE) break;
      sp_must(t, r < si_da_size(tc->targets));
      sp_expect(t, spn_triple_equal(target.triple, tc->targets[r].triple));
      if (target.runtime.supported) sp_expect_eq(t, target.runtime.supported, tc->targets[r].runtime.supported);
      check_args(t, tc->targets[r].runtime.c, target.runtime.c);
      check_args(t, tc->targets[r].runtime.cxx, target.runtime.cxx);
      sp_expect_eq(t, target.sanitizers.supported, tc->targets[r].sanitizers.supported);
      sp_for(slot, si_sanitizer_count) {
        u32 at = 0;
        while (at < si_sanitizer_count && target.sanitizers.files[at].sanitizer != si_sanitizer_at(slot)) {
          at++;
        }
        if (at == si_sanitizer_count) {
          sp_expect(t, si_da_empty(tc->targets[r].sanitizers.files[slot]));
          continue;
        }
        check_args(t, tc->targets[r].sanitizers.files[slot], target.sanitizers.files[at].files);
      }
      sp_expect_eq(t, (u32)target.source, (u32)tc->targets[r].sdk.source);
      if (!target.sdk.name && !target.sdk.path) sp_expect(t, spn_arg_empty(tc->targets[r].sdk.path));
      if (test_check_arg(t, tc->targets[r].sdk.path, target.sdk)) return SP_ERR;
    }

    sp_carr_for(expected.hosts, r) {
      spn_triple_t triple = expected.hosts[r];
      if (triple.arch == SPN_ARCH_NONE) break;
      sp_must(t, r < si_da_size(tc->hosts));
      sp_expect_eq(t, (u32)triple.arch, (u32)tc->hosts[r].triple.arch);
      sp_expect_eq(t, (u32)triple.os, (u32)tc->hosts[r].triple.os);
      sp_expect_eq(t, (u32)triple.abi, (u32)tc->hosts[r].triple.abi);
    }
  }

  // Profiles
  sp_carr_for(it->profiles, pr) {
    profile_t expected = it->profiles[pr];
    if (!expected.name) break;

    spn_profile_decl_t* p = si_om_get(project.profiles, sp_intern(interner, sp_cstr_as_str(expected.name)).id);
    sp_must(t, p);
    sp_expect_str_eq_c(t, p->name.str, expected.name);
    check_gated(t, p->toolchain, expected.toolchain);
    check_gated(t, p->standard, expected.standard);
    check_gated(t, p->mode, expected.mode);
    check_gated(t, p->opt, expected.opt);
    check_gated(t, p->strip, expected.strip);
    check_gated(t, p->abi, expected.abi);
    sp_expect_eq(t, expected.sanitizers, p->sanitizers);
    sp_expect_eq(t, expected.sanitizers_set, p->sanitizers_set);
    sp_expect_eq(t, expected.emit.shared, p->emit.shared);
    sp_expect_eq(t, expected.emit.static_lib, p->emit.static_lib);
    sp_expect_eq(t, expected.emit_set, p->emit_set);
    sp_expect_eq(t, expected.static_deps, p->static_deps);
    sp_expect_eq(t, expected.static_deps_set, p->static_deps_set);
    sp_expect_eq(t, (u32)expected.os, (u32)p->os);
    sp_expect_eq(t, (u32)expected.arch, (u32)p->arch);
    sp_expect_str_eq_c(t, p->msvc.toolset, expected.msvc.toolset);
    sp_expect_str_eq_c(t, p->msvc.sdk, expected.msvc.sdk);
    if (expected.options) sp_expect_str_eq_c(t, spn_when_to_str(mem, &p->options), expected.options);

    sp_carr_for(expected.deps, ct) {
      profile_dep_t entry = expected.deps[ct];
      if (!entry.key) break;

      spn_profile_dep_t* dep = si_om_get(p->deps, sp_intern(interner, sp_cstr_as_str(entry.key)).id);
      sp_must(t, dep);
      if (entry.kind) {
        sp_must(t, !sp_opt_is_null(dep->kind));
        sp_expect_eq(t, (u32)entry.kind, (u32)sp_opt_get(dep->kind));
      }
      if (entry.options) sp_expect_str_eq_c(t, spn_when_to_str(mem, &dep->options), entry.options);
      sp_expect_eq(t, entry.defaults_declined, !sp_opt_is_null(dep->defaults) && !sp_opt_get(dep->defaults));
    }
  }

  // Indexes
  sp_carr_for(it->indexes, x) {
    index_t expected = it->indexes[x];
    if (!expected.name) break;

    spn_index_info_t* idx = si_om_get(project.indexes, sp_intern(interner, sp_cstr_as_str(expected.name)).id);
    sp_must(t, idx);
    if (expected.url) sp_expect_str_eq_c(t, idx->protocol == SPN_INDEX_PROTOCOL_HTTP ? idx->http.url : idx->git.url, expected.url);
    if (expected.path) sp_expect_str_eq(t, idx->dir.path.sub, sp_fs_join_path(mem, ctx.dir.sub, sp_cstr_as_str(expected.path)));
    sp_expect_eq(t, (u32)expected.protocol, (u32)idx->protocol);
    sp_expect_eq(t, (u32)expected.kind, (u32)idx->kind);
  }

  // Patches
  sp_carr_for(it->patches, pt) {
    patch_t expected = it->patches[pt];
    if (!expected.name) break;

    spn_pkg_patch_t* patch = SP_NULLPTR;
    si_da_for(project.patches, j) {
      if (sp_str_equal(project.patches[j].name.str, sp_cstr_as_str(expected.name))) {
        patch = &project.patches[j];
        break;
      }
    }
    sp_must(t, patch);

    u32 num_files = 0;
    sp_carr_detect_len(expected.files, num_files, expected.files[num_files]);
    sp_must_eq(t, num_files, (u32)si_da_size(patch->files));
    sp_for(j, num_files) {
      sp_expect(t, sp_str_ends_with(patch->files[j].sub, sp_cstr_as_str(expected.files[j])));
    }

  }

  return SP_OK;
}
