#include "profile/profile.h"
#include "ctx/types.h"
#include "error/error.h"
#include "core/types.h"
#include "enum/enum.h"
#include "macro/macro.h"
#include "intern/intern.h"
#include "pkg/types.h"
#include "project/types.h"
#include "spn/core.h"
#include "toolchain/toolchain.h"
#include "triple/triple.h"
#include "when/when.h"

sp_str_t spn_profile_build_dir(sp_mem_t mem, const spn_profile_info_t* profile) {
  if (!profile->targeted) {
    return profile->name.str;
  }
  return sp_fs_join_path(mem, spn_triple_to_str(mem, profile->target), profile->name.str);
}

static const spn_when_clause_t* find_clause(spn_when_t set, sp_str_t key) {
  si_da_for(set.clauses, it) {
    if (sp_str_equal(set.clauses[it].key, key)) {
      return &set.clauses[it];
    }
  }
  return SP_NULLPTR;
}

static spn_when_t overlay_options(sp_mem_t mem, spn_when_t base, spn_when_t over) {
  spn_when_t merged = sp_zero;
  si_da_for(base.clauses, it) {
    const spn_when_clause_t* replacement = find_clause(over, base.clauses[it].key);
    si_da_push(mem, merged.clauses, replacement ? *replacement : base.clauses[it]);
  }
  si_da_for(over.clauses, it) {
    if (!find_clause(base, over.clauses[it].key)) {
      si_da_push(mem, merged.clauses, over.clauses[it]);
    }
  }
  return merged;
}

static void overlay_profile(sp_mem_t mem, spn_profile_info_t* to, const spn_profile_info_t* from) {
  if (from->toolchain.kind) {
    to->toolchain = from->toolchain;
  }
  if (from->static_deps_set) {
    to->static_deps = from->static_deps;
    to->static_deps_set = true;
  }
  if (from->request.runtime) {
    to->request.runtime = from->request.runtime;
  }
  if (from->request.libc) {
    to->request.libc = from->request.libc;
  }
  if (from->standard) {
    to->standard = from->standard;
  }
  if (from->mode) {
    to->mode = from->mode;
  }
  if (from->opt) {
    to->opt = from->opt;
  }
  if (from->strip) {
    to->strip = from->strip;
  }
  if (from->sanitizers_set || from->sanitizers) {
    to->sanitizers = from->sanitizers;
    to->sanitizers_set = true;
  }
  if (from->emit_set) {
    to->emit = from->emit;
    to->emit_set = true;
  }
  if (from->target.os) {
    to->target.os = from->target.os;
    to->target.abi = from->target.abi;
  }
  else if (from->target.abi) {
    to->target.abi = from->target.abi;
  }
  if (from->target.arch) {
    to->target.arch = from->target.arch;
  }
  if (!sp_str_empty(from->msvc.toolset)) {
    to->msvc.toolset = from->msvc.toolset;
  }
  if (!sp_str_empty(from->msvc.sdk)) {
    to->msvc.sdk = from->msvc.sdk;
  }
  if (!si_da_empty(from->options.clauses)) {
    to->options = overlay_options(mem, to->options, from->options);
  }
  if (!si_om_empty(from->config)) {
    spn_pkg_config_map_t config = sp_zero;
    si_om_for(to->config, it) {
      const spn_pkg_config_t* base = si_om_at(to->config, it);
      const spn_pkg_config_t* over = si_om_get(from->config, base->name.id);
      si_om_insert(mem, config, base->name.id, over ? ((spn_pkg_config_t) {
        .name = base->name,
        .kind = sp_opt_is_null(over->kind) ? base->kind : over->kind,
        .options = overlay_options(mem, base->options, over->options),
        .defaults = sp_opt_is_null(over->defaults) ? base->defaults : over->defaults,
      }) : *base);
    }
    si_om_for(from->config, it) {
      const spn_pkg_config_t* over = si_om_at(from->config, it);
      si_om_insert(mem, config, over->name.id, *over);
    }
    to->config = config;
  }
}

static spn_mode_t builtin_mode(sp_str_t name) {
  if (sp_str_equal_cstr(name, "release")) {
    return SPN_MODE_RELEASE;
  }
  if (sp_str_equal_cstr(name, "debug")) {
    return SPN_MODE_DEBUG;
  }
  return SPN_MODE_NONE;
}

