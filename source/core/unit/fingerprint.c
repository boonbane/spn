#include "unit/unit.h"

#include "hash/digest/digest.h"
#include "hash_table/hash_table.h"
#include "str/str.h"
#include "profile/types.h"
#include "toolchain/sdk.h"
#include "when/when.h"

typedef struct {
  sp_hash_t name;
  sp_hash_t commit;
  sp_hash_t options;
  sp_hash_t deps;
  sp_hash_t patches;
  spn_semver_t version;
  spn_mode_t mode;
  spn_opt_level_t opt;
  spn_strip_t strip;
  spn_sanitizer_set_t sanitizers;
  spn_linking_t linking;
  spn_c_standard_t standard;
  spn_triple_t target;
  sp_hash_t sdk;
  sp_hash_t spelling;
  struct {
    sp_hash_t flags;
    sp_hash_t link_flags;
  } exceptions;
  sp_hash_t platform;
  struct {
    sp_hash_t name;
    sp_hash_t cc;
    sp_hash_t cxx;
    sp_hash_t ar;
    sp_hash_t identity;
    spn_ld_family_t ld;
    sp_hash_t link_args;
  } toolchain;
} fingerprint_input_t;

// The resolved non-default option set: distinct option sets get distinct
// store paths, while default flips ride the manifest commit hash instead
static sp_hash_t hash_options(spn_resolved_options_t options) {
  sp_hash_t hash = 0;
  si_da_for(options, it) {
    spn_resolved_option_t* option = &options[it];
    if (option->is_default) {
      continue;
    }
    sp_hash_t parts [] = {
      hash,
      spn_digest_hash_str(option->name.str),
      (sp_hash_t)option->value.kind,
      option->value.kind == SPN_OPTION_VALUE_STR ? spn_digest_hash_str(option->value.str) : (sp_hash_t)option->value.b,
    };
    hash = spn_digest_hash_combine(parts, sp_carr_len(parts));
  }
  return hash;
}

static sp_hash_t hash_arg(spn_arg_t arg) {
  sp_hash_t parts [] = { spn_digest_hash_str(arg.prefix), (sp_hash_t)arg.path.root, spn_digest_hash_str(arg.path.sub), spn_digest_hash_str(arg.suffix) };
  return spn_digest_hash_combine(parts, sp_carr_len(parts));
}

static sp_hash_t hash_strs(si_da(sp_str_t) strs) {
  sp_hash_t hash = 0;
  si_da_for(strs, it) {
    sp_hash_t parts [] = { hash, spn_digest_hash_str(strs[it]) };
    hash = spn_digest_hash_combine(parts, sp_carr_len(parts));
  }
  return hash;
}

static sp_hash_t hash_push(sp_hash_t hash, sp_hash_t value) {
  sp_hash_t parts [] = { hash, value };
  return spn_digest_hash_combine(parts, sp_carr_len(parts));
}

static sp_hash_t hash_frameworks(sp_hash_t hash, si_da(spn_gated_requirement_t) requires) {
  sp_mem_arena_marker_t scratch = sp_mem_begin_scratch();
  si_da_for_ptr(requires, entry) {
    if (entry->kind != SPN_REQUIREMENT_FRAMEWORK) {
      continue;
    }
    hash = hash_push(hash, spn_digest_hash_str(entry->name));
    hash = hash_push(hash, spn_digest_hash_str(spn_when_to_str(scratch.mem, &entry->when)));
  }
  sp_mem_end_scratch(scratch);
  return hash;
}

static sp_hash_t hash_platform(const si_pkg_info_t* manifest, const spn_profile_info_t* profile) {
  sp_hash_t hash = 0;

  switch (profile->target.os) {
    case SPN_OS_MACOS: {
      hash = hash_push(hash, spn_digest_hash(&manifest->macos.min_os, sizeof(manifest->macos.min_os)));
      hash = hash_frameworks(hash, manifest->requires);
      hash = hash_frameworks(hash, manifest->publish.requires);
      si_om_for(manifest->targets, it) {
        si_target_info_t* target = si_om_at(manifest->targets, it);
        hash = hash_push(hash, spn_digest_hash_str(target->name.str));
        hash = hash_push(hash, (sp_hash_t)target->kind);
        hash = hash_push(hash, spn_digest_hash(&target->macos.min_os, sizeof(target->macos.min_os)));
        hash = hash_frameworks(hash, target->requires);
      }
      break;
    }
    case SPN_OS_WINDOWS: {
      si_om_for(manifest->targets, it) {
        si_target_info_t* target = si_om_at(manifest->targets, it);
        if (target->windows.subsystem == SPN_WIN_SUBSYSTEM_NONE) continue;
        hash = hash_push(hash, spn_digest_hash_str(target->name.str));
        hash = hash_push(hash, (sp_hash_t)target->kind);
        hash = hash_push(hash, (sp_hash_t)target->windows.subsystem);
      }
      break;
    }
    case SPN_OS_LINUX:
    case SPN_OS_WASI:
    case SPN_OS_FREESTANDING:
    case SPN_OS_NONE: {
      break;
    }
  }

  return hash;
}

