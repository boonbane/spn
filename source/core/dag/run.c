#include "dag/dag.h"
#include "dag/run.h"
#include "dag/node.h"
#include "dag/stamp.h"
#include "dag/types.h"
#include "core/core.h"
#include "expand/expand.h"
#include "paths/paths.h"
#include "thread_pool/thread_pool.h"
#include "hash/digest/digest.h"
#include "sp.h"
#include "macro/macro.h"
#include "spn/core.h"
#include "fs/fs.h"
#include "sp/sp_glob.h"
#include "str/str.h"


static bool is_timespec_equal(sp_sys_timespec_t a, sp_sys_timespec_t b) {
  return a.tv_sec == b.tv_sec && a.tv_nsec == b.tv_nsec;
}

static spn_dag_file_meta_t file_meta_from_sys(sp_sys_file_meta_t sys) {
  return (spn_dag_file_meta_t) {
    .id = {
      .device = sys.device,
      .inode = sys.id
    },
    .mtime = sys.mtime,
    .size = sys.size,
  };
}

static bool file_meta_current(spn_dag_file_meta_t meta, sp_sys_file_meta_t sys) {
  if (meta.id.device && meta.id.device != sys.device) {
    return false;
  }
  if (meta.id.inode != sys.id) {
    return false;
  }
  if (!is_timespec_equal(meta.mtime, sys.mtime)) {
    return false;
  }
  return meta.size == sys.size;
}

void spn_dag_file_cache_init(spn_dag_file_cache_t* c, sp_mem_t mem, const spn_path_roots_t* roots) {
  sp_mem_arena_t* arena = sp_mem_arena_new(mem);
  *c = (spn_dag_file_cache_t) {
    .arena = arena,
    .mem = sp_mem_arena_as_allocator(arena),
    .roots = roots,
  };
}

static spn_path_t file_cache_canonical(spn_dag_file_cache_t* c, spn_path_t path) {
  sp_mutex_lock(&c->mutex);
  spn_path_t* cached = si_ht_getp(c->canonical, path);
  if (cached) {
    spn_path_t result = *cached;
    sp_mutex_unlock(&c->mutex);
    return result;
  }
  sp_mutex_unlock(&c->mutex);

  sp_mem_arena_marker_t s = sp_mem_begin_scratch();
  spn_path_t canonical = spn_path_canonicalize_head(s.mem, c->roots, path);

  sp_mutex_lock(&c->mutex);
  canonical = spn_path_copy(c->mem, canonical);
  si_ht_insert_ex(c->mem, c->canonical, spn_path_copy(c->mem, path), canonical, spn_path_on_hash, spn_path_on_compare);
  sp_mutex_unlock(&c->mutex);
  sp_mem_end_scratch(s);
  return canonical;
}

void spn_dag_file_cache_fence(spn_dag_file_cache_t* c, sp_sys_timespec_t fence) {
  sp_mutex_lock(&c->mutex);
  c->stamp = (spn_dag_stamp_t) { .fence = fence };
  sp_mutex_unlock(&c->mutex);
}

spn_err_t spn_dag_file_cache_fence_dir(spn_dag_file_cache_t* c, spn_path_t dir) {
  sp_sys_timespec_t fence = sp_zero;
  spn_try(spn_dag_stamp_probe(spn_path_at(c->roots, dir), &fence));

  sp_mutex_lock(&c->mutex);
  c->stamp = (spn_dag_stamp_t) {
    .fence = fence,
    .dir = spn_path_copy(c->mem, dir)
  };
  sp_mutex_unlock(&c->mutex);
  return SPN_OK;
}

void spn_dag_file_cache_invalidate(spn_dag_file_cache_t* c, spn_path_t path) {
  sp_mutex_lock(&c->mutex);
  si_ht_erase(c->metadata, path);
  sp_mutex_unlock(&c->mutex);
}

void spn_dag_file_cache_invalidate_all(spn_dag_file_cache_t* c) {
  sp_mutex_lock(&c->mutex);
  si_ht_clear(c->metadata);
  sp_mutex_unlock(&c->mutex);
}