static bool is_builtin(sp_str_t name) {
  return sp_str_equal_cstr(name, "default") || builtin_mode(name) != SPN_MODE_NONE;
}

static const spn_profile_decl_t* find_decl(spn_profile_map_t profiles, spn_profile_id_t id) {
  spn_profile_decl_t** slot = si_om_getp(profiles, id);
  return slot ? *slot : SP_NULLPTR;
}

static sp_str_t pick(spn_gated_list_t candidates, spn_when_env_t* env) {
  si_da_for(candidates, it) {
    if (spn_when_eval(&candidates[it].when, env)) {
      return candidates[it].value;
    }
  }
  return sp_str_lit("");
}

static spn_profile_info_t evaluate(const spn_profile_decl_t* decl, spn_when_env_t* env) {
  return (spn_profile_info_t) {
    .toolchain = spn_toolchain_ref_from_str(pick(decl->toolchain, env)),
    .target = {
      .arch = decl->arch,
      .os = decl->os,
      .abi = spn_abi_from_str(pick(decl->abi, env)),
    },
    .request = {
      .runtime = spn_runtime_from_str(pick(decl->runtime, env)),
      .libc = spn_runtime_from_str(pick(decl->libc, env)),
    },
    .standard = spn_c_standard_from_str(pick(decl->standard, env)),
    .mode = spn_mode_from_str(pick(decl->mode, env)),
    .opt = spn_opt_level_from_str(pick(decl->opt, env)),
    .strip = spn_strip_from_str(pick(decl->strip, env)),
    .sanitizers = decl->sanitizers,
    .sanitizers_set = decl->sanitizers_set,
    .emit = decl->emit,
    .emit_set = decl->emit_set,
    .static_deps = decl->static_deps,
    .static_deps_set = decl->static_deps_set,
    .options = decl->options,
    .config = decl->config,
    .msvc = decl->msvc,
  };
}

static spn_profile_info_t override_to_info(const spn_profile_override_t* override, spn_triple_t target) {
  return (spn_profile_info_t) {
    .toolchain = spn_toolchain_ref_from_str(override->toolchain),
    .mode = override->mode,
    .opt = override->opt,
    .sanitizers = override->sanitizers,
    .sanitizers_set = override->sanitizers_set,
    .target = target,
    .msvc = override->msvc,
  };
}

static void push_abi(spn_abi_list_t* list, spn_abi_t abi) {
  sp_for(it, list->count) {
    if (list->items[it] == abi) {
      return;
    }
  }
  list->items[list->count++] = abi;
}

spn_err_t si_profile_query(const spn_profile_info_t* profile, spn_triple_t host, spn_toolchain_query_t* query) {
  *query = (spn_toolchain_query_t) {
    .toolchain = profile->toolchain,
    .target = profile->target,
    .sanitizers = profile->sanitizers,
    .msvc = profile->msvc,
  };

  spn_abi_list_t abis = sp_zero;
  if (profile->target.abi) {
    push_abi(&abis, profile->target.abi);
  }
  else {
    sp_assert(profile->target.arch == host.arch && profile->target.os == host.os);
    if (profile->target.os == SPN_OS_LINUX) {
      push_abi(&abis, host.abi);
    }
    const spn_abi_t* completions = SP_NULLPTR;
    u32 count = spn_os_completions(profile->target.arch, profile->target.os, &completions);
    sp_for(it, count) {
      push_abi(&abis, completions[it]);
    }
  }

  spn_err_refusal_t refused [SPN_ABI_COUNT] = sp_zero;
  u32 refusals = 0;
  sp_for(it, abis.count) {
    spn_toolchain_candidate_t candidate = { .triple = { profile->target.arch, profile->target.os, abis.items[it] } };
    spn_linking_refusal_t refusal = si_ld_linkings(candidate.triple, profile->request, profile->demand, &candidate.linkings);
    if (refusal) {
      refused[refusals++] = (spn_err_refusal_t) { .triple = candidate.triple, .reason = refusal };
      continue;
    }
    query->candidates.items[query->candidates.count++] = candidate;
  }

  if (!query->candidates.count) {
    sp_da(spn_err_refusal_t) list = sp_da_new(spn.events->mem, spn_err_refusal_t);
    sp_for(it, refusals) {
      sp_da_push(list, refused[it]);
    }
    return spn_err_emit(&spn, (spn_err_union_t) {
      .kind = SPN_ERR_PROFILE_LINKING,
      .profile = { .name = profile->name.str, .target = profile->target, .refusals = list },
    });
  }

  if (profile->target.os == SPN_OS_LINUX) {
    spn_toolchain_candidates_t ordered = sp_zero;
    sp_for(it, query->candidates.count) {
      spn_toolchain_candidate_t candidate = query->candidates.items[it];
      if (candidate.triple.abi == SPN_ABI_MUSL && candidate.linkings.items[0].libc == SPN_RUNTIME_STATIC) {
        ordered.items[ordered.count++] = candidate;
      }
    }
    sp_for(it, query->candidates.count) {
      spn_toolchain_candidate_t candidate = query->candidates.items[it];
      if (candidate.triple.abi != SPN_ABI_MUSL || candidate.linkings.items[0].libc != SPN_RUNTIME_STATIC) {
        ordered.items[ordered.count++] = candidate;
      }
    }
    query->candidates = ordered;
  }
  return SPN_OK;
}

