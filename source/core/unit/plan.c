#include "core/types.h"
#include "ordered_map.h"
#include "unit/types.h"
#include "unit/unit.h"
#include "unit/closure/closure.h"

#include "sp.h"
#include "macro/macro.h"
#include "str/str.h"

#include "ctx/types.h"

#include "compiler/driver.h"
#include "compiler/rsp.h"
#include "dag/glob.h"
#include "error/error.h"
#include "enum/enum.h"
#include "intern/intern.h"
#include "paths/paths.h"
#include "pkg/pkg.h"
#include "profile/types.h"
#include "semver/compare.h"
#include "target/mutate.h"
#include "toolchain/toolchain.h"
#include "triple/triple.h"

static s32 compare_objects(const void* a, const void* b) {
  return sp_str_compare_alphabetical((*(spn_compile_unit_t* const*)a)->file.sub, (*(spn_compile_unit_t* const*)b)->file.sub);
}

static spn_err_t find_node(spn_units_t* u, spn_pkg_unit_t* pkg, sp_str_t tag, spn_node_ref_t* node) {
  si_da_for(pkg->user_nodes, it) {
    if (sp_str_equal(pkg->user_nodes[it].tag, tag)) {
      *node = (spn_node_ref_t) { .pkg = pkg, .index = (u32)it };
      return SPN_OK;
    }
  }
  return spn_err_emit(u->ctx, (spn_err_union_t) {
    .kind = SPN_ERR_NODE_UNKNOWN,
    .node = { .pkg = pkg->pkg.manifest->name.str, .tag = tag },
  });
}

static spn_err_t check_base(spn_units_t* u, spn_pkg_unit_t* pkg, spn_path_base_t base) {
  switch (base.kind) {
    case SPN_PATH_BASE_TREE: {
      return SPN_OK;
    }
    case SPN_PATH_BASE_NODE: {
      spn_node_ref_t node = sp_zero;
      return find_node(u, pkg, base.node, &node);
    }
  }
  sp_unreachable_return(SPN_ERROR);
}

sp_str_t si_object_name(sp_mem_t mem, const spn_target_unit_t* target, spn_path_t file) {
  sp_str_t extension = spn_cc_object_extension(target->pkg->build->toolchain->cc.driver);
  return sp_fmt(mem, "{}.{}", sp_fmt_str(sp_fs_get_name(file.sub)), sp_fmt_str(extension)).value;
}

static void add_object(spn_units_t* u, spn_target_unit_t* target, spn_path_t file, spn_path_base_t base, spn_lang_t lang) {
  spn_compile_unit_id_t id = {
    .target = target->id,
    .source = { .root = file.root, .sub = sp_intern(u->ctx->intern, file.sub).id },
  };
  if (si_om_has(u->objects, id)) {
    return;
  }

  si_om_insert(u->mem, u->objects, id, ((spn_compile_unit_t) {
    .id = id,
    .target = target,
    .lang = lang,
    .name = si_object_name(u->mem, target, file),
    .file = { .root = file.root, .sub = sp_intern_find(u->ctx->intern, id.source.sub) },
    .base = base,
  }));
  si_da_push(u->mem, target->objects, si_om_back(u->objects));
}

static spn_os_version_t max_os_version(spn_os_version_t current, spn_os_version_t candidate) {
  if (current.major != candidate.major) {
    return current.major < candidate.major ? candidate : current;
  }
  return current.minor < candidate.minor ? candidate : current;
}

static void push_requires(sp_mem_t mem, si_da(sp_str_t)* names, si_da(spn_requirement_t) requires, spn_requirement_kind_t kind) {
  si_da_for_value(requires, require) {
    bool present = require.kind != kind;
    si_da_for(*names, it) {
      present = present || sp_str_equal((*names)[it], require.name);
    }
    if (!present) {
      si_da_push(mem, *names, require.name);
    }
  }
}

static spn_linkage_requester_t static_requester(const spn_profile_info_t* profile) {
  if (!spn_ld_dynamic(profile->target)) {
    return SPN_LINKAGE_REQUESTER_NO_LOADER;
  }
  if (profile->request.linkage == SPN_LIB_KIND_STATIC) {
    return SPN_LINKAGE_REQUESTER_PROFILE;
  }
  if (profile->request.libc == SPN_RUNTIME_STATIC) {
    return SPN_LINKAGE_REQUESTER_LIBC;
  }
  return SPN_LINKAGE_REQUESTER_TARGET;
}