static sp_err_t file_cache_stat(spn_dag_file_cache_t* c, spn_path_t path, sp_sys_file_meta_t* meta) {
  sp_mutex_lock(&c->mutex);
  sp_sys_file_meta_t* cached = si_ht_getp(c->metadata, path);
  if (cached) {
    *meta = *cached;
    sp_mutex_unlock(&c->mutex);
    return SP_OK;
  }
  sp_mutex_unlock(&c->mutex);

  if (c->stats) {
    sp_atomic_u32_add(&c->stats->stats, 1, SP_ATOMIC_RELAXED);
  }
  sp_path_t at = spn_path_at(c->roots, path);
  sp_sys_file_meta_t sys = sp_zero;
  sp_try(sp_sys_get_path_metadata_s(at.dir, at.sub, &sys));

  sp_mutex_lock(&c->mutex);
  si_ht_insert_ex(c->mem, c->metadata, spn_path_copy(c->mem, path), sys, spn_path_on_hash, spn_path_on_compare);
  sp_mutex_unlock(&c->mutex);
  *meta = sys;
  return SP_OK;
}

spn_err_t spn_dag_file_cache_stat(spn_dag_file_cache_t* c, spn_path_t path, sp_sys_file_meta_t* meta) {
  return file_cache_stat(c, path, meta) ? SPN_ERR_DAG_STAT : SPN_OK;
}

static void file_cache_record(spn_dag_file_cache_t* c, spn_path_t path, spn_dag_file_meta_t meta) {
  si_ht_insert(c->mem, c->entries, meta.id, meta);
  si_ht_insert_ex(c->mem, c->hints, spn_path_copy(c->mem, path), meta, spn_path_on_hash, spn_path_on_compare);
  c->hints_dirty = true;
}

spn_err_t spn_dag_file_cache_digest(spn_dag_file_cache_t* c, spn_path_t path, spn_dag_digest_t* digest) {
  sp_sys_file_meta_t sys = sp_zero;
  spn_try(spn_dag_file_cache_stat(c, path, &sys));

  spn_dag_file_meta_t fresh = file_meta_from_sys(sys);
  sp_mutex_lock(&c->mutex);
  spn_dag_file_meta_t* cached = si_ht_getp(c->entries, fresh.id);
  if (cached && file_meta_current(*cached, sys)) {
    *digest = cached->digest;
    sp_mutex_unlock(&c->mutex);
    return SPN_OK;
  }

  spn_dag_file_meta_t* hint = si_ht_getp(c->hints, path);
  if (hint && file_meta_current(*hint, sys) && spn_dag_digest_valid(hint->digest)) {
    hint->id.device = sys.device;
    *digest = hint->digest;
    si_ht_insert(c->mem, c->entries, hint->id, *hint);
    sp_mutex_unlock(&c->mutex);
    return SPN_OK;
  }

  bool record = false;
  spn_err_t admitted = spn_dag_stamp_admit(&c->stamp, c->roots, fresh.mtime, &record);
  sp_mutex_unlock(&c->mutex);
  spn_try(admitted);

  u64 size = 0;
  spn_try(spn_digest_file(spn_path_at(c->roots, path), digest->bytes, &size));
  if (c->stats) {
    sp_atomic_u32_add(&c->stats->hashed_files, 1, SP_ATOMIC_RELAXED);
    sp_atomic_u64_add(&c->stats->hashed_bytes, size, SP_ATOMIC_RELAXED);
  }

  if (record) {
    fresh.digest = *digest;
    sp_mutex_lock(&c->mutex);
    file_cache_record(c, path, fresh);
    sp_mutex_unlock(&c->mutex);
  }
  return SPN_OK;
}

spn_err_t spn_dag_file_cache_seed(spn_dag_file_cache_t* c, spn_path_t path, spn_dag_digest_t digest) {
  spn_dag_file_cache_invalidate(c, path);
  sp_sys_file_meta_t sys = sp_zero;
  spn_try(spn_dag_file_cache_stat(c, path, &sys));

  spn_dag_file_meta_t meta = file_meta_from_sys(sys);
  meta.digest = digest;

  sp_mutex_lock(&c->mutex);
  file_cache_record(c, path, meta);
  sp_mutex_unlock(&c->mutex);
  return SPN_OK;
}

spn_dag_artifact_state_t spn_dag_run_artifact(const spn_dag_run_t* run, spn_dag_artifact_id_t id) {
  sp_assert(id.occupied);
  sp_assert(id.graph == run->g->id);
  return run->artifacts[id.index];
}

typedef struct {
  spn_dag_artifact_t artifact;
  spn_path_t staged;
  spn_dag_artifact_state_t state;
} output_t;

struct si_dag_action_handle {
  spn_dag_run_t* run;
  const output_t* outputs;
  u64 count;
};

struct si_dag_run_state {
  sp_mem_t mem;
  si_da(u32) pending;
  si_da(spn_dag_action_id_t) ready;
  u64 completed;
  spn_path_t scratch;
};

static void progress_wake(spn_dag_run_t* run) {
  if (run->wake) {
    spn_wake_ring(run->wake);
  }
}