void si_profile_finalize(spn_profile_info_t* profile, const spn_toolchain_selection_t* selection) {
  profile->target.abi = selection->row.triple.abi;
  profile->driver = selection->toolchain->driver;
  profile->linker = selection->toolchain->lld ? SPN_LD_FAMILY_LLD : si_ld_native(selection->toolchain->driver, selection->row.triple);
  profile->sdk = selection->sdk;
  profile->spelling = selection->row.spelling;
  profile->exceptions = selection->row.exceptions;
  profile->staged = selection->staged;
  profile->libc.some = spn_sdk_libc(si_toolchain_driver_caps(profile->driver), &profile->sdk, &profile->libc.value);
  profile->linking = selection->linking;
}

static const spn_os_t oses [] = { SPN_OS_LINUX, SPN_OS_WINDOWS, SPN_OS_MACOS, SPN_OS_WASI, SPN_OS_FREESTANDING };

static void push_os_triples(sp_da(spn_triple_t)* triples, spn_arch_t arch, spn_os_t os) {
  const spn_abi_t* abis = SP_NULLPTR;
  u32 count = spn_os_abis(arch, os, &abis);
  sp_for(it, count) {
    sp_da_push(*triples, ((spn_triple_t) { .arch = arch, .os = os, .abi = abis[it] }));
  }
}

