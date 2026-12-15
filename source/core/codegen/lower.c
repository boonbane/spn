#include "codegen/lower.h"

#include "sp/sp_glob.h"

#include "manifest.gen.h"
#include "paths/paths.h"
#include "enum/enum.h"
#include "git/url.h"
#include "glob/glob.h"
#include "semver/convert.h"
#include "semver/parser.h"
#include "target/types.h"
#include "target/mutate.h"
#include "intern/intern.h"
#include "toolchain/catalog.h"
#include "toolchain/msvc.h"
#include "toolchain/toolchain.h"
#include "triple/triple.h"
#include "profile/types.h"
#include "index/types.h"
#include "toml/loader.h"
#include "when/when.h"

typedef struct {
  const c8* key;
  spn_target_kind_t kind;
  spn_cg_target_om_t targets;
} collection_t;

typedef struct {
  collection_t items [5];
} collections_t;

typedef struct {
  spn_cg_cxx_options_t cxx;
  spn_cg_platform_macos_t macos;
  spn_cg_platform_windows_t windows;
} scalars_t;

typedef struct {
  sp_str_t name;
  spn_when_t when;
  spn_cg_target_t cg;
  si_target_info_t settings;
} config_t;

typedef struct {
  si_da(const config_t*) configs;
  scalars_t scalars;
} use_t;

static void validate_name(spn_toml_loader_t* ctx, sp_str_t key, sp_str_t name) {
  if (sp_str_contains(name, sp_str_lit("/"))) {
    spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, sp_str_to_cstr(ctx->mem, key));
  }
}

static sp_intern_str_t lower_pkg_name(spn_toml_loader_t* ctx, sp_str_t name) {
  validate_name(ctx, name, name);
  return sp_intern(ctx->intern, name);
}

static spn_linkage_set_t lower_linkages(const spn_cg_target_t* lib) {
  if (!sp_da_empty(lib->shared)) {
    return (spn_linkage_set_t) { .shared = true };
  }
  if (sp_da_empty(lib->kinds)) {
    return (spn_linkage_set_t) { .static_lib = true };
  }
  spn_linkage_set_t set = sp_zero;
  sp_da_for(lib->kinds, k) {
    switch (spn_linkage_from_str(lib->kinds[k])) {
      case SPN_LIB_KIND_SHARED: set.shared = true; break;
      case SPN_LIB_KIND_STATIC: set.static_lib = true; break;
      case SPN_LIB_KIND_NONE: break;
    }
  }
  return set;
}

static spn_linkage_set_t lower_emit(sp_da(spn_linkage_t) kinds) {
  spn_linkage_set_t set = sp_zero;
  sp_da_for(kinds, k) {
    switch (kinds[k]) {
      case SPN_LIB_KIND_SHARED: set.shared = true; break;
      case SPN_LIB_KIND_STATIC: set.static_lib = true; break;
      case SPN_LIB_KIND_NONE: break;
    }
  }
  return set;
}

static spn_cxx_decl_t lower_cxx_options(const spn_cg_cxx_options_t* cg) {
  return (spn_cxx_decl_t) {
    .standard = sp_opt_is_null(cg->standard) ? SPN_CXX_STANDARD_NONE : sp_opt_get(cg->standard),
    .exceptions = sp_opt_is_null(cg->exceptions) ? SPN_CXX_EXCEPTIONS_UNSET : sp_opt_get(cg->exceptions) ? SPN_CXX_EXCEPTIONS_ON : SPN_CXX_EXCEPTIONS_OFF,
    .no_rtti = sp_opt_is_null(cg->rtti) ? false : !sp_opt_get(cg->rtti),
  };
}

#define lower_tree(tree) (sp_opt_is_null(tree) ? SPN_TREE_SOURCE : sp_opt_get(tree))

#define opt_or(a, b) (sp_opt_is_null(a) ? (b) : (a))
#define opt_differs(a, b) (!sp_opt_is_null(a) && !sp_opt_is_null(b) && sp_opt_get(a) != sp_opt_get(b))

#define push_gated(mem, to, from, gate) \
  si_da_for(from, it) { \
    si_da_push(mem, to, (from)[it]); \
    si_da_back(to)->when = when_all(mem, gate, &(from)[it].when); \
  }

static bool lib_links(const spn_cg_target_t* lib) {
  return lower_linkages(lib).shared && sp_da_empty(lib->shared);
}

static scalars_t target_scalars(const spn_cg_target_t* cg) {
  return (scalars_t) {
    .cxx = cg->cxx,
    .macos = cg->macos,
    .windows = cg->windows,
  };
}

static const c8* scalars_conflict(const scalars_t* a, const scalars_t* b) {
  if (opt_differs(a->cxx.standard, b->cxx.standard)) {
    return "cxx.standard";
  }
  if (opt_differs(a->cxx.exceptions, b->cxx.exceptions)) {
    return "cxx.exceptions";
  }
  if (opt_differs(a->cxx.rtti, b->cxx.rtti)) {
    return "cxx.rtti";
  }
  if (opt_differs(a->windows.subsystem, b->windows.subsystem)) {
    return "windows.subsystem";
  }
  return SP_NULLPTR;
}

static void merge_scalars(scalars_t* to, const scalars_t* from) {
  to->cxx.standard = opt_or(to->cxx.standard, from->cxx.standard);
  to->cxx.exceptions = opt_or(to->cxx.exceptions, from->cxx.exceptions);
  to->cxx.rtti = opt_or(to->cxx.rtti, from->cxx.rtti);
  to->macos.min_os = spn_os_version_max(to->macos.min_os, from->macos.min_os);
  to->windows.subsystem = opt_or(to->windows.subsystem, from->windows.subsystem);
}

static spn_when_t when_all(sp_mem_t mem, const spn_when_t* gate, const spn_when_t* when) {
  spn_when_t all = sp_zero;
  si_da_for(gate->clauses, it) {
    si_da_push(mem, all.clauses, gate->clauses[it]);
  }
  si_da_for(when->clauses, it) {
    si_da_push(mem, all.clauses, when->clauses[it]);
  }
  return all;
}

static bool lower_path(spn_toml_loader_t* ctx, sp_str_t* path) {
  if (sp_str_contains(*path, sp_str_lit("\\"))) {
    *path = sp_str_replace_c8(ctx->mem, *path, '\\', '/');
  }
  spn_err_t err = sp_str_empty(*path) ? SPN_ERR_CODEGEN_PATH : spn_path_check_relative(*path);
  if (err) {
    spn_toml_loader_issue_at(ctx, err, *path);
    return false;
  }
  return true;
}

static void issue_missing_either(spn_toml_loader_t* ctx, const c8* key, const c8* other) {
  sp_da(sp_str_t) others = sp_da_new(ctx->mem, sp_str_t);
  sp_da_push(others, sp_cstr_as_str(other));
  spn_toml_loader_issue_with(ctx, key, (spn_toml_issue_t) {
    .code = SPN_ERR_CODEGEN_MISSING_KEY,
    .detail = sp_cstr_as_str(key),
    .choices = others,
  });
}

static void push_gated_path(sp_mem_t mem, spn_gated_path_list_t* values, const spn_cg_source_entry_t* entry, sp_str_t path) {
  si_da_push(mem, *values, ((spn_gated_path_t) {
    .path = path,
    .tree = lower_tree(entry->tree),
    .when = entry->when,
  }));
}

static si_da(spn_gated_source_t) lower_gated_sources(spn_toml_loader_t* ctx, sp_da(spn_cg_source_entry_t) entries) {
  si_da(spn_gated_source_t) values = SP_NULLPTR;
  sp_da_for(entries, it) {
    sp_str_t path = entries[it].path;
    if (!lower_path(ctx, &path)) {
      continue;
    }
    si_da_push(ctx->mem, values, ((spn_gated_source_t) {
      .kind = sp_glob_parse_meta(path).literal ? SPN_SOURCE_FILE : SPN_SOURCE_GLOB,
      .path = path,
      .tree = lower_tree(entries[it].tree),
      .when = entries[it].when,
    }));
  }
  return values;
}

static spn_gated_path_list_t lower_gated_dirs(spn_toml_loader_t* ctx, sp_da(spn_cg_source_entry_t) entries) {
  spn_gated_path_list_t values = SP_NULLPTR;
  sp_da_for(entries, it) {
    if (sp_str_equal_cstr(entries[it].path, ".")) {
      push_gated_path(ctx->mem, &values, &entries[it], sp_str_lit(""));
      continue;
    }
    sp_str_t path = entries[it].path;
    if (!lower_path(ctx, &path)) {
      continue;
    }
    push_gated_path(ctx->mem, &values, &entries[it], path);
  }
  return values;
}

static spn_gated_list_t lower_gated_values(spn_toml_loader_t* ctx, sp_da(spn_cg_value_entry_t) entries) {
  spn_gated_list_t values = SP_NULLPTR;
  sp_da_for(entries, it) {
    si_da_push(ctx->mem, values, ((spn_gated_str_t) { .value = entries[it].value, .when = entries[it].when }));
  }
  return values;
}