static spn_err_t linkage_err(spn_units_t* u, const spn_target_unit_t* lib, spn_linkage_t requested, spn_linkage_requester_t requester, sp_str_t consumer) {
  spn_linkage_set_t linkages = lib->target->info->linkages;
  sp_da(spn_linkage_t) supported = sp_da_new(u->ctx->events->mem, spn_linkage_t);
  if (linkages.shared) {
    sp_da_push(supported, SPN_LIB_KIND_SHARED);
  }
  if (linkages.static_lib) {
    sp_da_push(supported, SPN_LIB_KIND_STATIC);
  }
  return spn_err_emit(u->ctx, (spn_err_union_t) {
    .kind = SPN_ERR_TARGET_LINKAGE,
    .target = {
      .pkg = lib->pkg->pkg.manifest->name.str,
      .name = lib->target->info->name.str,
      .requested = spn_linkage_to_str(requested),
      .requester = requester,
      .consumer = consumer,
      .supported = supported,
    },
  });
}

static spn_err_t lower_link(spn_units_t* u, spn_target_unit_t* unit) {
  spn_pkg_unit_t* pkg = unit->pkg;
  spn_profile_info_t* profile = &pkg->build->profile;
  spn_cc_t* toolchain = &pkg->build->toolchain->cc;
  spn_cc_link_t* cc = &unit->link.cc;
  cc->args = unit->target->link_flags;
  cc->scripts = unit->target->linker_script;

  spn_cc_link_refusal_t refusal = si_cc_validate_link(toolchain, spn.host, profile, cc);
  switch (refusal.err) {
    case SPN_OK: {
      break;
    }
    case SPN_ERR_COMPILER_FEATURE_UNSUPPORTED: {
      return spn_err_emit(u->ctx, (spn_err_union_t) {
        .kind = refusal.err,
        .compiler = {
          .toolchain = toolchain->name.str,
          .target = profile->target,
          .host = spn.host,
          .feature = refusal.feature,
          .pkg = pkg->pkg.manifest->name.str,
          .name = unit->target->info->name.str,
          .frameworks = cc->frameworks,
        },
      });
    }
    case SPN_ERR_TOOLCHAIN_MSVC_LINKER_HOST: {
      return spn_err_emit(u->ctx, (spn_err_union_t) {
        .kind = refusal.err,
        .toolchain = {
          .name = toolchain->name.str,
          .target = profile->target,
          .host = spn.host,
        },
      });
    }
    default: {
      sp_unreachable_return(SPN_ERROR);
    }
  }
  sp_opt_set(unit->emit.link.plan, si_cc_render_link(u->mem, toolchain, profile, cc));
  return SPN_OK;
}

static spn_exports_plan_t render_exports(sp_mem_t mem, const spn_cc_t* toolchain, const spn_profile_info_t* profile, const spn_cc_link_plan_t* link, sp_str_t library) {
  return (spn_exports_plan_t) {
    .archive = si_cc_render_archive(mem, toolchain, profile),
    .format = link->exports,
    .rsp = spn_rsp_style(toolchain->driver),
    .library = library,
    .file_name = sp_fmt(mem, "{}.{}", sp_fmt_str(library), sp_fmt_str(spn_cc_exports_extension(link->exports))).value,
  };
}