static spn_dag_diag_t diag_at(spn_err_t err, const spn_dag_artifact_t* artifact, spn_path_t path) {
  return (spn_dag_diag_t) {
    .err = err,
    .artifact = artifact->id,
    .path = path,
  };
}

static spn_err_t settle_file(spn_dag_run_t* run, spn_path_t path, sp_str_t name, spn_dag_digest_t digest) {
  spn_dag_digest_t existing = sp_zero;
  if (!spn_dag_file_cache_digest(run->files, path, &existing) && spn_dag_digest_equal(existing, digest)) {
    return SPN_OK;
  }
  spn_try(spn_dag_store_materialize(run->store, digest, name, path));
  return spn_dag_file_cache_seed(run->files, path, digest);
}

typedef struct {
  sp_str_t rel;
  sp_fs_kind_t kind;
} extra_entry_t;

static spn_dag_diag_t settle(sp_mem_t mem, spn_dag_run_t* run, output_t* outputs, u64 count) {
  const spn_path_roots_t* roots = run->g->roots;

  sp_for(ot, count) {
    const spn_dag_artifact_t* artifact = &outputs[ot].artifact;
    spn_dag_artifact_state_t* produced = &outputs[ot].state;
    spn_dag_store_touch(run->store, produced->digest);
    if (spn_path_empty(artifact->path)) {
      spn_err_t located = spn_dag_store_locate(run->store, mem, produced->digest, artifact->name, &produced->location);
      if (located) {
        return diag_at(located, artifact, artifact->path);
      }
      continue;
    }

    produced->location = artifact->path;
    switch (artifact->kind) {
      case SPN_DAG_ARTIFACT_KIND_VALUE:
      case SPN_DAG_ARTIFACT_KIND_FILE: {
        spn_err_t err = settle_file(run, artifact->path, artifact->name, produced->digest);
        if (err) {
          return diag_at(err, artifact, artifact->path);
        }
        break;
      }
      case SPN_DAG_ARTIFACT_KIND_TREE: {
        si_da(spn_dag_action_output_t) entries = sp_zero;
        spn_err_t err = spn_dag_tree_entries(run->store, produced->digest, mem, &entries);
        if (err) {
          return diag_at(err, artifact, artifact->path);
        }

        sp_path_t dir = spn_path_at(roots, artifact->path);
        sp_sys_file_meta_t meta = sp_zero;
        if (!sp_sys_get_path_metadata_s(dir.dir, dir.sub, &meta) && meta.kind == SP_FS_KIND_DIR) {
          si_str_ht(bool) keep_files = SP_NULLPTR;
          si_str_ht(bool) keep_dirs = SP_NULLPTR;
          si_da_for(entries, it) {
            si_str_ht_insert(mem, keep_files, entries[it].name, true);
            sp_str_t parent = entries[it].name;
            for (s32 sep = sp_str_find_c8_reverse(parent, '/'); sep != SP_STR_NO_MATCH; sep = sp_str_find_c8_reverse(parent, '/')) {
              parent = sp_str_prefix(parent, sep);
              si_str_ht_insert(mem, keep_dirs, parent, true);
            }
          }

          sp_sys_dir_t handle = sp_zero;
          if (sp_fs_open_dir_at(dir, &handle)) {
            return diag_at(SPN_ERR_DAG_STORE_READ, artifact, artifact->path);
          }
          si_da(extra_entry_t) extra = sp_zero;
          sp_fs_it_t walk = sp_fs_it(mem, handle);
          sp_fs_it_entry_t entry = sp_zero;
          while (sp_fs_it_next(&walk, &entry)) {
            if (entry.kind == SP_FS_KIND_DIR ? si_str_ht_get(keep_dirs, entry.path) : si_str_ht_get(keep_files, entry.path)) {
              continue;
            }
            if (entry.kind == SP_FS_KIND_DIR) {
              sp_fs_it_skip(&walk);
            }
            si_da_push(mem, extra, ((extra_entry_t) { .rel = sp_str_copy(mem, entry.path), .kind = entry.kind }));
          }
          sp_fs_it_deinit(&walk);
          sp_fs_close_dir(handle);
          if (walk.err) {
            return diag_at(SPN_ERR_DAG_STORE_READ, artifact, artifact->path);
          }

          si_da_for(extra, it) {
            spn_path_t path = spn_path_join(mem, artifact->path, extra[it].rel);
            sp_path_t at = spn_path_at(roots, path);
            if (extra[it].kind == SP_FS_KIND_DIR ? sp_fs_remove_dir_at(at) : sp_fs_remove_file_at(at)) {
              return diag_at(SPN_ERR_DAG_STORE_WRITE, artifact, path);
            }
            spn_dag_file_cache_invalidate(run->files, path);
          }
        }
        else if (sp_fs_create_dir_at(dir)) {
          return diag_at(SPN_ERR_DAG_STORE_WRITE, artifact, artifact->path);
        }

        si_da_for(entries, it) {
          spn_path_t path = spn_path_join(mem, artifact->path, entries[it].name);
          spn_dag_store_touch(run->store, entries[it].digest);
          err = settle_file(run, path, entries[it].name, entries[it].digest);
          if (err) {
            return diag_at(err, artifact, path);
          }
        }
        break;
      }
    }
  }
  return (spn_dag_diag_t) sp_zero;
}