static void lower_system_deps(sp_mem_t mem, sp_da(spn_cg_system_dep_entry_t) entries, si_da(spn_gated_requirement_t)* requires) {
  sp_da_for(entries, it) {
    const spn_cg_system_dep_entry_t* entry = &entries[it];
    if (!sp_str_empty(entry->lib)) {
      si_da_push(mem, *requires, ((spn_gated_requirement_t) { .kind = SPN_REQUIREMENT_LIB, .name = entry->lib, .when = entry->when }));
    }
    if (!sp_str_empty(entry->framework)) {
      si_da_push(mem, *requires, ((spn_gated_requirement_t) { .kind = SPN_REQUIREMENT_FRAMEWORK, .name = entry->framework, .when = entry->when }));
    }
  }
}

static void lower_host_deps(sp_mem_t mem, sp_da(spn_cg_host_dep_entry_t) entries, si_da(spn_gated_requirement_t)* requires) {
  sp_da_for(entries, it) {
    si_da_push(mem, *requires, ((spn_gated_requirement_t) { .kind = SPN_REQUIREMENT_HOST, .name = entries[it].lib, .when = entries[it].when }));
  }
}

static void lower_publish_root(spn_toml_loader_t* ctx, sp_da(spn_cg_publish_entry_t) entries, spn_publish_root_t root, const c8* key, si_da(spn_gated_publish_t)* publish) {
  spn_toml_loader_push_key(ctx, key);
  sp_da_for(entries, it) {
    const spn_cg_publish_entry_t* entry = &entries[it];
    sp_str_t from = entry->from;
    sp_str_t to = entry->to;
    spn_toml_loader_push_index(ctx, it);
    spn_toml_loader_push_key(ctx, "from");
    bool ok = lower_path(ctx, &from);
    if (ok) {
      // @spader This is stupid but I need to fix sp_glob.h
      sp_mem_arena_marker_t s = sp_mem_begin_scratch();
      ok = sp_glob_new_str(s.mem, from) != SP_NULLPTR;
      sp_mem_end_scratch(s);
      if (!ok) {
        spn_toml_loader_issue_at(ctx, SPN_ERR_CODEGEN_INVALID, from);
      }
    }
    spn_toml_loader_pop(ctx);
    spn_toml_loader_push_key(ctx, "to");
    if (!sp_str_empty(to)) {
      ok = lower_path(ctx, &to) && ok;
    }
    spn_toml_loader_pop(ctx);
    spn_toml_loader_pop(ctx);
    if (ok) {
      si_da_push(ctx->mem, *publish, ((spn_gated_publish_t) {
        .root = root,
        .source = {
          .kind = sp_glob_parse_meta(from).literal ? SPN_SOURCE_FILE : SPN_SOURCE_GLOB,
          .path = from,
          .tree = lower_tree(entry->tree),
          .when = entry->when,
        },
        .dest = to,
      }));
    }
  }
  spn_toml_loader_pop(ctx);
}

static si_da(spn_gated_publish_t) lower_publish(spn_toml_loader_t* ctx, sp_da(spn_cg_publish_entry_t) include, sp_da(spn_cg_publish_entry_t) share) {
  si_da(spn_gated_publish_t) publish = SP_NULLPTR;
  spn_toml_loader_push_key(ctx, "publish");
  lower_publish_root(ctx, include, SPN_PUBLISH_ROOT_INCLUDE, "include", &publish);
  lower_publish_root(ctx, share, SPN_PUBLISH_ROOT_SHARE, "share", &publish);
  spn_toml_loader_pop(ctx);
  return publish;
}

static void lower_stage(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, si_pkg_info_t* out) {
  spn_toml_loader_push_key(ctx, "stage");
  spn_toml_loader_push_key(ctx, "copy");
  sp_da_for(cg->stage.copy, it) {
    const spn_cg_stage_entry_t* entry = &cg->stage.copy[it];
    sp_str_t from = entry->from;
    sp_str_t to = entry->to;
    spn_toml_loader_push_index(ctx, it);
    spn_toml_loader_push_key(ctx, "from");
    bool ok = lower_path(ctx, &from);
    if (ok && !sp_glob_parse_meta(from).literal) {
      spn_toml_loader_issue_at(ctx, SPN_ERR_CODEGEN_INVALID, from);
      ok = false;
    }
    spn_toml_loader_pop(ctx);
    spn_toml_loader_push_key(ctx, "to");
    ok = lower_path(ctx, &to) && ok;
    spn_toml_loader_pop(ctx);
    spn_toml_loader_pop(ctx);
    if (ok) {
      si_da_push(ctx->mem, out->stage, ((spn_stage_copy_t) { .sub = from, .to = to }));
    }
  }
  spn_toml_loader_pop(ctx);
  spn_toml_loader_pop(ctx);
}

static si_target_info_t lower_settings(spn_toml_loader_t* ctx, const spn_cg_target_t* cg) {
  si_target_info_t settings = {
    .source = lower_gated_sources(ctx, cg->source),
    .include = lower_gated_dirs(ctx, cg->include),
    .define = lower_gated_values(ctx, cg->define),
    .flags = lower_gated_values(ctx, cg->flags),
    .link_flags = lower_gated_values(ctx, cg->link_flags),
  };
  lower_system_deps(ctx->mem, cg->system_deps, &settings.requires);
  lower_host_deps(ctx->mem, cg->host_deps, &settings.requires);
  sp_da_for(cg->linker_script, it) {
    sp_str_t path = cg->linker_script[it].path;
    if (lower_path(ctx, &path)) {
      push_gated_path(ctx->mem, &settings.linker_script, &cg->linker_script[it], path);
    }
  }
  sp_da_for(cg->deps, it) {
    si_da_push(ctx->mem, settings.deps, ((spn_gated_dep_t) { .name = sp_intern(ctx->intern, cg->deps[it].lib), .when = cg->deps[it].when }));
  }
  sp_da_for(cg->embed, it) {
    const spn_cg_embed_entry_t* entry = &cg->embed[it];
    sp_str_t path = entry->path;
    sp_str_t dest = sp_str_empty(entry->dest) ? entry->path : entry->dest;
    if (!lower_path(ctx, &path) || !lower_path(ctx, &dest)) {
      continue;
    }
    si_da_push(ctx->mem, settings.embed, ((spn_gated_embed_t) {
      .kind = !sp_opt_is_null(entry->dir) && sp_opt_get(entry->dir) ? SPN_EMBED_DIR : SPN_EMBED_FILE,
      .path = path,
      .tree = lower_tree(entry->tree),
      .dest = dest,
      .types = { .data = entry->data_type, .size = entry->size_type },
      .when = entry->when,
    }));
  }
  return settings;
}

static void push_settings(sp_mem_t mem, si_target_info_t* target, const si_target_info_t* settings, const spn_when_t* gate) {
  push_gated(mem, target->source, settings->source, gate);
  push_gated(mem, target->include, settings->include, gate);
  push_gated(mem, target->define, settings->define, gate);
  push_gated(mem, target->flags, settings->flags, gate);
  push_gated(mem, target->link_flags, settings->link_flags, gate);
  push_gated(mem, target->linker_script, settings->linker_script, gate);
  push_gated(mem, target->requires, settings->requires, gate);
  push_gated(mem, target->deps, settings->deps, gate);
  push_gated(mem, target->embed, settings->embed, gate);
}

static void lower_target(spn_toml_loader_t* ctx, const use_t* use, const spn_cg_target_t* cg, si_target_info_t* target) {
  bool lib = target->kind == SPN_TARGET_KIND_LIB;
  spn_when_t always = sp_zero;
  scalars_t scalars = target_scalars(cg);
  merge_scalars(&scalars, &use->scalars);
  if (lib) {
    scalars.windows = cg->windows;
  }
  si_target_info_t own = lower_settings(ctx, cg);
  *target = (si_target_info_t) {
    .id = target->id,
    .name = target->name,
    .kind = target->kind,
    .linkages = lib ? lower_linkages(cg) : sp_zero_s(spn_linkage_set_t),
    .no_link = sp_opt_is_null(cg->link) ? false : !sp_opt_get(cg->link),
    .cxx = lower_cxx_options(&scalars.cxx),
    .publish = lower_publish(ctx, cg->publish.include, cg->publish.share),
    .macos = {
      .min_os = scalars.macos.min_os,
    },
    .windows = {
      .subsystem = sp_opt_is_null(scalars.windows.subsystem) ? SPN_WIN_SUBSYSTEM_NONE : sp_opt_get(scalars.windows.subsystem),
    },
  };
  si_da_for(use->configs, it) {
    push_settings(ctx->mem, target, &use->configs[it]->settings, &use->configs[it]->when);
  }
  if (lib && !lib_links(cg)) {
    target->link_flags = SP_NULLPTR;
    target->linker_script = SP_NULLPTR;
  }
  push_settings(ctx->mem, target, &own, &always);
  spn_toml_loader_push_key(ctx, "shared");
  sp_da_for(cg->shared, it) {
    const spn_cg_shared_entry_t* entry = &cg->shared[it];
    sp_str_t path = entry->path;
    sp_str_t stub = entry->stub;
    spn_toml_loader_push_index(ctx, it);
    spn_toml_loader_push_key(ctx, "path");
    bool ok = sp_str_empty(path) || lower_path(ctx, &path);
    spn_toml_loader_pop(ctx);
    spn_toml_loader_push_key(ctx, "stub");
    ok = (sp_str_empty(stub) || lower_path(ctx, &stub)) && ok;
    spn_toml_loader_pop(ctx);
    spn_toml_loader_pop(ctx);
    if (!ok) {
      continue;
    }
    si_da_push(ctx->mem, target->prebuilt, ((spn_gated_prebuilt_t) {
      .path = path,
      .stub = stub,
      .tree = lower_tree(entry->tree),
      .when = entry->when,
    }));
  }
  spn_toml_loader_pop(ctx);
}

