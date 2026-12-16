#ifndef SPN_UNIT_TYPES_H
#define SPN_UNIT_TYPES_H

#include "core/types.h"
#include "compiler/types.h"
#include "array/array.h"
#include "dag/types.h"
#include "paths/types.h"
#include "sp.h"
#include "spn/core.h"
#include "spn/types.h"
#include "intern/types.h"
#include "pkg/types.h"
#include "macro/macro.h"
#include "profile/types.h"
#include "resolve/types.h"
#include "target/types.h"

struct spn_build_unit_t {
  spn_build_id_t id;
  spn_profile_info_t profile;
  spn_toolchain_unit_t* toolchain;
  bool script;
  si_da(spn_path_t) include;
  si_da(sp_str_t) define;
  struct {
    spn_path_t root;
  } paths;
};

SPN_PACK_PUSH
typedef struct {
  spn_pkg_id_t pkg;
  spn_build_id_t build;
} spn_pkg_unit_id_t;

typedef struct {
  spn_pkg_unit_id_t pkg;
  si_target_id_t target;
} spn_target_unit_id_t;

typedef struct {
  spn_target_unit_id_t target;
  spn_path_id_t source;
} spn_compile_unit_id_t;
SPN_PACK_POP

_Static_assert(
  sizeof(spn_pkg_unit_id_t) == sizeof(spn_pkg_id_t) + sizeof(spn_build_id_t),
  "spn_pkg_unit_id_t is byte-hashed as a key; it must have no padding"
);
_Static_assert(
  sizeof(spn_target_unit_id_t) == sizeof(spn_pkg_unit_id_t) + sizeof(si_target_id_t),
  "spn_target_unit_id_t is byte-hashed as a key; it must have no padding"
);
_Static_assert(
  sizeof(spn_compile_unit_id_t) == sizeof(spn_target_unit_id_t) + sizeof(spn_path_id_t),
  "spn_compile_unit_id_t is byte-hashed as a key; it must have no padding"
);

typedef struct {
  spn_target_unit_t* target;
  spn_path_t path;
  spn_path_t pdb;
} spn_stage_entry_t;

typedef struct {
  spn_path_t source;
  spn_path_t path;
} spn_stage_file_t;

typedef struct {
  spn_stage_entry_t exe;
  si_da(spn_stage_entry_t) libs;
  si_da(spn_stage_file_t) files;
} spn_stage_closure_t;

typedef struct {
  spn_pkg_unit_t* pkg;
  si_da(spn_publish_t) entries;
} spn_publish_plan_t;

typedef struct {
  spn_pkg_unit_t* pkg;
  bool public;
} spn_pkg_edge_t;

typedef struct {
  spn_pkg_unit_t* pkg;
  u32 index;
} spn_node_ref_t;

struct spn_user_node_t {
  spn_pkg_unit_t* unit;
  sp_str_t tag;
  sp_str_t fn;
  si_da(spn_node_ref_t) deps;
};

typedef struct {
  spn_node_ref_t node;
  sp_str_t sub;
  spn_path_t to;
} si_stage_plan_t;

typedef struct {
  si_da(spn_pkg_unit_t*) pkgs;
  si_da(spn_target_unit_t*) targets;
  si_da(spn_publish_plan_t) publishes;
  si_da(spn_user_node_t*) nodes;
  si_da(spn_stage_closure_t) closures;
  si_da(si_stage_plan_t) stages;
} spn_build_plan_t;

typedef struct {
  spn_compile_unit_id_t id;
  spn_target_unit_t* target;
  spn_lang_t lang;
  sp_str_t name;
  spn_path_t file;
  spn_path_base_t base;
} spn_compile_unit_t;

typedef struct {
  spn_path_t path;
  si_da(spn_path_t) exclude;
  spn_path_base_t base;
  spn_lang_t lang;
} si_node_glob_t;