static s32 obs_order(const void* a, const void* b) {
  const spn_dag_obs_t* oa = (const spn_dag_obs_t*)a;
  const spn_dag_obs_t* ob = (const spn_dag_obs_t*)b;
  s32 order = spn_path_compare(oa->path, ob->path);
  if (order) {
    return order;
  }
  if (oa->kind != ob->kind) {
    return (s32)oa->kind - (s32)ob->kind;
  }
  return sp_str_compare_alphabetical(oa->filter, ob->filter);
}

static s32 member_order(const void* a, const void* b) {
  return sp_str_compare_alphabetical(((const sp_fs_dir_entry_t*)a)->name, ((const sp_fs_dir_entry_t*)b)->name);
}

static spn_err_t membership_digest(sp_path_t dir, sp_str_t filter, spn_dag_digest_t* digest) {
  sp_mem_arena_marker_t s = sp_mem_begin_scratch();
  spn_err_t err = SPN_OK;

  sp_glob_t* glob = SP_NULLPTR;
  if (!sp_str_empty(filter)) {
    glob = sp_glob_new_str(s.mem, filter);
    if (!glob) {
      err = SPN_ERR_DAG_GLOB;
      goto done;
    }
  }

  si_da(sp_fs_dir_entry_t) members = sp_zero;
  sp_sys_dir_t handle = sp_zero;
  if (!sp_fs_open_dir_at(dir, &handle)) {
    SP_ALIGNED u8 buf [SP_SYS_DIR_MIN_BUF];
    sp_fs_dir_it_t it = sp_fs_dir_it(handle);
    sp_fs_dir_entry_t entry = sp_zero;
    while (sp_fs_dir_it_next(&it, sp_mem_slice(buf, sizeof(buf)), &entry)) {
      if (entry.kind != SP_FS_KIND_DIR && glob && !sp_glob_match(glob, entry.name)) {
        continue;
      }
      si_da_push(s.mem, members, ((sp_fs_dir_entry_t) { .name = sp_str_copy(s.mem, entry.name), .kind = entry.kind }));
    }
    sp_fs_dir_it_close(&it);
    sp_fs_close_dir(handle);
    if (it.err) {
      err = SPN_ERR_DAG_STAT;
      goto done;
    }
  }
  si_da_sort(members, member_order);

  spn_digest_ctx_t ctx = sp_zero;
  spn_digest_init(&ctx);
  spn_dag_hash_str(&ctx, sp_str_lit("spn.dag.enum.v1"));
  spn_dag_hash_u64(&ctx, si_da_size(members));
  si_da_for(members, it) {
    spn_dag_hash_str(&ctx, members[it].name);
    spn_dag_hash_u8(&ctx, (u8)members[it].kind);
  }
  *digest = spn_dag_hash_final(&ctx);

done:
  sp_mem_end_scratch(s);
  return err;
}

static spn_err_t strong_key(spn_dag_run_t* run, spn_dag_digest_t weak, si_da(spn_dag_obs_t) rows, spn_dag_digest_t* strong) {
  const spn_path_roots_t* roots = run->g->roots;
  sp_mem_arena_marker_t s = sp_mem_begin_scratch();
  u32 count = (u32)si_da_size(rows);
  spn_dag_digest_t* digests = sp_alloc_n(s.mem, spn_dag_digest_t, count);

  spn_err_t err = SPN_OK;
  sp_for(it, count) {
    const spn_dag_obs_t* row = &rows[it];
    switch (row->kind) {
      case SPN_DAG_OBS_ENUMERATION: {
        err = membership_digest(spn_path_at(roots, row->path), row->filter, &digests[it]);
        break;
      }
      case SPN_DAG_OBS_ABSENT:
      case SPN_DAG_OBS_FILE: {
        sp_sys_file_meta_t sys = sp_zero;
        sp_err_t stat = file_cache_stat(run->files, row->path, &sys);
        if (stat == SP_ERR_SYS_NOT_FOUND && row->kind == SPN_DAG_OBS_ABSENT) {
          break;
        }
        if (stat) {
          err = SPN_ERR_DAG_STAT;
        }
        else if (sys.kind == SP_FS_KIND_DIR) {
          err = membership_digest(spn_path_at(roots, row->path), sp_str_lit(""), &digests[it]);
        }
        else {
          err = spn_dag_file_cache_digest(run->files, row->path, &digests[it]);
        }
        break;
      }
    }
    if (err) {
      break;
    }
  }
  if (!err) {
    *strong = spn_dag_strong_key(roots, weak, rows, digests, count);
  }
  sp_mem_end_scratch(s);
  return err;
}