spn_err_t si_profile_resolve(sp_mem_t mem, const spn_profile_override_t* override, spn_triple_t host, const spn_project_t* project, spn_profile_info_t* result) {
  spn_triple_t requested = override->triple;
  if (!sp_str_empty(override->target)) {
    spn_triple_scan_t scan = spn_triple_scan(override->target);
    if (scan.invalid) {
      sp_mem_t mem = spn.events->mem;
      spn_err_triple_parse_t err = {
        .value = sp_str_copy(mem, override->target),
        .segment = scan.invalid,
        .text = sp_str_copy(mem, scan.text),
        .parsed = scan.triple,
      };
      switch (scan.invalid) {
        case SPN_TRIPLE_SEGMENT_ARCH: {
          err.archs = sp_da_new(mem, spn_arch_t);
          sp_carr_for(oses, it) {
            const spn_arch_t* archs = SP_NULLPTR;
            u32 count = spn_os_archs(oses[it], &archs);
            sp_for(at, count) {
              bool listed = false;
              sp_da_for(err.archs, known) {
                listed |= err.archs[known] == archs[at];
              }
              if (!listed) {
                sp_da_push(err.archs, archs[at]);
              }
            }
          }
          break;
        }
        case SPN_TRIPLE_SEGMENT_OS: {
          err.oses = sp_da_new(mem, spn_os_t);
          sp_carr_for(oses, it) {
            sp_da_push(err.oses, oses[it]);
          }
          break;
        }
        case SPN_TRIPLE_SEGMENT_ABI: {
          err.abis = sp_da_new(mem, spn_abi_t);
          const spn_abi_t* abis = SP_NULLPTR;
          u32 count = spn_os_abis(scan.triple.arch, scan.triple.os, &abis);
          sp_for(it, count) {
            sp_da_push(err.abis, abis[it]);
          }
          break;
        }
        case SPN_TRIPLE_SEGMENT_EXTRA: {
          break;
        }
        case SPN_TRIPLE_SEGMENT_NONE: {
          sp_unreachable_case();
        }
      }
      return spn_err_emit(&spn, (spn_err_union_t) {
        .kind = SPN_ERR_TRIPLE_INVALID,
        .triple_parse = err,
      });
    }
    requested = spn_triple_merge(scan.triple, override->triple);
  }

  sp_intern_str_t name = sp_zero;
  if (!sp_str_empty(override->name)) {
    name = spn_intern(override->name);
  } else if (override->mode == SPN_MODE_RELEASE) {
    name = spn_intern_cstr("release");
  } else {
    name = spn_intern_cstr("debug");
  }

  sp_str_for_it(name.str, it) {
    switch (it.c) {
      case '/':
      case '\\': {
        return spn_err_emit(&spn, (spn_err_union_t) {
          .kind = SPN_ERR_PROFILE_INVALID,
          .profile = { .name = name.str },
        });
      }
      default: {
        break;
      }
    }
  }

  spn_triple_t collision = sp_zero;
  if (spn_triple_parse(name.str, &collision) == SPN_OK) {
    return spn_err_emit(&spn, (spn_err_union_t) {
      .kind = SPN_ERR_PROFILE_INVALID,
      .profile = { .name = name.str },
    });
  }


  const spn_profile_decl_t* selected = find_decl(project->profiles, name.id);
  if (!selected && !is_builtin(name.str)) {
    return spn_err_emit(&spn, (spn_err_union_t) {
      .kind = SPN_ERR_PROFILE_UNDEFINED,
      .profile = { .name = name.str },
    });
  }

  spn_profile_decl_t none = sp_zero;
  const spn_profile_decl_t* base = find_decl(project->profiles, spn_intern_lit("default").id);
  base = base ? base : &none;
  selected = selected ? selected : &none;

  spn_triple_t platform = { .arch = host.arch, .os = host.os };

  platform = spn_triple_merge(platform, (spn_triple_t) { .arch = base->arch, .os = base->os });
  platform = spn_triple_merge(platform, (spn_triple_t) { .arch = selected->arch, .os = selected->os });
  platform = spn_triple_merge(platform, (spn_triple_t) { .arch = requested.arch, .os = requested.os });

  sp_mem_arena_marker_t scratch = sp_mem_begin_scratch();
  spn_when_env_t env;
  spn_when_env_init(scratch.mem, &env);
  spn_when_env_set_platform(&env, platform.os, platform.arch);
  spn_profile_info_t from_base = evaluate(base, &env);
  spn_profile_info_t from_selected = evaluate(selected, &env);
  sp_mem_end_scratch(scratch);

  spn_profile_info_t builtin = { .mode = builtin_mode(name.str) };
  spn_profile_info_t lifted = override_to_info(override, requested);
  spn_profile_info_t merged = {
    .toolchain = { .kind = SPN_TOOLCHAIN_REF_AUTO },
    .standard = SPN_C11,
    .mode = SPN_MODE_DEBUG,
  };
  overlay_profile(mem, &merged, &from_base);
  overlay_profile(mem, &merged, &builtin);
  overlay_profile(mem, &merged, &from_selected);
  overlay_profile(mem, &merged, &lifted);

  bool targeted = merged.target.arch || merged.target.os || merged.target.abi;

  if (!merged.opt) {
    merged.opt = merged.mode == SPN_MODE_RELEASE ? SPN_OPT_LEVEL_2 : SPN_OPT_LEVEL_0;
  }
  if (!merged.strip) {
    merged.strip = merged.mode == SPN_MODE_RELEASE ? SPN_STRIP_DEBUGINFO : SPN_STRIP_NONE;
  }

  spn_triple_t pinned = { .arch = platform.arch, .os = platform.os, .abi = merged.target.abi };
  spn_triple_t full = sp_zero;
  switch (spn_triple_entry(pinned, &full)) {
    case SPN_TRIPLE_ENTRY_OK: {
      pinned = full;
      break;
    }
    case SPN_TRIPLE_ENTRY_MISSING_ABI: {
      // @spader If you're crossing, we never want to infer. You're already crossing, just
      // be explicit about what you're crossing for.
      if (pinned.arch != host.arch || pinned.os != host.os) {
        sp_da(spn_triple_t) targets = sp_da_new(spn.events->mem, spn_triple_t);
        push_os_triples(&targets, pinned.arch, pinned.os);
        return spn_err_emit(&spn, (spn_err_union_t) {
          .kind = SPN_ERR_TARGET_ABI,
          .profile = { .name = name.str, .target = pinned, .targets = targets },
        });
      }
      break;
    }
    case SPN_TRIPLE_ENTRY_FOREIGN_ARCH: {
      sp_da(spn_triple_t) targets = sp_da_new(spn.events->mem, spn_triple_t);
      sp_carr_for(oses, it) {
        const spn_arch_t* archs = SP_NULLPTR;
        u32 count = spn_os_archs(oses[it], &archs);
        sp_for(at, count) {
          if (archs[at] == pinned.arch) {
            push_os_triples(&targets, pinned.arch, oses[it]);
          }
        }
      }
      return spn_err_emit(&spn, (spn_err_union_t) {
        .kind = SPN_ERR_PROFILE_ARCH,
        .profile = { .name = name.str, .target = pinned, .targets = targets },
      });
    }
    case SPN_TRIPLE_ENTRY_FOREIGN_ABI: {
      sp_da(spn_triple_t) targets = sp_da_new(spn.events->mem, spn_triple_t);
      push_os_triples(&targets, pinned.arch, pinned.os);
      return spn_err_emit(&spn, (spn_err_union_t) {
        .kind = SPN_ERR_PROFILE_ABI,
        .profile = { .name = name.str, .target = pinned, .targets = targets },
      });
    }
    case SPN_TRIPLE_ENTRY_MISSING_ARCH:
    case SPN_TRIPLE_ENTRY_MISSING_OS: {
      sp_unreachable_case();
    }
  }

  merged.request.linkage = merged.static_deps ? SPN_LIB_KIND_STATIC : SPN_LIB_KIND_NONE;

  bool shared = false;
  si_om_for(merged.config, it) {
    const spn_pkg_config_t* config = si_om_at(merged.config, it);
    shared |= !sp_opt_is_null(config->kind) && config->kind.value == SPN_LIB_KIND_SHARED;
  }
  si_om_for(project->package.targets, it) {
    const si_target_info_t* target = si_om_at(project->package.targets, it);
    shared |= target->kind == SPN_TARGET_KIND_LIB && target->linkages.shared && (merged.emit.shared || !target->linkages.static_lib);
  }

  *result = (spn_profile_info_t) {
    .id          = name.id,
    .name        = name,
    .toolchain   = merged.toolchain,
    .target      = pinned,
    .request     = merged.request,
    .demand      = shared ? SPN_LIB_KIND_SHARED : SPN_LIB_KIND_NONE,
    .standard    = merged.standard,
    .mode        = merged.mode,
    .opt         = merged.opt,
    .strip       = merged.strip,
    .sanitizers  = merged.sanitizers,
    .emit        = merged.emit,
    .options     = merged.options,
    .config      = merged.config,
    .targeted    = targeted,
    .msvc        = merged.msvc,
  };
  return SPN_OK;
}