typedef enum {
  SPN_LINK_ROLE_ARCHIVE,
  SPN_LINK_ROLE_SHARED,
  SPN_LINK_ROLE_WHOLE_ARCHIVE,
} spn_link_role_t;

typedef struct {
  spn_target_unit_t* lib;
  spn_link_role_t role;
} spn_link_dep_t;

typedef struct {
  spn_cc_link_t cc;
  si_da(spn_link_dep_t) deps;
} spn_link_plan_t;

typedef struct {
  spn_cc_archive_plan_t archive;
  spn_cc_exports_format_t format;
  spn_rsp_style_t rsp;
  sp_str_t library;
  sp_str_t file_name;
} spn_exports_plan_t;

typedef struct {
  struct {
    sp_str_t output;
    sp_opt(spn_cc_archive_plan_t) plan;
  } archive;
  struct {
    sp_str_t output;
    sp_str_t implib;
    sp_str_t pdb;
    sp_opt(spn_cc_link_plan_t) plan;
    sp_opt(spn_exports_plan_t) exports;
  } link;
} spn_target_emit_t;

struct spn_target_unit {
  spn_target_unit_id_t id;
  spn_pkg_unit_t* pkg;
  si_target_t* target;
  spn_linkage_t lib_kind;
  spn_linkage_set_t products;
  bool exceptions;
  spn_path_t install;
  sp_opt(spn_prebuilt_t) prebuilt;

  si_da(spn_target_unit_t*) deps;
  si_da(spn_pkg_edge_t) edges;
  si_da(spn_pkg_unit_t*) includes;

  bool langs [SPN_LANG_COUNT];
  spn_cc_compile_plan_t compile [SPN_LANG_COUNT];
  si_da(spn_compile_unit_t*) objects;
  si_da(si_node_glob_t) node_globs;
  si_da(spn_requirement_t) requires;
  spn_link_plan_t link;
  spn_target_emit_t emit;
};

typedef struct {
  spn_pkg_root_kind_t kind;
  sp_str_t rev;
  sp_str_t dir;
  sp_hash_t patches;
} spn_source_pin_t;

struct spn_pkg_unit_t {
  spn_pkg_unit_id_t id;
  si_pkg_t pkg;
  const spn_resolved_pkg_t* resolved;
  sp_hash_t fingerprint;
  spn_build_unit_t* build;
  spn_source_pin_t pin;
  struct {
    spn_tree_roots_t roots;
    spn_path_t work;
    spn_path_t store;
    spn_path_t include;
    spn_path_t share;
    spn_path_t lib;
    spn_path_t bin;
  } paths;
  struct {
    bool include;
  } publishes;

  si_da(spn_pkg_edge_t) deps;
  si_da(spn_target_unit_t*) libs;
  bool expanded;

  // wasm configure bullshit
  spn_units_t* units;
  spn_target_unit_t* reactor;
  spn_target_unit_t* metaprogram;
  si_da(spn_user_node_t) user_nodes;
};

struct spn_toolchain_unit_t {
  spn_toolchain_info_t* info;
  spn_cc_t cc;
  sp_hash_t identity;
  sp_hash_t generation;
  sp_str_t version;
};

struct spn_units_t {
  spn_ctx_t* ctx;
  sp_mem_t mem;
  spn_resolve_t resolve;
  spn_build_unit_t* metabuild;
  spn_units_t* configure;
  si_om(spn_pkg_unit_id_t, spn_pkg_unit_t) packages;
  si_om(spn_pkg_id_t, spn_pkg_unit_t) scripts;
  si_om(spn_target_unit_id_t, spn_target_unit_t) targets;
  si_om(spn_compile_unit_id_t, spn_compile_unit_t) objects;
  si_ht(spn_pkg_unit_id_t, sp_hash_t) fingerprints;
};

static inline spn_user_node_t* spn_node_deref(spn_node_ref_t ref) {
  SP_ASSERT(ref.index < si_da_size(ref.pkg->user_nodes));
  return &ref.pkg->user_nodes[ref.index];
}

#endif