spn_path_t si_dag_resolve_input(const si_dag_ctx_t* c, spn_dag_artifact_id_t id) {
  spn_dag_run_t* run = c->handle->run;
  sp_mutex_lock(&run->mutex);
  spn_path_t location = spn_dag_run_artifact(run, id).location;
  sp_mutex_unlock(&run->mutex);
  return location;
}

spn_path_t si_dag_resolve_output(const si_dag_ctx_t* c, spn_dag_artifact_id_t id) {
  sp_for(it, c->handle->count) {
    if (c->handle->outputs[it].artifact.id.index == id.index) {
      return c->handle->outputs[it].staged;
    }
  }
  sp_unreachable_return(sp_zero_s(spn_path_t));
}

sp_path_t si_dag_input_at(const si_dag_ctx_t* c, spn_dag_artifact_id_t id) {
  return spn_path_at(c->roots, si_dag_resolve_input(c, id));
}

sp_path_t si_dag_output_at(const si_dag_ctx_t* c, spn_dag_artifact_id_t id) {
  return spn_path_at(c->roots, si_dag_resolve_output(c, id));
}

spn_path_t si_dag_canonicalize_path(const si_dag_ctx_t* c, spn_path_t path) {
  return file_cache_canonical(c->handle->run->files, path);
}

void si_dag_observe(const si_dag_ctx_t* c, spn_dag_obs_t obs) {
  spn_dag_observe(c->obs, obs);
}

void si_dag_add_warm(const si_dag_ctx_t* c, s64 delta) {
  spn_dag_run_t* run = c->handle->run;
  sp_atomic_u64_add(&run->progress.warm, (u64)delta, SP_ATOMIC_SEQ_CST);
  progress_wake(run);
}

static spn_dag_diag_t execute(sp_mem_t mem, spn_dag_run_t* run, const spn_dag_action_t* action, output_t* outputs, u64 count, spn_dag_digest_t weak, spn_path_t staging) {
  const spn_path_roots_t* roots = run->g->roots;

  sp_for(it, count) {
    outputs[it].staged = spn_path_join(mem, staging, outputs[it].artifact.name);
    if (outputs[it].artifact.kind == SPN_DAG_ARTIFACT_KIND_TREE) {
      sp_fs_create_dir_at(spn_path_at(roots, outputs[it].staged));
    }
  }

  si_dag_action_handle_t handle = { .run = run, .outputs = outputs, .count = count };
  spn_dag_obs_set_t obs = { .table = run->discovery };
  si_dag_ctx_t c = {
    .handle = &handle,
    .roots = roots,
    .scratch = staging,
    .obs = action->kind == SPN_DAG_ACTION_DISCOVERED ? &obs : SP_NULLPTR,
    .children = run->children,
  };
  spn_err_t err = action->execute(&c, action->user_data);
  if (err) {
    return (spn_dag_diag_t) { .err = err };
  }

  sp_for(it, count) {
    const spn_dag_artifact_t* artifact = &outputs[it].artifact;
    sp_path_t output = spn_path_at(roots, outputs[it].staged);
    err = SPN_ERR_DAG_MISSING_OUTPUT;
    sp_sys_file_meta_t meta = sp_zero;
    if (!sp_fs_get_path_metadata_at(output, &meta)) {
      switch (artifact->kind) {
        case SPN_DAG_ARTIFACT_KIND_TREE: {
          err = spn_dag_store_put_tree(run->store, output, &outputs[it].state.digest);
          break;
        }
        case SPN_DAG_ARTIFACT_KIND_VALUE:
        case SPN_DAG_ARTIFACT_KIND_FILE: {
          err = spn_dag_store_put_file(run->store, output, artifact->name, &outputs[it].state.digest);
          break;
        }
      }
    }
    if (err) {
      return diag_at(err, artifact, artifact->path);
    }
  }

  spn_dag_digest_t key = weak;
  bool keyed = true;
  switch (action->kind) {
    case SPN_DAG_ACTION_UNCACHEABLE: {
      return settle(mem, run, outputs, count);
    }
    case SPN_DAG_ACTION_STATIC: {
      break;
    }
    case SPN_DAG_ACTION_DISCOVERED: {
      if (!si_da_empty(obs.rows)) {
        si_da_sort(obs.rows, obs_order);
        u64 unique = 1;
        for (u64 it = 1; it < si_da_size(obs.rows); it++) {
          if (obs_order(&obs.rows[it], &obs.rows[unique - 1])) {
            obs.rows[unique++] = obs.rows[it];
          }
        }
        si_da_head(obs.rows)->size = unique;
      }
      spn_dag_obs_set_put(&obs, weak);
      keyed = !strong_key(run, weak, obs.rows, &key);
      break;
    }
  }

  spn_dag_diag_t diag = settle(mem, run, outputs, count);
  if (diag.err) {
    return diag;
  }

  if (keyed) {
    si_da(spn_dag_action_output_t) recorded = sp_zero;
    sp_for(it, count) {
      si_da_push(mem, recorded, ((spn_dag_action_output_t) {
        .name = outputs[it].artifact.name,
        .digest = outputs[it].state.digest
      }));
    }
    spn_dag_action_cache_put(run->cache, key, recorded, (u32)si_da_size(recorded));
  }
  sp_atomic_s32_add(&run->progress.misses, 1, SP_ATOMIC_SEQ_CST);
  return diag;
}