static spn_err_t lower_target(spn_units_t* u, spn_target_unit_t* unit) {
  spn_pkg_unit_t* pkg = unit->pkg;
  spn_build_unit_t* build = pkg->build;
  si_target_t* target = unit->target;
  spn_profile_info_t* profile = &build->profile;
  spn_cc_t* toolchain = &build->toolchain->cc;
  sp_mem_t mem = u->mem;

  spn_cc_output_kind_t kind = SPN_CC_OUTPUT_EXE;
  bool links = true;
  bool archives = false;
  switch (target->info->kind) {
    case SPN_TARGET_KIND_EXE:
    case SPN_TARGET_KIND_TOOL: {
      unit->install = pkg->paths.bin;
      break;
    }
    case SPN_TARGET_KIND_LIB: {
      unit->install = pkg->paths.lib;
      kind = spn_triple_object_format(profile->target) == SPN_OBJ_WASM ? SPN_CC_OUTPUT_REACTOR : SPN_CC_OUTPUT_SHARED_LIB;
      links = unit->lib_kind == SPN_LIB_KIND_SHARED || unit->products.shared;
      archives = unit->products.static_lib;
      break;
    }
    case SPN_TARGET_KIND_TEST:
    case SPN_TARGET_KIND_EXAMPLE: {
      break;
    }
    case SPN_TARGET_KIND_CONFIGURE_METAPROGRAM:
    case SPN_TARGET_KIND_BUILD_METAPROGRAM: {
      kind = SPN_CC_OUTPUT_REACTOR;
      break;
    }
  }

  sp_mem_arena_marker_t scratch = sp_mem_begin_scratch();
  si_da(si_closure_entry_t) entries = sp_zero;
  si_closure_it_t it = si_closure_it(scratch.mem, SI_CLOSURE_STOP_AT_SHARED);
  si_closure_it_push(&it, unit);
  while (si_closure_it_next(&it)) {
    si_da_push(scratch.mem, entries, it.entry);
  }
  bool dynamic = links && kind != SPN_CC_OUTPUT_EXE;

  spn_link_plan_t* link = &unit->link;
  *link = (spn_link_plan_t) {
    .cc = {
      .kind = kind,
      .lang = unit->langs[SPN_LANG_CXX] ? SPN_LANG_CXX : SPN_LANG_C,
      .exceptions = unit->exceptions,
      .import_undefined = build->script,
      .min_os = target->info->macos.min_os,
      .subsystem = target->info->windows.subsystem,
    },
  };
  link->cc.min_os = max_os_version(link->cc.min_os, pkg->pkg.manifest->macos.min_os);
  si_da(spn_requirement_t) requires = sp_zero;
  si_da_for_value(unit->requires, require) {
    si_da_push(scratch.mem, requires, require);
  }
  const spn_target_unit_t* unlinkable = SP_NULLPTR;
  si_da_rfor(entries, et) {
    si_closure_entry_t* entry = &entries[et];
    switch (entry->yield) {
      case SI_CLOSURE_YIELD_PKG: {
        spn_pkg_unit_t* dep = entry->pkg;
        link->cc.min_os = max_os_version(link->cc.min_os, dep->pkg.manifest->macos.min_os);
        break;
      }
      case SI_CLOSURE_YIELD_LIB: {
        spn_target_unit_t* lib = entry->lib;
        link->cc.min_os = max_os_version(link->cc.min_os, lib->target->info->macos.min_os);
        if (lib->target->info->no_link || (si_da_empty(lib->target->source) && !lib->prebuilt.some)) {
          break;
        }
        switch (lib->lib_kind) {
          case SPN_LIB_KIND_SHARED: {
            si_da_push(mem, link->deps, ((spn_link_dep_t) { .lib = lib, .role = SPN_LINK_ROLE_SHARED }));
            break;
          }
          case SPN_LIB_KIND_STATIC: {
            spn_link_role_t role = dynamic && entry->public ? SPN_LINK_ROLE_WHOLE_ARCHIVE : SPN_LINK_ROLE_ARCHIVE;
            si_da_push(mem, link->deps, ((spn_link_dep_t) { .lib = lib, .role = role }));
            if (lib->langs[SPN_LANG_CXX]) {
              link->cc.lang = SPN_LANG_CXX;
            }
            link->cc.exceptions = link->cc.exceptions || lib->exceptions;
            si_da_for_value(lib->requires, require) {
              si_da_push(scratch.mem, requires, require);
            }
            break;
          }
          case SPN_LIB_KIND_NONE: {
            unlinkable = lib;
            break;
          }
        }
        break;
      }
    }
  }
  push_requires(mem, &link->cc.system_libs, requires, SPN_REQUIREMENT_HOST);
  push_requires(mem, &link->cc.system_libs, requires, SPN_REQUIREMENT_LIB);
  push_requires(mem, &link->cc.frameworks, requires, SPN_REQUIREMENT_FRAMEWORK);

  spn_cc_compile_t compile = {
    .cxx = {
      .standard = target->info->cxx.standard,
      .exceptions = unit->exceptions,
      .no_rtti = target->info->cxx.no_rtti,
    },
    .pic = target->info->kind == SPN_TARGET_KIND_LIB && spn_ld_dynamic(profile->target) && spn_triple_object_format(profile->target) != SPN_OBJ_COFF,
  };
  if (profile->target.os == SPN_OS_MACOS) {
    compile.min_os = link->cc.min_os;
  }
  si_da_for(build->include, it) {
    si_da_push(scratch.mem, compile.include, build->include[it]);
  }
  si_da_for(pkg->pkg.include, it) {
    si_da_push(scratch.mem, compile.include, pkg->pkg.include[it].path);
  }
  si_da_for(target->include, it) {
    si_da_push(scratch.mem, compile.include, target->include[it].path);
  }
  si_da_for_value(unit->includes, dep) {
    si_da_push(scratch.mem, compile.include, dep->paths.include);
  }
  si_da_for(build->define, it) {
    si_da_push(scratch.mem, compile.define, build->define[it]);
  }
  si_da_for(pkg->pkg.define, it) {
    si_da_push(scratch.mem, compile.define, pkg->pkg.define[it]);
  }
  si_da_for(target->define, it) {
    si_da_push(scratch.mem, compile.define, target->define[it]);
  }
  si_da_for(target->flags, it) {
    si_da_push(scratch.mem, compile.args, target->flags[it]);
  }
  si_da_for_value(unit->includes, dep) {
    if (dep == pkg) {
      continue;
    }
    si_da_for_value(dep->pkg.public_define, define) {
      si_da_push(scratch.mem, compile.define, define);
    }
  }
  sp_for(lang, SPN_LANG_COUNT) {
    if (unit->langs[lang]) {
      unit->compile[lang] = si_cc_render_compile(mem, toolchain, profile, (spn_lang_t)lang, &compile);
    }
  }
  sp_mem_end_scratch(scratch);

  if (links && unlinkable) {
    return linkage_err(u, unlinkable, SPN_LIB_KIND_STATIC, static_requester(profile), target->info->name.str);
  }

  si_da_for(link->deps, at) {
    spn_pkg_unit_t* dep = link->deps[at].lib->pkg;
    sp_for(bt, at) {
      spn_pkg_unit_t* other = link->deps[bt].lib->pkg;
      if (dep == other || dep->id.pkg.name != other->id.pkg.name) {
        continue;
      }
      bool ordered = spn_semver_le(dep->id.pkg.version, other->id.pkg.version);
      return spn_err_emit(u->ctx, (spn_err_union_t) {
        .kind = SPN_ERR_STATIC_DUPLICATE,
        .subject = dep->pkg.manifest->name.str,
        .static_dup = {
          .target = target->info->name.str,
          .low = ordered ? dep->id.pkg.version : other->id.pkg.version,
          .high = ordered ? other->id.pkg.version : dep->id.pkg.version,
        },
      });
    }
  }

  spn_target_emit_t* emit = &unit->emit;
  if (si_da_empty(target->source)) {
    if (!spn_path_empty(unit->prebuilt.value.path)) {
      emit->link.output = sp_fs_get_name(unit->prebuilt.value.path.sub);
    }
    return SPN_OK;
  }

  spn_triple_t triple = profile->target;
  sp_str_t name = target->info->name.str;
  if (archives) {
    emit->archive.output = sp_fmt(mem, triple.abi == SPN_ABI_MSVC ? "{}.lib" : "lib{}.a", sp_fmt_str(name)).value;
    sp_opt_set(emit->archive.plan, si_cc_render_archive(mem, toolchain, profile));
  }
  if (!links) {
    return SPN_OK;
  }

  spn_try(lower_link(u, unit));
  switch (kind) {
    case SPN_CC_OUTPUT_EXE: {
      switch (triple.os) {
        case SPN_OS_WINDOWS:      emit->link.output = sp_fmt(mem, "{}.exe", sp_fmt_str(name)).value; break;
        case SPN_OS_WASI:         emit->link.output = sp_fmt(mem, "{}.wasm", sp_fmt_str(name)).value; break;
        case SPN_OS_FREESTANDING: emit->link.output = sp_fmt(mem, spn_triple_object_format(triple) == SPN_OBJ_WASM ? "{}.wasm" : "{}.elf", sp_fmt_str(name)).value; break;
        case SPN_OS_LINUX:
        case SPN_OS_MACOS:        emit->link.output = name; break;
        case SPN_OS_NONE:         sp_unreachable_case();
      }
      if (emit->link.plan.value.pdb) {
        emit->link.pdb = sp_fmt(mem, "{}.pdb", sp_fmt_str(name)).value;
      }
      break;
    }
    case SPN_CC_OUTPUT_SHARED_LIB: {
      switch (triple.os) {
        case SPN_OS_WINDOWS: emit->link.output = sp_fmt(mem, "{}.dll", sp_fmt_str(name)).value; break;
        case SPN_OS_MACOS:   emit->link.output = sp_fmt(mem, "lib{}.dylib", sp_fmt_str(name)).value; break;
        case SPN_OS_LINUX:   emit->link.output = sp_fmt(mem, "lib{}.so", sp_fmt_str(name)).value; break;
        case SPN_OS_WASI:
        case SPN_OS_FREESTANDING:
        case SPN_OS_NONE:    sp_unreachable_case();
      }
      if (si_cc_link_implib(profile, kind)) {
        emit->link.implib = sp_fmt(mem, "{}.dll.lib", sp_fmt_str(name)).value;
      }
      if (emit->link.plan.value.pdb) {
        emit->link.pdb = sp_fmt(mem, "{}.dll.pdb", sp_fmt_str(name)).value;
      }
      sp_opt_set(emit->link.exports, render_exports(mem, toolchain, profile, &emit->link.plan.value, name));
      break;
    }
    case SPN_CC_OUTPUT_REACTOR: {
      emit->link.output = sp_fmt(mem, "{}.wasm", sp_fmt_str(name)).value;
      sp_opt_set(emit->link.exports, render_exports(mem, toolchain, profile, &emit->link.plan.value, name));
      break;
    }
  }
  return SPN_OK;
}