static spn_err_t add_target(sp_mem_t mem, si_pkg_info_t* manifest, sp_str_t name, spn_target_kind_t kind, si_target_info_t** decl) {
  sp_intern_str_t interned = spn_intern(name);
  si_target_id_t id = { .name = interned.id, .kind = kind };
  if (si_om_has(manifest->targets, id)) {
    return SPN_ERR_TARGET_DUPLICATE;
  }

  si_om_insert(mem, manifest->targets, id, ((si_target_info_t) {
    .id = id,
    .name = interned,
    .kind = kind,
  }));
  *decl = si_om_back(manifest->targets);
  return SPN_OK;
}

static void lower_metaprogram(spn_toml_loader_t* ctx, const spn_cg_build_script_t* cg, sp_str_t name, spn_target_kind_t kind, si_pkg_info_t* out) {
  if (sp_da_empty(cg->source)) {
    return;
  }
  si_target_info_t* target = SP_NULLPTR;
  add_target(ctx->mem, out, name, kind, &target);
  target->source = lower_gated_sources(ctx, cg->source);
  target->include = lower_gated_dirs(ctx, cg->include);
  target->define = lower_gated_values(ctx, cg->define);
  target->flags = lower_gated_values(ctx, cg->flags);
}

static void lower_dep(spn_toml_loader_t* ctx, sp_str_t name, const spn_cg_dep_t* cg, spn_dep_kind_t kind, si_da(spn_requested_dep_t)* deps) {
  spn_requested_dep_t req = {
    .name = lower_pkg_name(ctx, name),
    .kind = kind,
    .public = sp_opt_is_null(cg->public) ? false : sp_opt_get(cg->public),
    .when = cg->when,
    .options = cg->options,
  };

  if (!sp_str_empty(cg->path)) {
    if (!sp_str_empty(cg->version)) {
      spn_toml_loader_push_key(ctx, sp_str_to_cstr(ctx->mem, name));
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "path");
      spn_toml_loader_pop(ctx);
      return;
    }
    req.source = SPN_PKG_SOURCE_FILE;
    req.file.path = spn_path_join(ctx->mem, spn_path_resolve(ctx->mem, ctx->dir, cg->path), sp_str_lit("spn.toml"));
  } else {
    req.source = SPN_PKG_SOURCE_INDEX;
    if (sp_str_empty(cg->version) || spn_semver_parse_range(cg->version, &req.index.range)) {
      spn_toml_loader_push_key(ctx, sp_str_to_cstr(ctx->mem, name));
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "version");
      spn_toml_loader_pop(ctx);
      return;
    }
  }

  si_da_push(ctx->mem, *deps, req);
}

static void lower_package(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, si_pkg_info_t* info) {
  const spn_cg_package_t* p = &cg->package;
  info->name = sp_intern(ctx->intern, p->name);
  info->repo = p->repo;
  if (!sp_str_empty(p->upstream.url)) {
    if (!spn_git_url_valid(p->upstream.url)) {
      spn_toml_loader_push_key(ctx, "package");
      spn_toml_loader_push_key(ctx, "upstream");
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "url");
      spn_toml_loader_pop(ctx);
      spn_toml_loader_pop(ctx);
    }
    info->upstream = (spn_pkg_root_t) {
      .kind = SPN_PKG_ROOT_GIT,
      .git = { .url = p->upstream.url, .rev = p->upstream.commit },
    };
  }
  info->author = p->author;
  info->maintainer = p->maintainer;
  if (spn_semver_parse(p->version, &info->version)) {
    spn_toml_loader_push_key(ctx, "package");
    spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "version");
    spn_toml_loader_pop(ctx);
  }
  info->include = lower_gated_dirs(ctx, p->include);
  info->define = lower_gated_values(ctx, p->define);
  lower_system_deps(ctx->mem, p->system_deps, &info->requires);
  lower_host_deps(ctx->mem, p->host_deps, &info->requires);
  info->macos.min_os = p->macos.min_os;
  spn_toml_loader_push_key(ctx, "package");
  info->publish.entries = lower_publish(ctx, p->publish.include, p->publish.share);
  spn_toml_loader_pop(ctx);
  info->publish.define = lower_gated_values(ctx, p->publish.define);
  lower_system_deps(ctx->mem, p->publish.system_deps, &info->publish.requires);
  lower_metaprogram(ctx, &p->build, sp_str_lit("build"), SPN_TARGET_KIND_BUILD_METAPROGRAM, info);
  lower_metaprogram(ctx, &p->configure, sp_str_lit("configure"), SPN_TARGET_KIND_CONFIGURE_METAPROGRAM, info);
}

static spn_cg_target_t config_target(const spn_cg_target_config_t* config) {
  return (spn_cg_target_t) {
    .source = config->source,
    .include = config->include,
    .define = config->define,
    .flags = config->flags,
    .link_flags = config->link_flags,
    .linker_script = config->linker_script,
    .system_deps = config->system_deps,
    .host_deps = config->host_deps,
    .deps = config->deps,
    .embed = config->embed,
    .cxx = config->cxx,
    .macos = config->macos,
    .windows = config->windows,
  };
}

