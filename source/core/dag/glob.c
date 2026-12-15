#include "dag/glob.h"
#include "dag/types.h"
#include "glob/glob.h"
#include "paths/paths.h"
#include "sp.h"
#include "spn/core.h"
#include "sp/sp_glob.h"
#include "str/str.h"

static s32 compare_matches(const void* a, const void* b) {
  const spn_dag_glob_match_t* pa = sp_ptr_cast(const spn_dag_glob_match_t*, a);
  const spn_dag_glob_match_t* pb = sp_ptr_cast(const spn_dag_glob_match_t*, b);
  return sp_str_compare_alphabetical(pa->path.sub, pb->path.sub);
}

spn_err_t si_dag_glob(sp_mem_t mem, const spn_path_roots_t* roots, spn_path_t pattern, spn_dag_glob_result_t* result) {
  *result = (spn_dag_glob_result_t) sp_zero;

  sp_glob_meta_t meta = sp_glob_parse_meta(pattern.sub);
  sp_glob_t* glob = sp_glob_new_str(mem, meta.rest);
  if (!glob) {
    return SPN_ERR_DAG_GLOB;
  }

  spn_path_t base = { .root = pattern.root, .sub = meta.dir };
  si_da_push(mem, result->obs, ((spn_dag_obs_t) { .kind = SPN_DAG_OBS_ENUMERATION, .path = base, .filter = meta.name }));

  spn_path_t build = spn_path_project_build();
  bool root = base.root == build.root && sp_str_empty(base.sub);

  sp_sys_dir_t dir = sp_zero;
  sp_err_t err = sp_fs_open_dir_at(spn_path_at(roots, base), &dir);
  if (!err) {
    sp_fs_it_t walk = sp_fs_it(mem, dir);
    sp_fs_it_entry_t entry = sp_zero;
    while (sp_fs_it_next(&walk, &entry)) {
      if (entry.kind == SP_FS_KIND_DIR) {
        if (!meta.deep || (root && sp_str_equal(entry.path, build.sub))) {
          sp_fs_it_skip(&walk);
          continue;
        }
        si_da_push(mem, result->obs, ((spn_dag_obs_t) {
          .kind = SPN_DAG_OBS_ENUMERATION,
          .path = spn_path_join(mem, base, entry.path),
          .filter = meta.name,
        }));
        continue;
      }
      if (!sp_glob_match(glob, entry.path)) {
        continue;
      }
      spn_path_t path = spn_path_join(mem, base, entry.path);
      si_da_push(mem, result->obs, ((spn_dag_obs_t) { .kind = SPN_DAG_OBS_FILE, .path = path }));
      si_da_push(mem, result->matches, ((spn_dag_glob_match_t) {
        .path = path,
        .rel = sp_str_suffix(path.sub, (s32)entry.path.len),
      }));
    }
    err = walk.err;
    sp_fs_it_deinit(&walk);
    sp_fs_close_dir(dir);
  }
  sp_glob_free(glob);
  if (err && err != SP_ERR_SYS_NOT_FOUND) {
    return SPN_ERR_DAG_GLOB;
  }

  si_da_sort(result->matches, compare_matches);
  return SPN_OK;
}