static spn_path_t staged_path(sp_mem_t mem, spn_target_unit_t* unit) {
  if (sp_str_empty(unit->emit.link.output)) {
    return sp_zero_s(spn_path_t);
  }

  sp_mem_arena_marker_t s = sp_mem_begin_scratch_for(mem);
  spn_path_t root = unit->pkg->build->paths.root;
  spn_path_t path = sp_zero;
  switch (unit->target->info->kind) {
    case SPN_TARGET_KIND_EXE:
    case SPN_TARGET_KIND_TOOL: {
      path = spn_path_join(mem, root, unit->emit.link.output);
      break;
    }
    case SPN_TARGET_KIND_TEST: {
      path = spn_path_join(mem, spn_path_join(s.mem, root, SP_LIT("test")), unit->emit.link.output);
      break;
    }
    case SPN_TARGET_KIND_EXAMPLE: {
      path = spn_path_join(mem, spn_path_join(s.mem, root, SP_LIT("example")), unit->emit.link.output);
      break;
    }
    case SPN_TARGET_KIND_LIB:
    case SPN_TARGET_KIND_CONFIGURE_METAPROGRAM:
    case SPN_TARGET_KIND_BUILD_METAPROGRAM: {
      break;
    }
  }
  sp_mem_end_scratch(s);
  return path;
}