static si_da(config_t) lower_configs(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg) {
  si_da(config_t) configs = SP_NULLPTR;
  spn_toml_loader_push_key(ctx, "config");
  sp_da_for(cg->config, it) {
    spn_cg_target_t target = config_target(&cg->config[it].value);
    spn_toml_loader_push_index(ctx, it);
    si_da_push(ctx->mem, configs, ((config_t) {
      .name = cg->config[it].key,
      .when = cg->config[it].value.when,
      .cg = target,
      .settings = lower_settings(ctx, &target),
    }));
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
  return configs;
}

static const config_t* find_config(si_da(config_t) configs, sp_str_t name) {
  si_da_for(configs, it) {
    if (sp_str_equal(configs[it].name, name)) {
      return &configs[it];
    }
  }
  return SP_NULLPTR;
}

static bool uses_config(const use_t* use, const config_t* config) {
  si_da_for(use->configs, it) {
    if (use->configs[it] == config) {
      return true;
    }
  }
  return false;
}

static void issue_use_conflict(spn_toml_loader_t* ctx, const config_t* config, const config_t* other, const c8* field) {
  sp_da(sp_str_t) others = sp_da_new(ctx->mem, sp_str_t);
  sp_da_push(others, other->name);
  spn_toml_loader_issue_at_with(ctx, (spn_toml_issue_t) {
    .code = SPN_ERR_CODEGEN_USE_CONFLICT,
    .detail = config->name,
    .value = sp_cstr_as_str(field),
    .choices = others,
  });
}

static use_t use_configs(spn_toml_loader_t* ctx, si_da(config_t) configs, const use_t* base, sp_da(sp_str_t) names) {
  use_t use = { .scalars = base->scalars };
  si_da_copy(ctx->mem, use.configs, base->configs);
  spn_toml_loader_push_key(ctx, "use");
  sp_da_for(names, it) {
    const config_t* config = find_config(configs, names[it]);
    spn_toml_loader_push_index(ctx, it);
    if (!config) {
      spn_toml_loader_issue_at(ctx, SPN_ERR_CODEGEN_USE_UNKNOWN, names[it]);
    } else if (uses_config(&use, config)) {
      spn_toml_loader_issue_at(ctx, SPN_ERR_CODEGEN_DUPLICATE_KEY, names[it]);
    } else {
      scalars_t scalars = target_scalars(&config->cg);
      si_da_for(use.configs, ct) {
        scalars_t other = target_scalars(&use.configs[ct]->cg);
        const c8* field = scalars_conflict(&other, &scalars);
        if (field) {
          issue_use_conflict(ctx, config, use.configs[ct], field);
          break;
        }
      }
      merge_scalars(&use.scalars, &scalars);
      si_da_push(ctx->mem, use.configs, config);
    }
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
  return use;
}

static void lower_targets(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, const collections_t* collections, si_da(config_t) configs, si_pkg_info_t* out) {
  use_t none = sp_zero;
  spn_toml_loader_push_key(ctx, "package");
  use_t package = use_configs(ctx, configs, &none, cg->package.use);
  spn_toml_loader_pop(ctx);
  sp_carr_for(collections->items, ct) {
    const collection_t* collection = &collections->items[ct];
    spn_toml_loader_push_key(ctx, collection->key);
    sp_om_for(collection->targets, it) {
      const spn_cg_target_t* entry = sp_str_om_at(collection->targets, it);
      si_target_info_t* target = SP_NULLPTR;
      if (add_target(ctx->mem, out, entry->name, collection->kind, &target)) {
        spn_toml_loader_push_index(ctx, it);
        spn_toml_loader_issue_at(ctx, SPN_ERR_CODEGEN_DUPLICATE_KEY, entry->name);
        spn_toml_loader_pop(ctx);
        continue;
      }
      spn_toml_loader_push_index(ctx, it);
      // A prebuilt lib is imported, not built; no config has anything to give it
      use_t use = sp_da_empty(entry->shared) ? use_configs(ctx, configs, &package, entry->use) : none;
      lower_target(ctx, &use, entry, target);
      spn_toml_loader_pop(ctx);
    }
    spn_toml_loader_pop(ctx);
  }
}

static void lower_toolchains(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, spn_project_t* project) {
  sp_da(spn_toolchain_decl_t) toolchains = spn_toolchains_lower_list(ctx, SPN_PATH_ROOT_PROJECT, cg->toolchain);
  sp_da_for(toolchains, it) {
    si_om_insert(ctx->mem, project->toolchains, toolchains[it].id, toolchains[it]);
  }
}

static void lower_profiles(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, spn_project_t* project) {
  sp_da_for(cg->profile, i) {
    const spn_cg_profile_t* p = &cg->profile[i].value;
    sp_intern_str_t name = sp_intern(ctx->intern, cg->profile[i].key);
    spn_profile_decl_t decl = {
      .id = name.id,
      .name = name,
      .os = sp_opt_is_null(p->os) ? SPN_OS_NONE : sp_opt_get(p->os),
      .arch = sp_opt_is_null(p->arch) ? SPN_ARCH_NONE : sp_opt_get(p->arch),
      .toolchain = lower_gated_values(ctx, p->toolchain),
      .abi = lower_gated_values(ctx, p->abi),
      .runtime = lower_gated_values(ctx, p->runtime),
      .libc = lower_gated_values(ctx, p->libc),
      .standard = lower_gated_values(ctx, p->standard),
      .mode = lower_gated_values(ctx, p->mode),
      .opt = lower_gated_values(ctx, p->opt),
      .strip = lower_gated_values(ctx, p->strip),
      .sanitizers = spn_sanitizer_set_from_list(p->sanitize),
      .sanitizers_set = p->sanitize != SP_NULLPTR,
      .emit = lower_emit(p->emit),
      .emit_set = p->emit != SP_NULLPTR,
      .static_deps = !sp_opt_is_null(p->static_deps) && sp_opt_get(p->static_deps),
      .static_deps_set = !sp_opt_is_null(p->static_deps),
      .options = p->options,
      .msvc = {
        .toolset = p->msvc.toolset,
        .sdk = p->msvc.sdk,
      },
    };
    sp_da_for(p->deps, it) {
      sp_intern_str_t dep = sp_intern(ctx->intern, p->deps[it].key);
      spn_profile_dep_t entry = {
        .name = dep,
        .options = p->deps[it].value.options,
      };
      if (!sp_opt_is_null(p->deps[it].value.kind)) {
        sp_opt_set(entry.kind, sp_opt_get(p->deps[it].value.kind));
      }
      if (!sp_opt_is_null(p->deps[it].value.defaults)) {
        sp_opt_set(entry.defaults, sp_opt_get(p->deps[it].value.defaults));
      }
      si_om_insert(ctx->mem, decl.deps, dep.id, entry);
    }
    si_om_insert(ctx->mem, project->profiles, decl.id, decl);
  }
}

spn_index_info_t si_index_lower(spn_toml_loader_t* ctx, u32 at, spn_index_kind_t kind, const spn_cg_index_t* decl) {
  bool has_url = !sp_str_empty(decl->url);
  bool has_path = !sp_str_empty(decl->path);
  bool has_rev = !sp_str_empty(decl->rev);

  spn_index_protocol_t protocol = SPN_INDEX_PROTOCOL_GIT;
  if (!sp_opt_is_null(decl->protocol)) {
    protocol = sp_opt_get(decl->protocol);
  } else if (has_path) {
    protocol = SPN_INDEX_PROTOCOL_DIR;
  }

  sp_intern_str_t name = sp_intern(ctx->intern, decl->name);
  spn_index_info_t info = {
    .id = name.id,
    .name = name,
    .kind = kind,
    .protocol = protocol,
  };

  spn_toml_loader_push_key(ctx, "index");
  spn_toml_loader_push_index(ctx, at);
  switch (protocol) {
    case SPN_INDEX_PROTOCOL_GIT: {
      if (has_path) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "path");
      }
      if (!has_url) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_MISSING_KEY, "url");
      } else if (!spn_git_url_valid(decl->url)) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "url");
      }
      info.git.url = decl->url;
      info.git.rev = decl->rev;
      info.git.publish_url = decl->publish_url;
      break;
    }
    case SPN_INDEX_PROTOCOL_HTTP: {
      if (has_path) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "path");
      }
      if (!has_url) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_MISSING_KEY, "url");
      } else if (!spn_git_url_valid(decl->url)) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "url");
      }
      info.http.url = decl->url;
      break;
    }
    case SPN_INDEX_PROTOCOL_DIR: {
      if (has_url) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "url");
      }
      if (has_rev) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "rev");
      }
      if (!has_path) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_MISSING_KEY, "path");
      } else {
        info.dir.path = spn_path_resolve(ctx->mem, ctx->dir, decl->path);
      }
      break;
    }
  }
  spn_toml_loader_pop(ctx);
  spn_toml_loader_pop(ctx);

  return info;
}

spn_net_config_t spn_net_lower(spn_toml_loader_t* ctx, const spn_cg_net_t* cg) {
  u64 timeout = sp_opt_is_null(cg->timeout) ? spn_net_default_timeout_s : sp_opt_get(cg->timeout);
  if (!timeout) {
    spn_toml_loader_push_key(ctx, "net");
    spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_EXPECTED_POSITIVE, "timeout");
    spn_toml_loader_pop(ctx);
  }
  return (spn_net_config_t) {
    .timeout_s = (u32)sp_min(timeout, spn_net_max_timeout_s),
    .ca_bundle = cg->ca_bundle,
    .system_git = !sp_opt_is_null(cg->system_git) && sp_opt_get(cg->system_git),
  };
}

spn_cache_config_t spn_cache_lower(const spn_cg_cache_t* cg) {
  u64 max_size = sp_opt_is_null(cg->max_size) ? spn_cache_default_max_size_gb : sp_opt_get(cg->max_size);
  u64 min_age = sp_opt_is_null(cg->min_age) ? spn_cache_default_min_age_s : sp_opt_get(cg->min_age);
  return (spn_cache_config_t) {
    .max_bytes = sp_min(max_size, spn_cache_max_size_gb) << 30,
    .min_age_s = sp_max(min_age, spn_cache_least_min_age_s),
    .sweep_interval_s = sp_opt_is_null(cg->sweep_interval) ? spn_cache_default_sweep_interval_s : sp_opt_get(cg->sweep_interval),
  };
}

static void lower_indexes(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, spn_project_t* project) {
  sp_da_for(cg->index, it) {
    spn_index_info_t info = si_index_lower(ctx, it, SPN_INDEX_KIND_WORKSPACE, &cg->index[it]);
    si_om_insert(ctx->mem, project->indexes, info.id, info);
  }
}

static void lower_deps(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, si_pkg_info_t* out) {
  sp_da_for(cg->deps.package, i) {
    lower_dep(ctx, cg->deps.package[i].key, &cg->deps.package[i].value, SPN_DEP_KIND_PACKAGE, &out->deps);
  }
  sp_da_for(cg->deps.build, i) {
    lower_dep(ctx, cg->deps.build[i].key, &cg->deps.build[i].value, SPN_DEP_KIND_BUILD, &out->deps);
  }
}

static void lower_options(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, si_pkg_info_t* out) {
  sp_da_for(cg->options, it) {
    const spn_cg_manifest_options_entry_t* entry = &cg->options[it];
    sp_intern_str_t name = sp_intern(ctx->intern, entry->key);
    spn_option_info_t option = {
      .id = name.id,
      .name = name,
      .type = entry->value.type,
      .additive = sp_opt_is_null(entry->value.additive) ? false : sp_opt_get(entry->value.additive),
      .public = sp_opt_is_null(entry->value.public) ? false : sp_opt_get(entry->value.public),
      .define = entry->value.define,
      .defaults = entry->value.defaults,
    };
    sp_da_for(entry->value.values, vt) {
      si_da_push(ctx->mem, option.values, entry->value.values[vt]);
    }
    si_om_insert(ctx->mem, out->options, option.id, option);
  }
}