typedef struct {
  sp_hash_t hash;
  u32 kind;
  u32 public;
} fingerprint_edge_t;

static s32 sort_fingerprint_edges(const void* a, const void* b) {
  const fingerprint_edge_t* lhs = (const fingerprint_edge_t*)a;
  const fingerprint_edge_t* rhs = (const fingerprint_edge_t*)b;
  if (lhs->hash != rhs->hash) return lhs->hash < rhs->hash ? -1 : 1;
  if (lhs->kind != rhs->kind) return lhs->kind < rhs->kind ? -1 : 1;
  if (lhs->public != rhs->public) return lhs->public < rhs->public ? -1 : 1;
  return 0;
}

sp_hash_t spn_unit_fingerprint(spn_units_t* u, spn_build_unit_t* build, const spn_resolved_pkg_t* resolved) {
  spn_pkg_unit_id_t uid = { .pkg = resolved->id, .build = build->id };
  sp_hash_t* memo = si_ht_getp(u->fingerprints, uid);
  if (memo) {
    return *memo;
  }

  const si_pkg_info_t* manifest = resolved->manifest;

  fingerprint_input_t fingerprint = sp_zero;
  fingerprint.name = spn_digest_hash_str(manifest->name.str);
  fingerprint.options = hash_options(resolved->options.values);
  fingerprint.version = manifest->version;
  if (manifest->upstream.kind == SPN_PKG_ROOT_GIT) {
    fingerprint.commit = spn_digest_hash_str(manifest->upstream.git.rev);
  }
  if (resolved->origin.source.kind == SPN_PKG_ROOT_GIT) {
    fingerprint.patches = resolved->origin.source.git.patches.hash;
  }
  if (!si_da_empty(resolved->edges)) {
    sp_mem_arena_marker_t scratch = sp_mem_begin_scratch();
    si_da(fingerprint_edge_t) edges = sp_zero;
    si_da_for(resolved->edges, it) {
      const spn_resolved_pkg_t* dep = sp_ht_getp(u->resolve, resolved->edges[it].id);
      sp_assert(dep);
      si_da_push(scratch.mem, edges, ((fingerprint_edge_t) {
        .hash = spn_unit_fingerprint(u, build, dep),
        .kind = (u32)resolved->edges[it].kind,
        .public = (u32)resolved->edges[it].public,
      }));
    }
    si_da_sort(edges, sort_fingerprint_edges);
    fingerprint.deps = spn_digest_hash(edges, si_da_size(edges) * sizeof(fingerprint_edge_t));
    sp_mem_end_scratch(scratch);
  }

  spn_toolchain_info_t* toolchain = build->toolchain->info;

  fingerprint.mode = build->profile.mode;
  fingerprint.opt = build->profile.opt;
  fingerprint.strip = build->profile.strip;
  fingerprint.sanitizers = build->profile.sanitizers;
  fingerprint.linking = build->profile.linking;
  if (resolved->profile_dep && !sp_opt_is_null(resolved->profile_dep->kind)) {
    fingerprint.linking.linkage = resolved->profile_dep->kind.value;
  }
  fingerprint.standard = build->profile.standard;
  fingerprint.target = build->profile.target;
  fingerprint.sdk = spn_sdk_hash(&build->profile.sdk);
  fingerprint.spelling = spn_digest_hash_str(build->profile.spelling);
  fingerprint.exceptions.flags = hash_strs(build->profile.exceptions.flags);
  fingerprint.exceptions.link_flags = hash_strs(build->profile.exceptions.link_flags);
  fingerprint.platform = hash_platform(manifest, &build->profile);
  fingerprint.toolchain.name = spn_digest_hash_str(toolchain->name.str);
  fingerprint.toolchain.cc = hash_arg(toolchain->compiler.program);
  fingerprint.toolchain.ar = hash_arg(toolchain->archiver.program);
  fingerprint.toolchain.cxx = hash_arg(toolchain->cxx.program);
  fingerprint.toolchain.ld = build->profile.linker;
  fingerprint.toolchain.link_args = hash_strs(toolchain->link_args);
  fingerprint.toolchain.identity = build->toolchain->identity;

  sp_hash_t hash = spn_digest_hash(&fingerprint, sizeof(fingerprint));
  si_ht_insert(u->mem, u->fingerprints, uid, hash);
  return hash;
}

sp_str_t spn_unit_fingerprint_str(sp_mem_t mem, sp_hash_t fingerprint) {
  return sp_fmt(mem, "{:0>16x}", sp_fmt_uint(fingerprint)).value;
}