static spn_err_t begin(spn_dag_run_t* run, sp_mem_t mem, spn_path_t scratch) {
  const spn_dag_t* g = run->g;
  spn_err_t err = spn_dag_file_cache_fence_dir(run->files, scratch);
  if (err) {
    run->diag = (spn_dag_diag_t) { .err = err, .path = scratch };
    return err;
  }

  si_dag_run_state_t* state = sp_alloc_type(mem, si_dag_run_state_t);
  *state = (si_dag_run_state_t) { .mem = mem, .scratch = scratch };

  si_da_for(g->artifacts.entries, i) {
    const spn_dag_artifact_t* artifact = &g->artifacts.entries[i];
    spn_dag_artifact_state_t settled = sp_zero;
    switch (artifact->kind) {
      case SPN_DAG_ARTIFACT_KIND_VALUE: {
        settled.digest = artifact->digest;
        break;
      }
      case SPN_DAG_ARTIFACT_KIND_FILE: {
        if (g->artifacts.producers[i].occupied) {
          break;
        }
        settled.location = artifact->path;
        sp_sys_file_meta_t sys = sp_zero;
        if (spn_dag_file_cache_stat(run->files, artifact->path, &sys) || sys.kind == SP_FS_KIND_DIR || spn_dag_file_cache_digest(run->files, artifact->path, &settled.digest)) {
          run->diag = (spn_dag_diag_t) { .err = SPN_ERR_DAG_MISSING_INPUT, .artifact = artifact->id, .path = artifact->path };
          return SPN_ERR_DAG_MISSING_INPUT;
        }
        break;
      }
      case SPN_DAG_ARTIFACT_KIND_TREE: {
        break;
      }
    }
    run->artifacts[i] = settled;
  }

  sp_atomic_s32_store(&run->progress.total, (s32)si_da_size(g->actions.entries), SP_ATOMIC_SEQ_CST);
  sp_atomic_s32_store(&run->progress.completed, 0, SP_ATOMIC_SEQ_CST);
  sp_atomic_s32_store(&run->progress.hits, 0, SP_ATOMIC_SEQ_CST);
  sp_atomic_s32_store(&run->progress.misses, 0, SP_ATOMIC_SEQ_CST);
  sp_atomic_u64_store(&run->progress.warm, 0, SP_ATOMIC_SEQ_CST);
  progress_wake(run);

  si_da_for(g->actions.entries, i) {
    u32 pending = 0;
    si_da_for_value(g->actions.consumes[i], consumed) {
      if (g->artifacts.producers[consumed.index].occupied) {
        pending++;
      }
    }
    si_da_for_value(g->actions.orders[i], ordered) {
      if (g->artifacts.producers[ordered.index].occupied) {
        pending++;
      }
    }
    si_da_push(mem, state->pending, pending);
    if (!pending) {
      si_da_push(mem, state->ready, g->actions.entries[i].id);
    }
  }

  run->state = state;
  return SPN_OK;
}