static void lower_patches(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, spn_project_t* project) {
  spn_toml_loader_push_key(ctx, "patch");
  sp_da_for(cg->patch, it) {
    sp_intern_str_t name = lower_pkg_name(ctx, cg->patch[it].key);

    if (sp_da_empty(cg->patch[it].value.files)) {
      spn_toml_loader_push_key(ctx, sp_str_to_cstr(ctx->mem, cg->patch[it].key));
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_MISSING_KEY, "files");
      spn_toml_loader_pop(ctx);
      continue;
    }

    spn_pkg_patch_t patch = { .name = name };
    si_da_for_value(cg->patch[it].value.files, file) {
      si_da_push(ctx->mem, patch.files, spn_path_resolve(ctx->mem, ctx->dir, file));
    }
    si_da_push(ctx->mem, project->patches, patch);
  }
  spn_toml_loader_pop(ctx);
}

static bool when_key_is_sanitizer_fact(sp_str_t key) {
  sp_str_t prefix = sp_str_lit("sanitize_");
  if (!sp_str_starts_with(key, prefix)) return false;
  sp_str_t name = sp_str_suffix(key, key.len - prefix.len);
  return spn_sanitizer_from_str(name) != SPN_SANITIZER_NONE;
}

static bool when_key_is_fact(sp_str_t key) {
  return sp_str_equal_cstr(key, "os")
    || sp_str_equal_cstr(key, "arch")
    || sp_str_equal_cstr(key, "abi")
    || sp_str_equal_cstr(key, "driver")
    || sp_str_equal_cstr(key, "linker")
    || sp_str_equal_cstr(key, "mode")
    || sp_str_equal_cstr(key, "opt")
    || when_key_is_sanitizer_fact(key);
}

static bool when_fact_value_valid(sp_str_t key, spn_option_value_t value) {
  if (when_key_is_sanitizer_fact(key)) {
    return value.kind == SPN_OPTION_VALUE_BOOL;
  }
  if (value.kind != SPN_OPTION_VALUE_STR) return false;
  if (sp_str_equal_cstr(key, "os"))     return spn_os_from_str(value.str) != SPN_OS_NONE;
  if (sp_str_equal_cstr(key, "arch"))   return spn_arch_from_str(value.str) != SPN_ARCH_NONE;
  if (sp_str_equal_cstr(key, "abi"))    return spn_abi_from_str(value.str) != SPN_ABI_NONE;
  if (sp_str_equal_cstr(key, "driver")) return spn_cc_driver_from_str(value.str) != SPN_CC_DRIVER_NONE;
  if (sp_str_equal_cstr(key, "linker")) return spn_ld_family_from_str(value.str) != SPN_LD_FAMILY_NONE;
  if (sp_str_equal_cstr(key, "opt"))    return spn_opt_level_from_str(value.str) != SPN_OPT_LEVEL_NONE;
  return sp_str_equal(value.str, spn_mode_to_str(SPN_MODE_RELEASE))
      || sp_str_equal(value.str, spn_mode_to_str(SPN_MODE_DEBUG));
}

static bool when_option_value_valid(const spn_option_info_t* option, spn_option_value_t value) {
  if (option->type == SPN_OPTION_TYPE_ENUM && si_da_empty(option->values)) {
    return value.kind == SPN_OPTION_VALUE_STR;
  }
  return spn_option_value_ok(option, value);
}

static void validate_when(spn_toml_loader_t* ctx, const spn_when_t* when, si_pkg_info_t* out) {
  spn_toml_loader_push_key(ctx, "when");
  si_da_for(when->clauses, it) {
    const spn_when_clause_t* clause = &when->clauses[it];
    bool ok = false;
    if (when_key_is_fact(clause->key)) {
      ok = when_fact_value_valid(clause->key, clause->value);
    }
    else {
      spn_option_info_t** option = si_om_getp(out->options, sp_intern(ctx->intern, clause->key).id);
      ok = option && when_option_value_valid(*option, clause->value);
    }
    if (!ok) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, clause->key.data);
    }
  }
  spn_toml_loader_pop(ctx);
}

static const c8* dep_kind_key(spn_dep_kind_t kind) {
  switch (kind) {
    case SPN_DEP_KIND_PACKAGE: return "package";
    case SPN_DEP_KIND_TEST:    return "test";
    case SPN_DEP_KIND_BUILD:   return "build";
    case SPN_DEP_KIND_TOOL:    return "tool";
  }
  SP_UNREACHABLE_RETURN("package");
}

