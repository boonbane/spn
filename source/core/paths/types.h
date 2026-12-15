#ifndef SPN_PATHS_TYPES_H
#define SPN_PATHS_TYPES_H

#include "sp.h"
#include "spn/core.h"
#include "spn/types.h"
#include "intern/types.h"

typedef u32 spn_path_root_set_t;

typedef struct {
  spn_path_root_t root;
  sp_intern_id_t sub;
} spn_path_id_t;

_Static_assert(
  sizeof(spn_path_id_t) == sizeof(spn_path_root_t) + sizeof(sp_intern_id_t),
  "spn_path_id_t is byte-hashed as a key; it must have no padding"
);

typedef struct {
  sp_str_t dirs [SPN_PATH_ROOT_COUNT];
  sp_sys_dir_t handles [SPN_PATH_ROOT_COUNT];
  spn_path_root_set_t opened;
} spn_path_roots_t;

typedef struct {
  bool within;
  sp_str_t sub;
} spn_path_rel_t;

typedef struct {
  spn_path_t recipe;
  spn_path_t source;
  spn_path_t work;
} spn_tree_roots_t;

typedef enum {
  SPN_PATH_BASE_TREE,
  SPN_PATH_BASE_NODE,
} spn_path_base_kind_t;

typedef struct {
  spn_path_base_kind_t kind;
  union {
    spn_tree_t tree;
    sp_str_t node;
  };
} spn_path_base_t;

typedef struct {
  sp_str_t prefix;
  spn_path_t path;
  sp_str_t suffix;
  sp_fs_path_kind_t kind;
} spn_arg_t;

#define SPN_DIR_LIST_MAX 16

typedef struct {
  spn_path_t items [SPN_DIR_LIST_MAX];
  u32 count;
} spn_dir_list_t;

typedef struct {
  spn_path_t patches;
  spn_path_t config;
} spn_system_paths_t;

#endif