spn_err_t spn_dag_run_begin(spn_dag_run_t* run, sp_mem_t mem) {
  const spn_dag_t* g = run->g;
  sp_assert(run->discovery);
  sp_assert(!spn_path_empty(run->scratch));
  sp_assert(si_da_size(g->actions.entries) < (1u << 30));

  si_da_clear(run->artifacts);
  si_da_for(g->artifacts.entries, it) {
    si_da_push(run->mem, run->artifacts, sp_zero_s(spn_dag_artifact_state_t));
  }

  run->diag = spn_dag_validate(g);
  if (run->diag.err) {
    return run->diag.err;
  }

  sp_mem_arena_marker_t s = sp_mem_begin_scratch();
  spn_path_t base = spn_path_join(s.mem, run->scratch, sp_str_lit("run"));
  spn_path_t scratch = sp_zero;
  spn_err_t err = spn_path_stage_dir(run->mem, g->roots, base, sp_str_lit("tmp"), &scratch);
  sp_mem_end_scratch(s);
  if (err) {
    run->diag = (spn_dag_diag_t) { .err = SPN_ERR_DAG_SCRATCH };
    return SPN_ERR_DAG_SCRATCH;
  }

  err = begin(run, mem, scratch);
  if (err) {
    sp_fs_remove_dir_at(spn_path_at(g->roots, scratch));
  }
  return err;
}

spn_dag_action_id_t spn_dag_run_next(spn_dag_run_t* run) {
  si_dag_run_state_t* state = run->state;

  if (!run->diag.err && run->cancel && sp_atomic_s32_load(run->cancel, SP_ATOMIC_SEQ_CST)) {
    run->diag = (spn_dag_diag_t) { .err = SPN_ERR_DAG_CANCELLED };
  }

  if (run->diag.err || si_da_empty(state->ready)) {
    return (spn_dag_action_id_t) sp_zero;
  }
  spn_dag_action_id_t id = *si_da_back(state->ready);
  si_da_pop(state->ready);
  return id;
}

spn_dag_diag_t spn_dag_run_step(spn_dag_run_t* run, spn_dag_action_id_t id) {
  sp_mem_arena_marker_t s = sp_mem_begin_scratch();

  sp_mutex_lock(&run->mutex);
  spn_dag_action_t action = spn_dag_find_action(run->g, id);
  si_da(spn_dag_artifact_id_t) produces = run->g->actions.produces[id.index];
  spn_dag_digest_t weak = spn_dag_weak_key(run->g, run->artifacts, id);
  u64 count = si_da_size(produces);
  output_t* outputs = sp_alloc_n(s.mem, output_t, count);
  sp_for(it, count) {
    outputs[it].artifact = spn_dag_find_artifact(run->g, produces[it]);
  }
  spn_path_t scratch = run->state->scratch;
  sp_mutex_unlock(&run->mutex);

  spn_dag_digest_t key = weak;
  bool keyed = false;
  if (!run->force) {
    switch (action.kind) {
      case SPN_DAG_ACTION_STATIC: {
        keyed = true;
        break;
      }
      case SPN_DAG_ACTION_DISCOVERED: {
        spn_dag_pathset_t stored = sp_zero;
        keyed = spn_dag_obs_table_get(run->discovery, weak, &stored) && !strong_key(run, weak, stored.obs, &key);
        break;
      }
      case SPN_DAG_ACTION_UNCACHEABLE: {
        break;
      }
    }
  }

  bool hit = false;
  if (keyed) {
    spn_dag_action_entry_t entry = sp_zero;
    bool present = spn_dag_action_cache_get(run->cache, key, &entry);
    hit = present && si_da_size(entry.outputs) == count;
    if (hit) {
      si_da_for(entry.outputs, it) {
        if (!sp_str_equal(entry.outputs[it].name, outputs[it].artifact.name)) {
          hit = false;
          break;
        }
      }
    }
    if (hit) {
      si_da_for(entry.outputs, it) {
        outputs[it].state.digest = entry.outputs[it].digest;
      }
      hit = !settle(s.mem, run, outputs, count).err;
    }
    if (present && !hit) {
      spn_dag_action_cache_remove(run->cache, key);
    }
  }

  spn_dag_diag_t diag = sp_zero;
  if (hit) {
    sp_atomic_s32_add(&run->progress.hits, 1, SP_ATOMIC_SEQ_CST);
  }
  else {
    spn_path_t staging = spn_path_join(s.mem, scratch, sp_fmt(s.mem, "{}", sp_fmt_uint(id.index)).value);
    sp_path_t dir = spn_path_at(run->g->roots, staging);
    diag = sp_fs_create_dir_at(dir)
      ? (spn_dag_diag_t) { .err = SPN_ERR_DAG_SCRATCH }
      : execute(s.mem, run, &action, outputs, count, weak, staging);
    diag.action = id;
    sp_fs_remove_dir_at(dir);
  }

  sp_mutex_lock(&run->mutex);
  if (diag.err) {
    diag.path = spn_path_copy(run->mem, diag.path);
  }
  else {
    sp_for(it, count) {
      run->artifacts[outputs[it].artifact.id.index] = (spn_dag_artifact_state_t) {
        .digest = outputs[it].state.digest,
        .location = spn_path_copy(run->mem, outputs[it].state.location),
      };
    }
  }
  sp_mutex_unlock(&run->mutex);
  sp_mem_end_scratch(s);
  return diag;
}