static void validate_dep_whens(spn_toml_loader_t* ctx, si_da(spn_requested_dep_t) deps, si_pkg_info_t* pkg) {
  u32 counters [4] = sp_zero;
  spn_toml_loader_push_key(ctx, "deps");
  si_da_for(deps, it) {
    spn_requested_dep_t* req = &deps[it];
    spn_toml_loader_push_key(ctx, dep_kind_key(req->kind));
    spn_toml_loader_push_index(ctx, counters[req->kind]++);
    validate_when(ctx, &req->when, pkg);
    spn_toml_loader_pop(ctx);
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_source_whens(spn_toml_loader_t* ctx, sp_da(spn_cg_source_entry_t) entries, const c8* key, si_pkg_info_t* out) {
  spn_toml_loader_push_key(ctx, key);
  sp_da_for(entries, it) {
    spn_toml_loader_push_index(ctx, it);
    validate_when(ctx, &entries[it].when, out);
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_value_whens(spn_toml_loader_t* ctx, sp_da(spn_cg_value_entry_t) entries, const c8* key, si_pkg_info_t* out) {
  spn_toml_loader_push_key(ctx, key);
  sp_da_for(entries, it) {
    spn_toml_loader_push_index(ctx, it);
    validate_when(ctx, &entries[it].when, out);
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_system_dep_whens(spn_toml_loader_t* ctx, sp_da(spn_cg_system_dep_entry_t) entries, si_pkg_info_t* out) {
  spn_toml_loader_push_key(ctx, "system_deps");
  sp_da_for(entries, it) {
    spn_toml_loader_push_index(ctx, it);
    validate_when(ctx, &entries[it].when, out);
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_host_dep_whens(spn_toml_loader_t* ctx, sp_da(spn_cg_host_dep_entry_t) entries, si_pkg_info_t* out) {
  spn_toml_loader_push_key(ctx, "host_deps");
  sp_da_for(entries, it) {
    spn_toml_loader_push_index(ctx, it);
    validate_when(ctx, &entries[it].when, out);
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_publish_entry_whens(spn_toml_loader_t* ctx, sp_da(spn_cg_publish_entry_t) entries, const c8* key, si_pkg_info_t* out) {
  spn_toml_loader_push_key(ctx, key);
  sp_da_for(entries, it) {
    spn_toml_loader_push_index(ctx, it);
    validate_when(ctx, &entries[it].when, out);
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_publish_whens(spn_toml_loader_t* ctx, sp_da(spn_cg_publish_entry_t) include, sp_da(spn_cg_publish_entry_t) share, si_pkg_info_t* out) {
  spn_toml_loader_push_key(ctx, "publish");
  validate_publish_entry_whens(ctx, include, "include", out);
  validate_publish_entry_whens(ctx, share, "share", out);
  spn_toml_loader_pop(ctx);
}

static void validate_pkg_whens(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, si_pkg_info_t* out) {
  spn_toml_loader_push_key(ctx, "package");
  validate_system_dep_whens(ctx, cg->package.system_deps, out);
  validate_host_dep_whens(ctx, cg->package.host_deps, out);
  validate_source_whens(ctx, cg->package.include, "include", out);
  validate_value_whens(ctx, cg->package.define, "define", out);
  validate_publish_whens(ctx, cg->package.publish.include, cg->package.publish.share, out);
  spn_toml_loader_push_key(ctx, "publish");
  validate_system_dep_whens(ctx, cg->package.publish.system_deps, out);
  validate_value_whens(ctx, cg->package.publish.define, "define", out);
  spn_toml_loader_pop(ctx);
  spn_toml_loader_pop(ctx);
}

static void validate_facts_only_when(spn_toml_loader_t* ctx, const spn_when_t* when, u32 index) {
  spn_toml_loader_push_index(ctx, index);
  spn_toml_loader_push_key(ctx, "when");
  si_da_for(when->clauses, it) {
    const spn_when_clause_t* clause = &when->clauses[it];
    if (!when_key_is_fact(clause->key) || !when_fact_value_valid(clause->key, clause->value)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, clause->key.data);
    }
  }
  spn_toml_loader_pop(ctx);
  spn_toml_loader_pop(ctx);
}

static void validate_facts_only_whens(spn_toml_loader_t* ctx, sp_da(spn_cg_source_entry_t) entries, const c8* key) {
  spn_toml_loader_push_key(ctx, key);
  sp_da_for(entries, it) {
    validate_facts_only_when(ctx, &entries[it].when, it);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_facts_only_value_whens(spn_toml_loader_t* ctx, sp_da(spn_cg_value_entry_t) entries, const c8* key) {
  spn_toml_loader_push_key(ctx, key);
  sp_da_for(entries, it) {
    validate_facts_only_when(ctx, &entries[it].when, it);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_metaprogram_whens(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg) {
  struct {
    const c8* key;
    const spn_cg_build_script_t* script;
  } scripts [] = {
    { "build", &cg->package.build },
    { "configure", &cg->package.configure },
  };

  spn_toml_loader_push_key(ctx, "package");
  sp_carr_for(scripts, it) {
    spn_toml_loader_push_key(ctx, scripts[it].key);
    validate_facts_only_whens(ctx, scripts[it].script->source, "source");
    validate_facts_only_whens(ctx, scripts[it].script->include, "include");
    validate_facts_only_value_whens(ctx, scripts[it].script->define, "define");
    validate_facts_only_value_whens(ctx, scripts[it].script->flags, "flags");
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_option_set(spn_toml_loader_t* ctx, const spn_when_t* set) {
  spn_toml_loader_push_key(ctx, "options");
  si_da_for(set->clauses, it) {
    if (set->clauses[it].negated) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, set->clauses[it].key.data);
    }
  }
  spn_toml_loader_pop(ctx);
}

// Profiles set the root's own options, so both names and values check against
// this manifest's declarations; their deps set other packages' options, whose
// declarations only exist once those manifests load, so values wait for merge
static void validate_option_sets(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, const spn_project_t* project) {
  spn_toml_loader_push_key(ctx, "profile");
  sp_da_for(cg->profile, it) {
    const spn_cg_profile_t* profile = &cg->profile[it].value;
    spn_toml_loader_push_index(ctx, it);
    validate_option_set(ctx, &profile->options);
    spn_toml_loader_push_key(ctx, "options");
    si_da_for(profile->options.clauses, jt) {
      const spn_when_clause_t* clause = &profile->options.clauses[jt];
      spn_option_info_t** option = si_om_getp(project->package.options, sp_intern(ctx->intern, clause->key).id);
      if (!option || !when_option_value_valid(*option, clause->value)) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, clause->key.data);
      }
    }
    spn_toml_loader_pop(ctx);

    spn_toml_loader_push_key(ctx, "deps");
    sp_da_for(profile->deps, ct) {
      spn_toml_loader_push_index(ctx, ct);
      validate_option_set(ctx, &profile->deps[ct].value.options);
      spn_toml_loader_pop(ctx);
    }
    spn_toml_loader_pop(ctx);
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_options(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, si_pkg_info_t* out) {
  spn_toml_loader_push_key(ctx, "options");
  sp_da_for(cg->options, it) {
    const spn_cg_option_t* option = &cg->options[it].value;
    spn_toml_loader_push_index(ctx, it);

    if (when_key_is_fact(cg->options[it].key)) {
      spn_toml_loader_issue_at(ctx, SPN_ERR_CODEGEN_DUPLICATE_KEY, cg->options[it].key);
    }
    if (option->type == SPN_OPTION_TYPE_ENUM && sp_da_empty(option->values)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_MISSING_KEY, "values");
    }
    if (option->type == SPN_OPTION_TYPE_BOOL && !sp_da_empty(option->values)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "values");
    }
    if (option->type != SPN_OPTION_TYPE_BOOL && !sp_str_empty(option->define)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "define");
    }
    if (option->type != SPN_OPTION_TYPE_BOOL && !sp_opt_is_null(option->additive)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "additive");
    }
    if (!sp_opt_is_null(option->public) && sp_str_empty(option->define)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "public");
    }

    spn_option_info_t** lowered = si_om_getp(out->options, sp_intern(ctx->intern, cg->options[it].key).id);
    spn_toml_loader_push_key(ctx, "default");
    si_da_for(option->defaults, jt) {
      const spn_option_default_t* entry = &option->defaults[jt];
      spn_toml_loader_push_index(ctx, jt);
      if (lowered && !when_option_value_valid(*lowered, entry->value)) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "value");
      }
      validate_when(ctx, &entry->when, out);
      spn_toml_loader_pop(ctx);
    }
    spn_toml_loader_pop(ctx);

    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_target_whens(spn_toml_loader_t* ctx, const spn_cg_target_t* target, si_pkg_info_t* out) {
  validate_source_whens(ctx, target->source, "source", out);
  validate_publish_whens(ctx, target->publish.include, target->publish.share, out);
  validate_source_whens(ctx, target->include, "include", out);
  validate_value_whens(ctx, target->define, "define", out);
  validate_value_whens(ctx, target->flags, "flags", out);
  validate_value_whens(ctx, target->link_flags, "link_flags", out);
  validate_source_whens(ctx, target->linker_script, "linker_script", out);
  spn_toml_loader_push_key(ctx, "shared");
  sp_da_for(target->shared, it) {
    spn_toml_loader_push_index(ctx, it);
    validate_when(ctx, &target->shared[it].when, out);
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
  validate_system_dep_whens(ctx, target->system_deps, out);
  validate_host_dep_whens(ctx, target->host_deps, out);
  spn_toml_loader_push_key(ctx, "deps");
  sp_da_for(target->deps, it) {
    spn_toml_loader_push_index(ctx, it);
    validate_when(ctx, &target->deps[it].when, out);
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
  spn_toml_loader_push_key(ctx, "embed");
  sp_da_for(target->embed, it) {
    spn_toml_loader_push_index(ctx, it);
    validate_when(ctx, &target->embed[it].when, out);
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_whens(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, const collections_t* collections, si_pkg_info_t* out) {
  validate_dep_whens(ctx, out->deps, out);
  sp_carr_for(collections->items, ct) {
    const collection_t* collection = &collections->items[ct];
    spn_toml_loader_push_key(ctx, collection->key);
    sp_om_for(collection->targets, it) {
      spn_toml_loader_push_index(ctx, it);
      validate_target_whens(ctx, sp_str_om_at(collection->targets, it), out);
      spn_toml_loader_pop(ctx);
    }
    spn_toml_loader_pop(ctx);
  }
  validate_pkg_whens(ctx, cg, out);
  validate_metaprogram_whens(ctx, cg);
}

static bool when_key_is_platform(sp_str_t key) {
  return sp_str_equal_cstr(key, "os") || sp_str_equal_cstr(key, "arch");
}

static void validate_platform_when(spn_toml_loader_t* ctx, const spn_when_t* when) {
  spn_toml_loader_push_key(ctx, "when");
  si_da_for(when->clauses, it) {
    const spn_when_clause_t* clause = &when->clauses[it];
    if (!when_key_is_platform(clause->key) || !when_fact_value_valid(clause->key, clause->value)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, clause->key.data);
    }
  }
  spn_toml_loader_pop(ctx);
}

static void validate_candidates(spn_toml_loader_t* ctx, const c8* key, sp_da(spn_cg_value_entry_t) list) {
  spn_toml_loader_push_key(ctx, key);
  sp_da_for(list, it) {
    spn_toml_loader_push_index(ctx, it);
    validate_platform_when(ctx, &list[it].when);
    if (it + 1 < sp_da_size(list) && !spn_codegen_when_present(&list[it].when)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_MISSING_KEY, "when");
    }
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

static void issue_candidate_value(spn_toml_loader_t* ctx, const c8* key, u32 index) {
  spn_toml_loader_push_key(ctx, key);
  spn_toml_loader_push_index(ctx, index);
  spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "value");
  spn_toml_loader_pop(ctx);
  spn_toml_loader_pop(ctx);
}

static void validate_profiles(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg) {
  spn_toml_loader_push_key(ctx, "profile");
  sp_da_for(cg->profile, it) {
    validate_name(ctx, cg->profile[it].key, cg->profile[it].key);
  }
  sp_da_for(cg->profile, it) {
    const spn_cg_profile_t* p = &cg->profile[it].value;
    spn_toml_loader_push_index(ctx, it);
    validate_candidates(ctx, "runtime", p->runtime);
    validate_candidates(ctx, "libc", p->libc);
    validate_candidates(ctx, "standard", p->standard);
    validate_candidates(ctx, "toolchain", p->toolchain);
    validate_candidates(ctx, "mode", p->mode);
    validate_candidates(ctx, "opt", p->opt);
    validate_candidates(ctx, "strip", p->strip);
    validate_candidates(ctx, "abi", p->abi);
    sp_da_for(p->runtime, ct) {
      if (spn_runtime_from_str(p->runtime[ct].value) == SPN_RUNTIME_NONE) {
        issue_candidate_value(ctx, "runtime", ct);
      }
    }
    sp_da_for(p->libc, ct) {
      if (spn_runtime_from_str(p->libc[ct].value) == SPN_RUNTIME_NONE) {
        issue_candidate_value(ctx, "libc", ct);
      }
    }
    sp_da_for(p->standard, ct) {
      if (spn_c_standard_from_str(p->standard[ct].value) == SPN_C_STANDARD_NONE) {
        issue_candidate_value(ctx, "standard", ct);
      }
    }
    sp_da_for(p->mode, ct) {
      if (spn_mode_from_str(p->mode[ct].value) == SPN_MODE_NONE) {
        issue_candidate_value(ctx, "mode", ct);
      }
    }
    sp_da_for(p->opt, ct) {
      if (spn_opt_level_from_str(p->opt[ct].value) == SPN_OPT_LEVEL_NONE) {
        issue_candidate_value(ctx, "opt", ct);
      }
    }
    sp_da_for(p->strip, ct) {
      if (spn_strip_from_str(p->strip[ct].value) == SPN_STRIP_UNSET) {
        issue_candidate_value(ctx, "strip", ct);
      }
    }
    sp_da_for(p->abi, ct) {
      if (spn_abi_from_str(p->abi[ct].value) == SPN_ABI_NONE) {
        issue_candidate_value(ctx, "abi", ct);
      }
    }
    spn_toml_loader_push_key(ctx, "msvc");
    if (!si_msvc_toolset_valid(p->msvc.toolset)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "toolset");
    }
    if (!si_msvc_sdk_valid(p->msvc.sdk)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "sdk");
    }
    spn_toml_loader_pop(ctx);
    if (spn_sanitizer_set_has_conflict(spn_sanitizer_set_from_list(p->sanitize))) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "sanitize");
    }
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_lib_linkages(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, const si_pkg_info_t* pkg) {
  spn_toml_loader_push_key(ctx, "lib");
  sp_om_for(cg->lib, it) {
    const spn_cg_target_t* lib = sp_str_om_at(cg->lib, it);
    si_target_id_t id = { .name = spn_intern(lib->name).id, .kind = SPN_TARGET_KIND_LIB };
    const si_target_info_t* info = si_om_get(pkg->targets, id);
    spn_toml_loader_push_index(ctx, it);
    spn_toml_loader_push_key(ctx, "kinds");
    sp_da_for(lib->kinds, kt) {
      if (spn_linkage_from_str(lib->kinds[kt]) == SPN_LIB_KIND_NONE) {
        spn_toml_loader_push_index(ctx, kt);
        spn_toml_loader_issue_at(ctx, SPN_ERR_CODEGEN_INVALID, lib->kinds[kt]);
        spn_toml_loader_pop(ctx);
      }
    }
    spn_toml_loader_pop(ctx);
    bool prebuilt = !sp_da_empty(lib->shared);
    spn_toml_loader_push_key(ctx, "shared");
    sp_da_for(lib->shared, st) {
      const spn_cg_shared_entry_t* entry = &lib->shared[st];
      spn_toml_loader_push_index(ctx, st);
      if (sp_str_empty(entry->path) && sp_str_empty(entry->stub)) {
        issue_missing_either(ctx, "path", "stub");
      }
      if (!sp_glob_parse_meta(entry->path).literal) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "path");
      }
      if (!sp_glob_parse_meta(entry->stub).literal) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "stub");
      }
      spn_toml_loader_pop(ctx);
    }
    spn_toml_loader_pop(ctx);
    if (!prebuilt && sp_da_empty(lib->source) && si_da_empty(info->source)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_MISSING_KEY, "source");
    }
    if (prebuilt && !sp_da_empty(lib->source)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "source");
    }
    if (prebuilt && !sp_da_empty(lib->kinds)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "kinds");
    }
    if (prebuilt && !sp_da_empty(lib->use)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "use");
    }
    bool linked = lib_links(lib);
    if (!linked && !sp_da_empty(lib->link_flags)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "link_flags");
    }
    if (!linked && !sp_da_empty(lib->linker_script)) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "linker_script");
    }
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_lib_only(spn_toml_loader_t* ctx, const collections_t* collections) {
  sp_carr_for(collections->items, ct) {
    const collection_t* collection = &collections->items[ct];
    if (collection->kind == SPN_TARGET_KIND_LIB) {
      continue;
    }
    spn_toml_loader_push_key(ctx, collection->key);
    sp_om_for(collection->targets, it) {
      const spn_cg_target_t* target = sp_str_om_at(collection->targets, it);
      spn_toml_loader_push_index(ctx, it);
      if (!sp_opt_is_null(target->link)) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "link");
      }
      if (!sp_da_empty(target->shared)) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "shared");
      }
      if (!sp_da_empty(target->publish.include)) {
        spn_toml_loader_push_key(ctx, "publish");
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "include");
        spn_toml_loader_pop(ctx);
      }
      spn_toml_loader_pop(ctx);
    }
    spn_toml_loader_pop(ctx);
  }
}