static spn_err_t plan_new(spn_units_t* u, sp_mem_t scratch, spn_pkg_unit_t* root, si_da(spn_target_unit_t*) roots, spn_build_plan_t* plan) {
  *plan = sp_zero_s(spn_build_plan_t);

  si_om_for_each(u->scripts, pkg) {
    si_da_push(u->mem, plan->pkgs, pkg);
  }

  si_om_for_each(u->packages, pkg) {
    si_da_push(u->mem, plan->pkgs, pkg);
    spn_publish_plan_t publish = { .pkg = pkg };
    si_da_for_value(pkg->pkg.publish.entries, entry) {
      si_da_push(u->mem, publish.entries, entry);
    }
    si_om_for_each(pkg->pkg.targets, target) {
      si_da_for_value(target->publish, entry) {
        si_da_push(u->mem, publish.entries, entry);
      }
    }
    if (!si_da_empty(publish.entries)) {
      si_da_push(u->mem, plan->publishes, publish);
    }
    si_da_for(pkg->user_nodes, it) {
      spn_user_node_t* node = &pkg->user_nodes[it];
      if (!si_path_segment(node->tag)) {
        return spn_err_emit(u->ctx, (spn_err_union_t) {
          .kind = SPN_ERR_NODE_TAG,
          .node = { .pkg = pkg->pkg.manifest->name.str, .tag = node->tag },
        });
      }
      sp_for(prior, it) {
        if (sp_str_equal(pkg->user_nodes[prior].tag, node->tag)) {
          return spn_err_emit(u->ctx, (spn_err_union_t) {
            .kind = SPN_ERR_NODE_DUPLICATE,
            .node = { .pkg = pkg->pkg.manifest->name.str, .tag = node->tag },
          });
        }
      }
      si_da_push(u->mem, plan->nodes, node);
    }
    si_da_for_value(pkg->pkg.include, include) {
      spn_try(check_base(u, pkg, include.base));
    }
    si_da_for_value(publish.entries, entry) {
      spn_try(check_base(u, pkg, entry.source.base));
    }
  }

  si_om_for_each(u->targets, target) {
    si_da_push(u->mem, plan->targets, target);
    if (target->target->info->kind == SPN_TARGET_KIND_CONFIGURE_METAPROGRAM) {
      si_da_for_value(target->target->source, source) {
        bool found = false;
        switch (source.kind) {
          case SPN_SOURCE_FILE: {
            sp_path_t at = spn_path_at(&u->ctx->roots, source.path);
            sp_sys_file_meta_t meta = sp_zero;
            found = !sp_sys_get_path_metadata_s(at.dir, at.sub, &meta) && meta.kind == SP_FS_KIND_FILE;
            break;
          }
          case SPN_SOURCE_GLOB: {
            spn_dag_glob_it_t glob = spn_dag_glob_it_new(scratch, &u->ctx->roots, source.path);
            while (!found && spn_dag_glob_it_next(&glob)) {
              found = glob.entry.kind != SP_FS_KIND_DIR;
            }
            spn_dag_glob_it_deinit(&glob);
            break;
          }
        }
        if (!found) {
          return spn_err_emit(u->ctx, (spn_err_union_t) {
            .kind = source.kind == SPN_SOURCE_FILE ? SPN_ERR_CONFIGURE_SOURCE_MISSING : SPN_ERR_CONFIGURE_SOURCE_GLOB,
            .configure_source = {
              .name = target->pkg->pkg.manifest->name.str,
              .source = spn_path_str(&u->ctx->roots, u->ctx->events->mem, source.path),
            },
          });
        }
      }
    }

    if (si_da_empty(target->target->source) && si_da_empty(target->target->info->prebuilt)) {
      return spn_err_emit(u->ctx, (spn_err_union_t) {
        .kind = SPN_ERR_TARGET_NO_SOURCES,
        .target_no_sources = {
          .pkg = target->pkg->pkg.manifest->name.str,
          .name = target->target->info->name.str,
          .target = target->pkg->build->profile.target,
        },
      });
    }
    si_da_for_value(target->target->include, include) {
      spn_try(check_base(u, target->pkg, include.base));
    }
    si_da_for_value(target->target->source, source) {
      spn_lang_t lang = SPN_LANG_C;
      if (!spn_lang_from_path(source.path.sub, &lang)) {
        sp_unreachable_return(SPN_ERROR);
      }
      target->langs[lang] = true;
      spn_try(check_base(u, target->pkg, source.base));
      switch (source.kind) {
        case SPN_SOURCE_FILE: {
          add_object(u, target, source.path, source.base, lang);
          break;
        }
        case SPN_SOURCE_GLOB: {
          if (source.base.kind == SPN_PATH_BASE_NODE) {
            si_da_push(u->mem, target->node_globs, ((si_node_glob_t) { .path = source.path, .base = source.base, .lang = lang }));
            break;
          }
          u64 first = si_da_size(target->objects);
          bool matched = false;
          spn_dag_glob_it_t glob = spn_dag_glob_it_new(scratch, &u->ctx->roots, source.path);
          while (spn_dag_glob_it_next(&glob)) {
            if (glob.entry.kind != SP_FS_KIND_DIR) {
              matched = true;
              add_object(u, target, spn_path_join(scratch, glob.base, glob.entry.rel), source.base, lang);
            }
          }
          spn_dag_glob_it_deinit(&glob);
          if (glob.err || !matched) {
            return spn_err_emit(u->ctx, (spn_err_union_t) {
              .kind = glob.err ? SPN_ERR_TARGET_SOURCE_GLOB : SPN_ERR_TARGET_SOURCE_EMPTY,
              .target_source = {
                .pkg = target->pkg->pkg.manifest->name.str,
                .name = target->target->info->name.str,
                .source = spn_path_str(&u->ctx->roots, u->ctx->events->mem, source.path),
              },
            });
          }
          sp_os_qsort(target->objects + first, si_da_size(target->objects) - first, sizeof(*target->objects), compare_objects);
          break;
        }
      }
    }
    si_da_for_value(target->target->embed, embed) {
      spn_try(check_base(u, target->pkg, embed.base));
    }
    if (target->langs[SPN_LANG_CXX]) {
      spn_build_unit_t* build = target->pkg->build;
      if (spn_arg_empty(build->toolchain->cc.cxx.program)) {
        return spn_err_emit(u->ctx, (spn_err_union_t) {
          .kind = SPN_ERR_TOOLCHAIN_NO_CXX,
          .toolchain = { .name = build->toolchain->info->name.str },
        });
      }
      spn_cxx_exceptions_t exceptions = target->target->info->cxx.exceptions;
      bool wasm = spn_triple_object_format(build->profile.target) == SPN_OBJ_WASM;
      target->exceptions = wasm ? exceptions == SPN_CXX_EXCEPTIONS_ON : exceptions != SPN_CXX_EXCEPTIONS_OFF;
      if (wasm && target->exceptions && !build->profile.exceptions.declared) {
        return spn_err_emit(u->ctx, (spn_err_union_t) {
          .kind = SPN_ERR_COMPILER_FEATURE_UNSUPPORTED,
          .compiler = {
            .toolchain = build->toolchain->info->name.str,
            .target = build->profile.target,
            .host = u->ctx->host,
            .feature = SPN_CC_FEATURE_EXCEPTIONS,
            .pkg = target->pkg->pkg.manifest->name.str,
            .name = target->target->info->name.str,
            .candidates = spn_toolchain_exceptions_candidates(u->ctx->events->mem, &u->ctx->catalog, build->profile.target),
          },
        });
      }
    }
    if (si_da_empty(target->target->source)) {
      si_da_clear(target->requires);
    }
  }

  si_da_for_value(plan->targets, target) {
    spn_build_unit_t* build = target->pkg->build;
    if (build->profile.sdk.kind == SPN_SDK_HOST) {
      continue;
    }
    si_da(sp_str_t) libs = sp_zero;
    push_requires(u->ctx->events->mem, &libs, target->requires, SPN_REQUIREMENT_HOST);
    if (si_da_empty(libs)) {
      continue;
    }
    return spn_err_emit(u->ctx, (spn_err_union_t) {
      .kind = SPN_ERR_TARGET_HOST_DEPS,
      .host_deps = {
        .pkg = target->pkg->pkg.manifest->name.str,
        .name = target->target->info->name.str,
        .libs = libs,
        .toolchain = build->toolchain->info->name.str,
        .candidates = spn_toolchain_host_candidates(u->ctx->events->mem, &u->ctx->catalog),
        .target = build->profile.target,
        .host = u->ctx->host,
        .script = build->script,
      },
    });
  }

  si_da_for_value(plan->targets, target) {
    const spn_profile_dep_t* entry = target->pkg->resolved->profile_dep;
    if (target->target->info->kind != SPN_TARGET_KIND_LIB || !entry || sp_opt_is_null(entry->kind)) {
      continue;
    }
    if (!spn_linkage_set_has(target->target->info->linkages, entry->kind.value)) {
      return linkage_err(u, target, entry->kind.value, SPN_LINKAGE_REQUESTER_ROOT_MANIFEST, sp_str_lit(""));
    }
  }

  si_da_for_value(plan->targets, target) {
    target->products.static_lib = target->lib_kind == SPN_LIB_KIND_STATIC;
  }

  si_da_for_value(roots, target) {
    if (target->target->info->kind != SPN_TARGET_KIND_LIB) {
      continue;
    }
    const spn_profile_info_t* profile = &target->pkg->build->profile;
    bool image = spn_triple_object_format(profile->target) == SPN_OBJ_WASM || spn_ld_loader(profile->target, profile->linking);
    spn_linkage_set_t declared = target->target->info->linkages;
    target->products = (spn_linkage_set_t) {
      .static_lib = declared.static_lib && profile->emit.static_lib,
      .shared = declared.shared && profile->emit.shared && image,
    };
    if (!target->products.static_lib && !target->products.shared) {
      target->products = (spn_linkage_set_t) {
        .static_lib = target->lib_kind == SPN_LIB_KIND_STATIC,
        .shared = target->lib_kind != SPN_LIB_KIND_STATIC && image,
      };
    }
    if (!target->products.static_lib && !target->products.shared && !si_da_empty(target->target->source)) {
      return linkage_err(u, target, SPN_LIB_KIND_STATIC, static_requester(profile), sp_str_lit(""));
    }
  }

  si_da_for_value(plan->targets, target) {
    if (target->target->info->kind == SPN_TARGET_KIND_LIB && target->lib_kind != SPN_LIB_KIND_SHARED && !target->products.shared) {
      continue;
    }
    si_closure_it_t it = si_closure_it(scratch, SI_CLOSURE_STOP_AT_SHARED);
    si_closure_it_push(&it, target);
    while (si_closure_it_next(&it)) {
      if (it.entry.yield == SI_CLOSURE_YIELD_LIB && it.entry.lib->lib_kind == SPN_LIB_KIND_STATIC) {
        it.entry.lib->products.static_lib = true;
      }
    }
  }

  si_da_for_value(plan->targets, target) {
    spn_try(lower_target(u, target));
  }

  struct {
    si_ht(spn_path_t, spn_target_unit_t*) libs;
    si_ht(spn_path_t, spn_path_t) files;
  } claimed = sp_zero;
  si_ht_init_ex(scratch, claimed.libs, spn_path_on_hash, spn_path_on_compare);
  si_ht_init_ex(scratch, claimed.files, spn_path_on_hash, spn_path_on_compare);
  si_da_for_value(roots, exe) {
    spn_path_t staged = staged_path(u->mem, exe);
    if (spn_path_empty(staged)) {
      continue;
    }
    spn_stage_closure_t closure = {
      .exe = {
        .target = exe,
        .path = staged,
      },
    };
    spn_path_t dir = spn_path_parent(closure.exe.path);
    if (!sp_str_empty(exe->emit.link.pdb)) {
      closure.exe.pdb = spn_path_join(u->mem, dir, exe->emit.link.pdb);
    }
    si_closure_it_t it = si_closure_it(scratch, SI_CLOSURE_CHASE_SHARED);
    si_closure_it_push(&it, exe);
    while (si_closure_it_next(&it)) {
      if (it.entry.yield != SI_CLOSURE_YIELD_LIB) {
        continue;
      }
      spn_target_unit_t* lib = it.entry.lib;
      if (lib->lib_kind != SPN_LIB_KIND_SHARED || lib->target->info->no_link || sp_str_empty(lib->emit.link.output)) {
        continue;
      }
      spn_stage_entry_t entry = {
        .target = lib,
        .path = spn_path_join(u->mem, dir, lib->emit.link.output),
      };
      if (!sp_str_empty(lib->emit.link.pdb)) {
        entry.pdb = spn_path_join(u->mem, dir, lib->emit.link.pdb);
      }
      spn_target_unit_t** owner = si_ht_getp(claimed.libs, entry.path);
      if (owner && *owner != lib) {
        return spn_err_emit(u->ctx, (spn_err_union_t) {
          .kind = SPN_ERR_TARGET_COLLISION,
          .collision = {
            .exe = exe->target->info->name.str,
            .pkg = (*owner)->pkg->pkg.manifest->name.str,
            .other = lib->pkg->pkg.manifest->name.str,
            .name = lib->emit.link.output,
          },
        });
      }
      if (!owner) {
        si_ht_insert(scratch, claimed.libs, entry.path, lib);
      }
      si_da_push(u->mem, closure.libs, entry);
    }
    si_da_push(u->mem, plan->closures, closure);
  }

  si_da_for_ptr(plan->closures, closure) {
    spn_target_unit_t* exe = closure->exe.target;
    spn_build_unit_t* build = exe->pkg->build;
    const spn_profile_info_t* profile = &build->profile;
    bool cxx = exe->link.cc.lang == SPN_LANG_CXX;
    si_da_for_value(closure->libs, lib) {
      cxx = cxx || lib.target->link.cc.lang == SPN_LANG_CXX;
    }
    si_da(spn_path_t) files = cxx ? profile->staged.cxx : profile->staged.c;
    spn_path_t dir = spn_path_parent(closure->exe.path);
    si_da_for_value(files, file) {
      spn_path_t path = spn_path_join(u->mem, dir, sp_fs_get_name(file.sub));
      spn_target_unit_t** owner = si_ht_getp(claimed.libs, path);
      if (owner) {
        return spn_err_emit(u->ctx, (spn_err_union_t) {
          .kind = SPN_ERR_TOOLCHAIN_FILE_COLLISION,
          .toolchain_file_collision = {
            .toolchain = build->toolchain->info->name.str,
            .exe = exe->target->info->name.str,
            .pkg = (*owner)->pkg->pkg.manifest->name.str,
            .path = file,
          },
        });
      }
      spn_path_t* other = si_ht_getp(claimed.files, path);
      if (other && !spn_path_equal(*other, file)) {
        return spn_err_emit(u->ctx, (spn_err_union_t) {
          .kind = SPN_ERR_TOOLCHAIN_FILE_DUPLICATE,
          .toolchain_file_dup = {
            .toolchain = build->toolchain->info->name.str,
            .exe = exe->target->info->name.str,
            .path = file,
            .other = *other,
          },
        });
      }
      if (!other) {
        sp_path_t at = spn_path_at(&u->ctx->roots, file);
        sp_sys_file_meta_t meta = sp_zero;
        if (sp_sys_get_path_metadata_s(at.dir, at.sub, &meta) || meta.kind != SP_FS_KIND_FILE) {
          return spn_err_emit(u->ctx, (spn_err_union_t) {
            .kind = SPN_ERR_TOOLCHAIN_FILE_MISSING,
            .toolchain_file = {
              .toolchain = build->toolchain->info->name.str,
              .target = profile->target,
              .path = file,
            },
          });
        }
        si_ht_insert(scratch, claimed.files, path, file);
      }
      si_da_push(u->mem, closure->files, ((spn_stage_file_t) { .source = file, .path = path }));
    }
  }

  if (root) {
    spn_path_t project = spn_path_from_root(SPN_PATH_ROOT_PROJECT);
    si_da_for_value(root->pkg.manifest->stage, copy) {
      si_stage_plan_t stage = { .sub = copy.sub, .to = spn_path_join(u->mem, project, copy.to) };
      spn_try(find_node(u, root, copy.node, &stage.node));
      si_da_push(u->mem, plan->stages, stage);
    }
  }
  return SPN_OK;
}

spn_err_t spn_plan_new(spn_units_t* u, spn_pkg_unit_t* root, si_da(spn_target_unit_t*) roots, spn_build_plan_t* plan) {
  sp_mem_arena_marker_t scratch = sp_mem_begin_scratch();
  spn_err_t err = plan_new(u, scratch.mem, root, roots, plan);
  sp_mem_end_scratch(scratch);
  return err;
}