void si_dag_run_complete(spn_dag_run_t* run, spn_dag_action_id_t id, spn_dag_diag_t diag) {
  si_dag_run_state_t* state = run->state;

  if (run->diag.err) {
    return;
  }
  if (diag.err) {
    run->diag = diag;
    return;
  }

  if (run->build) {
    const spn_dag_t* g = run->g;
    u64 artifacts = si_da_size(g->artifacts.entries);
    u64 actions = si_da_size(g->actions.entries);

    sp_mutex_lock(&run->mutex);
    spn_err_t err = si_expand(run->build, id);
    for (u64 it = artifacts; it < si_da_size(g->artifacts.entries); it++) {
      si_da_push(run->mem, run->artifacts, sp_zero_s(spn_dag_artifact_state_t));
    }
    sp_mutex_unlock(&run->mutex);
    if (err) {
      run->diag = (spn_dag_diag_t) { .err = err, .action = id };
      return;
    }

    for (u64 it = actions; it < si_da_size(g->actions.entries); it++) {
      si_da_push(state->mem, state->pending, 0);
    }
    for (u64 it = artifacts; it < si_da_size(g->artifacts.entries); it++) {
      si_da_for_value(g->artifacts.consumers[it], consumer) {
        state->pending[consumer.index]++;
      }
    }
    for (u64 it = actions; it < si_da_size(g->actions.entries); it++) {
      if (!state->pending[it]) {
        si_da_push(state->mem, state->ready, g->actions.entries[it].id);
      }
    }
    sp_atomic_s32_add(&run->progress.total, (s32)(si_da_size(g->actions.entries) - actions), SP_ATOMIC_SEQ_CST);
  }

  state->completed++;
  sp_atomic_s32_add(&run->progress.completed, 1, SP_ATOMIC_SEQ_CST);
  progress_wake(run);

  si_da_for_value(run->g->actions.produces[id.index], produced) {
    si_da_for_value(run->g->artifacts.consumers[produced.index], consumer) {
      if (!--state->pending[consumer.index]) {
        si_da_push(state->mem, state->ready, consumer);
      }
    }
  }
}

spn_err_t spn_dag_run_end(spn_dag_run_t* run) {
  si_dag_run_state_t* state = run->state;
  if (!run->diag.err && state->completed != si_da_size(run->g->actions.entries)) {
    run->diag = (spn_dag_diag_t) { .err = SPN_ERR_DAG_STALLED };
  }
  sp_fs_remove_dir_at(spn_path_at(run->g->roots, state->scratch));
  run->state = SP_NULLPTR;
  return run->diag.err;
}

typedef struct {
  spn_dag_run_t* run;
  spn_dag_action_id_t id;
  spn_dag_diag_t diag;
} job_t;

static void on_job(void* data) {
  job_t* job = (job_t*)data;
  job->diag = spn_dag_run_step(job->run, job->id);
}

spn_err_t spn_dag_run(spn_dag_run_t* run, spn_thread_pool_t* pool) {
  sp_mem_arena_marker_t s = sp_mem_begin_scratch();
  spn_err_t err = spn_dag_run_begin(run, s.mem);
  if (err) {
    sp_mem_end_scratch(s);
    return err;
  }

  u32 running = 0;
  while (true) {
    for (spn_dag_action_id_t id = spn_dag_run_next(run); id.occupied; id = spn_dag_run_next(run)) {
      job_t* job = sp_alloc_type(s.mem, job_t);
      *job = (job_t) { .run = run, .id = id };
      running++;
      spn_thread_pool_submit(pool, (spn_thread_pool_job_t) { .fn = on_job, .data = job });
    }
    if (!running) {
      break;
    }
    const job_t* job = (const job_t*)spn_thread_pool_poll(pool).data;
    running--;
    si_dag_run_complete(run, job->id, job->diag);
  }

  err = spn_dag_run_end(run);
  sp_mem_end_scratch(s);
  return err;
}