static void validate_c_only_sources(spn_toml_loader_t* ctx, sp_da(spn_cg_source_entry_t) source) {
  sp_da_for(source, it) {
    if (spn_lang_from_path(source[it].path) == SPN_LANG_CXX) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "source");
    }
  }
}

static void validate_entry_trees_no_work(spn_toml_loader_t* ctx, sp_da(spn_cg_source_entry_t) entries, const c8* key) {
  spn_toml_loader_push_key(ctx, key);
  sp_da_for(entries, it) {
    if (!sp_opt_is_null(entries[it].tree) && sp_opt_get(entries[it].tree) == SPN_TREE_WORK) {
      spn_toml_loader_push_index(ctx, it);
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "tree");
      spn_toml_loader_pop(ctx);
    }
  }
  spn_toml_loader_pop(ctx);
}

static void validate_publish_entry_trees(spn_toml_loader_t* ctx, sp_da(spn_cg_publish_entry_t) entries, const c8* key) {
  spn_toml_loader_push_key(ctx, key);
  sp_da_for(entries, it) {
    if (lower_tree(entries[it].tree) == SPN_TREE_WORK) {
      spn_toml_loader_push_index(ctx, it);
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "tree");
      spn_toml_loader_pop(ctx);
    }
  }
  spn_toml_loader_pop(ctx);
}

static void validate_publish_trees(spn_toml_loader_t* ctx, sp_da(spn_cg_publish_entry_t) include, sp_da(spn_cg_publish_entry_t) share) {
  spn_toml_loader_push_key(ctx, "publish");
  validate_publish_entry_trees(ctx, include, "include");
  validate_publish_entry_trees(ctx, share, "share");
  spn_toml_loader_pop(ctx);
}

static void validate_script_trees(spn_toml_loader_t* ctx, const spn_cg_build_script_t* script, const c8* key) {
  spn_toml_loader_push_key(ctx, key);
  validate_entry_trees_no_work(ctx, script->source, "source");
  validate_entry_trees_no_work(ctx, script->include, "include");
  spn_toml_loader_pop(ctx);
}

static void validate_target_trees(spn_toml_loader_t* ctx, const spn_cg_target_t* target) {
  spn_toml_loader_push_key(ctx, "source");
  sp_da_for(target->source, it) {
    const spn_cg_source_entry_t* source = &target->source[it];
    if (!sp_opt_is_null(source->tree) && sp_opt_get(source->tree) == SPN_TREE_WORK && !sp_glob_parse_meta(source->path).literal) {
      spn_toml_loader_push_index(ctx, it);
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "path");
      spn_toml_loader_pop(ctx);
    }
  }
  spn_toml_loader_pop(ctx);
  validate_publish_trees(ctx, target->publish.include, target->publish.share);
  validate_entry_trees_no_work(ctx, target->linker_script, "linker_script");
  spn_toml_loader_push_key(ctx, "shared");
  sp_da_for(target->shared, it) {
    if (lower_tree(target->shared[it].tree) == SPN_TREE_WORK) {
      spn_toml_loader_push_index(ctx, it);
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "tree");
      spn_toml_loader_pop(ctx);
    }
  }
  spn_toml_loader_pop(ctx);
}

static void validate_trees(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, const collections_t* collections) {
  sp_carr_for(collections->items, ct) {
    const collection_t* collection = &collections->items[ct];
    spn_toml_loader_push_key(ctx, collection->key);
    sp_om_for(collection->targets, it) {
      spn_toml_loader_push_index(ctx, it);
      validate_target_trees(ctx, sp_str_om_at(collection->targets, it));
      spn_toml_loader_pop(ctx);
    }
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_push_key(ctx, "package");
  validate_publish_trees(ctx, cg->package.publish.include, cg->package.publish.share);
  validate_script_trees(ctx, &cg->package.build, "build");
  validate_script_trees(ctx, &cg->package.configure, "configure");
  spn_toml_loader_pop(ctx);
}

// Build and configure scripts compile to wasm, where C++ would drag libc++
// into every module; they stay C
static void validate_c_only_scripts(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg) {
  spn_toml_loader_push_key(ctx, "package");
  spn_toml_loader_push_key(ctx, "build");
  validate_c_only_sources(ctx, cg->package.build.source);
  spn_toml_loader_pop(ctx);
  spn_toml_loader_push_key(ctx, "configure");
  validate_c_only_sources(ctx, cg->package.configure.source);
  spn_toml_loader_pop(ctx);
  spn_toml_loader_pop(ctx);
}

static void validate_platform(spn_toml_loader_t* ctx, const collections_t* collections) {
  sp_carr_for(collections->items, ct) {
    const collection_t* collection = &collections->items[ct];
    spn_toml_loader_push_key(ctx, collection->key);
    sp_om_for(collection->targets, it) {
      const spn_cg_target_t* target = sp_str_om_at(collection->targets, it);
      if (!sp_opt_is_null(target->windows.subsystem) && collection->kind == SPN_TARGET_KIND_LIB) {
        spn_toml_loader_push_index(ctx, it);
        spn_toml_loader_push_key(ctx, "windows");
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "subsystem");
        spn_toml_loader_pop(ctx);
        spn_toml_loader_pop(ctx);
      }
    }
    spn_toml_loader_pop(ctx);
  }
}