spn_profile_info_t spn_profile_metaprogram(void) {
  sp_intern_str_t name = spn_intern_lit("metaprogram");
  return (spn_profile_info_t) {
    .id = name.id,
    .name = name,
    .toolchain = { .kind = SPN_TOOLCHAIN_REF_AUTO },
    .target = { SPN_ARCH_WASM32, SPN_OS_WASI, SPN_ABI_MUSL },
    .mode = SPN_MODE_DEBUG,
    .opt = SPN_OPT_LEVEL_2,
    .strip = SPN_STRIP_NONE,
    .standard = SPN_C99,
    .request = { .linkage = SPN_LIB_KIND_STATIC, .runtime = SPN_RUNTIME_STATIC, .libc = SPN_RUNTIME_STATIC },
  };
}

spn_when_facts_t spn_profile_facts(const spn_profile_info_t* profile) {
  return (spn_when_facts_t) {
    .os = profile->target.os,
    .arch = profile->target.arch,
    .abi = profile->target.abi,
    .driver = profile->driver,
    .linker = profile->linker,
    .mode = profile->mode,
    .opt = profile->opt,
    .sanitizers = profile->sanitizers,
  };
}

void spn_profile_env(sp_mem_t mem, const spn_profile_info_t* profile, spn_when_env_t* env) {
  spn_when_env_init(mem, env);
  spn_when_env_set_facts(env, spn_profile_facts(profile));
}