static void validate_system_dep_entries(spn_toml_loader_t* ctx, sp_da(spn_cg_system_dep_entry_t) entries) {
  spn_toml_loader_push_key(ctx, "system_deps");
  sp_da_for(entries, it) {
    bool lib = !sp_str_empty(entries[it].lib);
    bool framework = !sp_str_empty(entries[it].framework);
    spn_toml_loader_push_index(ctx, it);
    if (lib && framework) {
      spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "framework");
    }
    if (!lib && !framework) {
      issue_missing_either(ctx, "lib", "framework");
    }
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

static void validate_system_deps(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, const collections_t* collections) {
  sp_carr_for(collections->items, ct) {
    const collection_t* collection = &collections->items[ct];
    spn_toml_loader_push_key(ctx, collection->key);
    sp_om_for(collection->targets, it) {
      spn_toml_loader_push_index(ctx, it);
      validate_system_dep_entries(ctx, sp_str_om_at(collection->targets, it)->system_deps);
      spn_toml_loader_pop(ctx);
    }
    spn_toml_loader_pop(ctx);
  }

  spn_toml_loader_push_key(ctx, "package");
  validate_system_dep_entries(ctx, cg->package.system_deps);
  spn_toml_loader_push_key(ctx, "publish");
  validate_system_dep_entries(ctx, cg->package.publish.system_deps);
  spn_toml_loader_pop(ctx);
  spn_toml_loader_pop(ctx);
}

static void validate_staged_names(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, const collections_t* collections) {
  const c8* reserved [] = { "store", ".spn", "test", "example" };

  sp_carr_for(collections->items, ct) {
    const collection_t* collection = &collections->items[ct];
    if (collection->kind != SPN_TARGET_KIND_EXE && collection->kind != SPN_TARGET_KIND_TOOL) {
      continue;
    }
    spn_toml_loader_push_key(ctx, collection->key);
    sp_om_for(collection->targets, it) {
      const spn_cg_target_t* target = sp_str_om_at(collection->targets, it);
      spn_toml_loader_push_index(ctx, it);
      sp_carr_for(reserved, rt) {
        if (sp_str_equal_cstr(target->name, reserved[rt])) {
          spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "name");
        }
      }
      spn_toml_loader_pop(ctx);
    }
    spn_toml_loader_pop(ctx);
  }

  spn_toml_loader_push_key(ctx, "tool");
  sp_om_for(cg->tool, it) {
    const spn_cg_target_t* tool = sp_str_om_at(cg->tool, it);
    if (sp_str_om_has(cg->bin, tool->name)) {
      spn_toml_loader_push_index(ctx, it);
      spn_toml_loader_issue_at(ctx, SPN_ERR_CODEGEN_DUPLICATE_KEY, tool->name);
      spn_toml_loader_pop(ctx);
    }
  }
  spn_toml_loader_pop(ctx);
}

static void validate_names(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, const collections_t* collections) {
  spn_toml_loader_push_key(ctx, "package");
  validate_name(ctx, sp_str_lit("name"), cg->package.name);
  spn_toml_loader_pop(ctx);
  sp_carr_for(collections->items, ct) {
    const collection_t* collection = &collections->items[ct];
    spn_toml_loader_push_key(ctx, collection->key);
    sp_om_for(collection->targets, it) {
      spn_toml_loader_push_index(ctx, it);
      validate_name(ctx, sp_str_lit("name"), sp_str_om_at(collection->targets, it)->name);
      spn_toml_loader_pop(ctx);
    }
    spn_toml_loader_pop(ctx);
  }
  validate_staged_names(ctx, cg, collections);
}

static void validate_dep_entries(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, sp_da(spn_cg_target_dep_entry_t) entries) {
  spn_toml_loader_push_key(ctx, "deps");
  sp_da_for(entries, it) {
    if (!sp_str_om_has(cg->lib, entries[it].lib)) {
      spn_toml_loader_push_index(ctx, it);
      spn_toml_loader_issue_at(ctx, SPN_ERR_CODEGEN_INVALID, entries[it].lib);
      spn_toml_loader_pop(ctx);
    }
  }
  spn_toml_loader_pop(ctx);
}

static void validate_target_deps(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, const collections_t* collections) {
  sp_carr_for(collections->items, ct) {
    const collection_t* collection = &collections->items[ct];
    spn_toml_loader_push_key(ctx, collection->key);
    sp_om_for(collection->targets, it) {
      spn_toml_loader_push_index(ctx, it);
      validate_dep_entries(ctx, cg, sp_str_om_at(collection->targets, it)->deps);
      spn_toml_loader_pop(ctx);
    }
    spn_toml_loader_pop(ctx);
  }
}

static void validate_configs(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, si_da(config_t) configs, si_pkg_info_t* pkg) {
  spn_toml_loader_push_key(ctx, "config");
  si_da_for(configs, it) {
    const config_t* config = &configs[it];
    spn_toml_loader_push_index(ctx, it);
    validate_when(ctx, &config->when, pkg);
    validate_target_whens(ctx, &config->cg, pkg);
    validate_target_trees(ctx, &config->cg);
    validate_dep_entries(ctx, cg, config->cg.deps);
    validate_system_dep_entries(ctx, config->cg.system_deps);
    if (spn_codegen_when_present(&config->when)) {
      if (!sp_opt_is_null(config->cg.cxx.standard) || !sp_opt_is_null(config->cg.cxx.exceptions) || !sp_opt_is_null(config->cg.cxx.rtti)) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "cxx");
      }
      if (spn_codegen_os_version_present(&config->cg.macos.min_os)) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "macos");
      }
      if (!sp_opt_is_null(config->cg.windows.subsystem)) {
        spn_toml_loader_issue(ctx, SPN_ERR_CODEGEN_INVALID, "windows");
      }
    }
    spn_toml_loader_pop(ctx);
  }
  spn_toml_loader_pop(ctx);
}

void spn_manifest_lower(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, si_pkg_info_t* pkg) {
  collections_t collections = {
    .items = {
      { .key = "lib", .kind = SPN_TARGET_KIND_LIB, .targets = cg->lib },
      { .key = "bin", .kind = SPN_TARGET_KIND_EXE, .targets = cg->bin },
      { .key = "tool", .kind = SPN_TARGET_KIND_TOOL, .targets = cg->tool },
      { .key = "test", .kind = SPN_TARGET_KIND_TEST, .targets = cg->test },
      { .key = "example", .kind = SPN_TARGET_KIND_EXAMPLE, .targets = cg->example },
    },
  };

  lower_package(ctx, cg, pkg);
  si_da(config_t) configs = lower_configs(ctx, cg);
  lower_targets(ctx, cg, &collections, configs, pkg);
  lower_deps(ctx, cg, pkg);
  lower_options(ctx, cg, pkg);
  lower_stage(ctx, cg, pkg);

  validate_names(ctx, cg, &collections);
  validate_target_deps(ctx, cg, &collections);
  validate_lib_linkages(ctx, cg, pkg);
  validate_trees(ctx, cg, &collections);
  validate_lib_only(ctx, &collections);
  validate_c_only_scripts(ctx, cg);
  validate_platform(ctx, &collections);
  validate_system_deps(ctx, cg, &collections);
  validate_options(ctx, cg, pkg);
  validate_whens(ctx, cg, &collections, pkg);
  validate_configs(ctx, cg, configs, pkg);
}

void si_project_lower(spn_toml_loader_t* ctx, const spn_cg_manifest_t* cg, spn_project_t* project) {
  spn_manifest_lower(ctx, cg, &project->package);

  si_da(spn_requested_dep_t) deps = sp_zero;
  sp_da_for(cg->deps.test, it) {
    lower_dep(ctx, cg->deps.test[it].key, &cg->deps.test[it].value, SPN_DEP_KIND_TEST, &deps);
  }
  sp_da_for(cg->deps.tool, it) {
    lower_dep(ctx, cg->deps.tool[it].key, &cg->deps.tool[it].value, SPN_DEP_KIND_TOOL, &deps);
  }
  si_da_for_value(deps, dep) {
    si_da_push(ctx->mem, project->package.deps, dep);
  }

  lower_toolchains(ctx, cg, project);
  lower_profiles(ctx, cg, project);
  lower_indexes(ctx, cg, project);
  lower_patches(ctx, cg, project);

  validate_dep_whens(ctx, deps, &project->package);
  validate_profiles(ctx, cg);
  validate_option_sets(ctx, cg, project);
}
