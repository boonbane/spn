#include "compiler/types.h"
#include "hash_table/hash_table.h"
#include "sp.h"
#include "io/io.h"
#include "fs/fs.h"
#include "macro/macro.h"
#include "ctx/types.h"
#include "error/error.h"
#include "spn/core.h"
#include "spn/errors.h"
#include "event/types.h"
#include "core/types.h"
#include "unit/types.h"

#include "compiler/driver.h"
#include "compiler/rsp.h"
#include "core/core.h"
#include "enum/enum.h"
#include "event/event.h"
#include "expand/expand.h"
#include "expand/types.h"
#include "external/wasm/wasm.h"
#include "external/zig.h"
#include "op/op.h"
#include "paths/paths.h"
#include "semver/convert.h"
#include "str/str.h"
#include "session/session.h"
#include "thread_pool/thread_pool.h"
#include "dag/run.h"
#include "unit/unit.h"
#include "graph/build.h"
#include "graph/dag.h"
#include "graph/nodes/nodes.h"
#include "triple/triple.h"

static spn_dag_digest_t hash_embedding(const spn_path_roots_t* roots, spn_target_unit_t* unit) {
  spn_digest_ctx_t ctx = sp_zero;
  spn_digest_init(&ctx);
  spn_dag_hash_str(&ctx, sp_str_lit("spn.build.embed.v11"));
  spn_dag_hash_str(&ctx, unit->pkg->pkg.manifest->name.str);
  spn_dag_hash_str(&ctx, unit->target->info->name.str);
  spn_dag_hash_u8(&ctx, (u8)unit->target->info->kind);
  spn_profile_info_t* profile = &unit->pkg->build->profile;
  spn_dag_hash_u8(&ctx, (u8)profile->target.os);
  spn_dag_hash_u8(&ctx, (u8)profile->target.arch);
  spn_dag_hash_u8(&ctx, (u8)profile->target.abi);
  si_da_for(unit->target->embed, it) {
    spn_embed_t* embed = &unit->target->embed[it];
    spn_dag_hash_u8(&ctx, (u8)embed->source.kind);
    spn_dag_hash_path(&ctx, roots, embed->source.path);
    spn_dag_hash_u64(&ctx, si_da_size(embed->source.exclude));
    si_da_for_value(embed->source.exclude, exclude) {
      spn_dag_hash_path(&ctx, roots, exclude);
    }
    spn_dag_hash_str(&ctx, embed->dest);
    spn_dag_hash_str(&ctx, embed->types.data);
    spn_dag_hash_str(&ctx, embed->types.size);
  }
  return spn_dag_hash_final(&ctx);
}

static void hash_pin(spn_digest_ctx_t* ctx, const spn_source_pin_t* pin) {
  spn_dag_hash_u8(ctx, (u8)pin->kind);
  spn_dag_hash_str(ctx, pin->rev);
  spn_dag_hash_str(ctx, pin->dir);
  spn_dag_hash_u64(ctx, pin->patches);
}

static spn_event_subject_t pkg_unit_subject(const spn_pkg_unit_t* pkg) {
  return (spn_event_subject_t) {
    .pkg = pkg->pkg.manifest->name.str,
    .version = pkg->pkg.manifest->version,
    .unit = sp_hash_bytes(&pkg->id, sizeof(pkg->id), 0) >> 11,
    .triple = pkg->build->profile.target,
  };
}

static spn_event_subject_t target_unit_subject(const spn_target_unit_t* unit) {
  spn_event_subject_t subject = pkg_unit_subject(unit->pkg);
  subject.target = unit->target->info->name.str;
  return subject;
}

//////////////////
// CONSTRUCTION //
//////////////////
static void hash_publish(spn_digest_ctx_t* digest, const spn_path_roots_t* roots, const spn_publish_t* publish) {
  spn_dag_hash_u8(digest, (u8)publish->root);
  spn_dag_hash_path(digest, roots, publish->source.path);
  spn_dag_hash_u64(digest, si_da_size(publish->source.exclude));
  si_da_for_value(publish->source.exclude, exclude) {
    spn_dag_hash_path(digest, roots, exclude);
  }
  spn_dag_hash_str(digest, publish->dest);
}

static void hash_invocation(spn_digest_ctx_t* digest, const spn_path_roots_t* roots, const spn_invocation_t* base) {
  spn_dag_hash_arg(digest, roots, base->program);
  spn_dag_hash_args(digest, roots, base->args);
  spn_dag_hash_u64(digest, si_da_size(base->env));
  si_da_for(base->env, et) {
    spn_dag_hash_u64(digest, base->env[et].key);
    spn_dag_hash_args(digest, roots, base->env[et].values);
  }
  spn_dag_hash_u64(digest, base->path.count);
  sp_for(it, base->path.count) {
    spn_dag_hash_path(digest, roots, base->path.items[it]);
  }
  spn_dag_hash_u8(digest, (u8)base->echo.some);
  spn_dag_hash_str(digest, base->echo.value);
}

static spn_dag_digest_t hash_compile(const spn_path_roots_t* roots, const spn_compile_unit_t* unit) {
  spn_digest_ctx_t digest = sp_zero;
  spn_digest_init(&digest);
  spn_dag_hash_str(&digest, sp_str_lit("spn.build.compile.v7"));
  spn_dag_hash_u64(&digest, unit->target->pkg->build->toolchain->identity);
  hash_invocation(&digest, roots, &unit->target->compile[unit->lang].base);
  spn_dag_hash_path(&digest, roots, unit->file);
  return spn_dag_hash_final(&digest);
}

static spn_err_t add_publish_file(spn_dag_build_t* b, spn_dag_artifact_id_t source, spn_path_t dest) {
  spn_dag_t* g = b->graph;

  spn_digest_ctx_t digest = sp_zero;
  spn_digest_init(&digest);
  spn_dag_hash_str(&digest, sp_str_lit("spn.build.publish.file.v2"));
  spn_dag_hash_path(&digest, g->roots, dest);

  si_publish_file_t* ctx = sp_alloc_type(b->mem, si_publish_file_t);
  *ctx = (si_publish_file_t) {
    .source = source,
    .dest = spn_dag_add_file(g, dest),
  };
  spn_dag_action_id_t action = spn_dag_add_action(g, (spn_dag_action_config_t) {
    .identity = spn_dag_hash_final(&digest),
    .execute = si_on_publish_file,
    .user_data = ctx,
  });
  spn_dag_action_add_input(g, action, ctx->source);
  return spn_dag_action_add_output(g, action, ctx->dest);
}

static spn_dag_artifact_id_t add_log(spn_dag_t* g) {
  return spn_dag_add_output(g, sp_str_lit("log.txt"));
}

spn_err_t si_dag_build_add_compile(spn_dag_build_t* b, const si_compile_edges_t* edges, const spn_compile_unit_t* object, spn_dag_artifact_id_t* id) {
  spn_dag_t* g = b->graph;
  spn_target_unit_t* unit = object->target;

  si_compile_t* ctx = sp_alloc_type(b->mem, si_compile_t);
  *ctx = (si_compile_t) {
    .plan = &unit->compile[object->lang],
    .source = object->file,
    .subject = target_unit_subject(unit),
    .staged = b->session->staged,
    .libc = edges->libc,
    .header = edges->header,
  };
  spn_dag_action_id_t action = spn_dag_add_action(g, (spn_dag_action_config_t) {
    .kind = SPN_DAG_ACTION_DISCOVERED,
    .identity = hash_compile(g->roots, object),
    .execute = si_on_compile,
    .user_data = ctx,
  });
  if (object->base.kind != SPN_PATH_BASE_NODE) {
    spn_dag_action_add_input(g, action, spn_dag_add_file(g, object->file));
  }
  if (edges->libc.occupied) {
    spn_dag_action_add_input(g, action, edges->libc);
  }
  if (edges->header.occupied) {
    spn_dag_action_add_input(g, action, edges->header);
  }
  si_da_for(edges->needs, it) {
    spn_dag_action_add_order(g, action, edges->needs[it]);
  }

  ctx->object = spn_dag_add_output(g, object->name);
  spn_try(spn_dag_action_add_output(g, action, ctx->object));
  ctx->log = add_log(g);
  spn_try(spn_dag_action_add_output(g, action, ctx->log));
  if (unit->pkg->resolved->source == SPN_PKG_SOURCE_ROOT) {
    si_da_push(b->mem, b->logs, ((spn_dag_log_t) {
      .kind = SPN_DAG_LOG_COMPILE,
      .subject = ctx->subject,
      .source = object->file,
      .artifact = ctx->log,
    }));
  }
  *id = ctx->object;
  return SPN_OK;
}

static void add_receiver(spn_dag_build_t* b, si_expansion_t* expansion, spn_dag_action_id_t action) {
  if (!expansion) {
    return;
  }
  spn_dag_action_add_order(b->graph, action, expansion->output);
  si_da_push(b->mem, expansion->receivers, action);
}

static void hash_link_deps(spn_digest_ctx_t* digest, const spn_link_plan_t* link) {
  si_da_for(link->deps, it) {
    spn_link_dep_t* dep = &link->deps[it];
    spn_dag_hash_u8(digest, (u8)dep->role);
    spn_dag_hash_str(digest, dep->lib->pkg->pkg.manifest->name.str);
    spn_dag_hash_str(digest, dep->lib->target->info->name.str);
  }
}

static spn_err_t add_target(spn_dag_build_t* b, sp_mem_t mem, spn_target_unit_t* unit) {
  spn_dag_t* g = b->graph;
  spn_build_unit_t* build = unit->pkg->build;
  spn_toolchain_unit_t* toolchain = build->toolchain;
  const spn_link_plan_t* link = &unit->link;
  const spn_target_emit_t* emit = &unit->emit;
  bool root = unit->pkg->resolved->source == SPN_PKG_SOURCE_ROOT;

  si_dag_build_ids_t* build_ids = si_ht_getp(b->ids.builds, build);
  sp_assert(build_ids);
  spn_dag_artifact_id_t libc = build_ids->libc;

  si_dag_pkg_ids_t* pkg_ids = si_om_get(b->ids.packages, unit->pkg);
  sp_assert(pkg_ids);

  si_da(spn_dag_artifact_id_t) needs = sp_zero;
  si_da_for(pkg_ids->nodes, it) {
    si_da_push(mem, needs, pkg_ids->nodes[it]);
  }
  si_da_for_value(unit->includes, include) {
    si_dag_pkg_ids_t* dep = si_om_get(b->ids.packages, include);
    sp_assert(dep);
    if (dep->include.occupied) {
      si_da_push(mem, needs, dep->include);
    }
  }

  if (si_da_empty(unit->target->source)) {
    return SPN_OK;
  }

  spn_dag_target_ids_t* ids = sp_ht_getp(b->ids.targets, unit);
  sp_assert(ids);
  if (!ids->archive.occupied && !ids->link.occupied) {
    return SPN_OK;
  }

  spn_dag_embed_ids_t embed = sp_zero;
  if (!si_da_empty(unit->target->embed)) {
    sp_str_t name = unit->target->info->name.str;
    si_embed_t* ctx = sp_alloc_type(b->mem, si_embed_t);
    *ctx = (si_embed_t) {
      .unit = unit,
      .subject = target_unit_subject(unit),
      .object = spn_dag_add_output(g, sp_fmt(b->mem, "{}.embed.{}", sp_fmt_str(name), sp_fmt_str(spn_cc_object_extension(toolchain->cc.driver))).value),
      .header = spn_dag_add_output(g, sp_fmt(b->mem, "{}.embed.h", sp_fmt_str(name)).value),
    };
    embed = (spn_dag_embed_ids_t) {
      .action = spn_dag_add_action(g, (spn_dag_action_config_t) {
        .kind = SPN_DAG_ACTION_DISCOVERED,
        .identity = hash_embedding(g->roots, unit),
        .execute = si_on_embed,
        .user_data = ctx,
      }),
      .object = ctx->object,
      .header = ctx->header,
    };
    sp_ht_insert(b->ids.embeds, unit, embed);
    spn_try(spn_dag_action_add_output(g, embed.action, embed.object));
    spn_try(spn_dag_action_add_output(g, embed.action, embed.header));
    si_da_for(pkg_ids->nodes, it) {
      spn_dag_action_add_order(g, embed.action, pkg_ids->nodes[it]);
    }
    si_da_for(unit->target->embed, it) {
      spn_embed_t* entry = &unit->target->embed[it];
      if (entry->source.kind == SPN_SOURCE_FILE && entry->source.base.kind != SPN_PATH_BASE_NODE) {
        spn_dag_action_add_input(g, embed.action, spn_dag_add_file(g, entry->source.path));
      }
    }
  }

  si_compile_edges_t edges = { .libc = libc, .header = embed.header, .needs = needs };

  si_da(spn_dag_artifact_id_t) object_ids = sp_zero;
  si_da_for_value(unit->objects, object) {
    spn_dag_artifact_id_t id = sp_zero;
    spn_try(si_dag_build_add_compile(b, &edges, object, &id));
    si_da_push(b->mem, object_ids, id);
  }
  if (embed.action.occupied) {
    si_da_push(b->mem, object_ids, embed.object);
  }

  si_expansion_t* expansion = SP_NULLPTR;
  if (!si_da_empty(unit->node_globs)) {
    expansion = sp_alloc_type(b->mem, si_expansion_t);
    *expansion = (si_expansion_t) {
      .mem = b->mem,
      .target = unit,
      .edges = { .libc = libc, .header = embed.header },
      .output = spn_dag_add_output(g, sp_str_lit("sources.txt")),
    };

    spn_dag_action_id_t action = spn_dag_add_action(g, (spn_dag_action_config_t) {
      .kind = SPN_DAG_ACTION_UNCACHEABLE,
      .execute = si_on_expand,
      .user_data = expansion,
    });
    if (libc.occupied) {
      spn_dag_action_add_order(g, action, libc);
    }
    if (embed.header.occupied) {
      spn_dag_action_add_order(g, action, embed.header);
    }
    si_da_for(needs, it) {
      spn_dag_action_add_order(g, action, needs[it]);
      si_da_push(b->mem, expansion->edges.needs, needs[it]);
    }
    spn_try(spn_dag_action_add_output(g, action, expansion->output));
    si_om_insert(b->mem, b->expansions, action, expansion);
  }

  si_da(spn_dag_artifact_id_t) link_inputs = sp_zero;
  si_da_for(object_ids, it) {
    si_da_push(mem, link_inputs, object_ids[it]);
  }
  spn_dag_build_objects_t link_objects = { .kind = SPN_DAG_BUILD_OBJECTS_DIRECT, .ids = object_ids, .expansion = expansion };
  if (spn.host.os == SPN_OS_WINDOWS) {
    si_rsp_t* rsp = sp_alloc_type(b->mem, si_rsp_t);
    *rsp = (si_rsp_t) {
      .style = spn_rsp_style(toolchain->cc.driver),
      .objects = object_ids,
      .expansion = expansion,
    };

    spn_digest_ctx_t digest = sp_zero;
    spn_digest_init(&digest);
    spn_dag_hash_str(&digest, sp_str_lit("spn.build.rsp.v3"));
    spn_dag_hash_u8(&digest, (u8)rsp->style);
    spn_dag_hash_str(&digest, unit->pkg->pkg.manifest->name.str);
    spn_dag_hash_str(&digest, unit->target->info->name.str);

    spn_dag_action_id_t action = spn_dag_add_action(g, (spn_dag_action_config_t) {
      .identity = spn_dag_hash_final(&digest),
      .execute = si_on_write_rsp,
      .user_data = rsp,
    });
    si_da_for(object_ids, it) {
      spn_dag_action_add_input(g, action, object_ids[it]);
    }
    add_receiver(b, expansion, action);
    spn_dag_artifact_id_t file = spn_dag_add_output(g, sp_str_lit("objects.rsp"));
    rsp->output = file;
    spn_try(spn_dag_action_add_output(g, action, file));

    si_da_push(mem, link_inputs, file);
    link_objects = (spn_dag_build_objects_t) { .kind = SPN_DAG_BUILD_OBJECTS_RSP, .rsp = file };
  }

  if (!sp_opt_is_null(emit->archive.plan)) {
    si_archive_t* ctx = sp_alloc_type(b->mem, si_archive_t);
    *ctx = (si_archive_t) {
      .plan = &emit->archive.plan.value,
      .file_name = emit->archive.output,
      .subject = target_unit_subject(unit),
      .objects = link_objects,
      .output = ids->archive,
      .log = add_log(g),
    };

    spn_digest_ctx_t digest = sp_zero;
    spn_digest_init(&digest);
    spn_dag_hash_str(&digest, sp_str_lit("spn.build.archive.v3"));
    spn_dag_hash_u64(&digest, toolchain->identity);
    hash_invocation(&digest, g->roots, &emit->archive.plan.value.base);
    spn_dag_action_id_t action = spn_dag_add_action(g, (spn_dag_action_config_t) {
      .identity = spn_dag_hash_final(&digest),
      .execute = si_on_archive,
      .user_data = ctx,
    });
    si_da_for(link_inputs, it) {
      spn_dag_action_add_input(g, action, link_inputs[it]);
    }
    add_receiver(b, expansion, action);
    spn_try(spn_dag_action_add_output(g, action, ids->archive));
    spn_try(spn_dag_action_add_output(g, action, ctx->log));
    if (root) {
      si_da_push(b->mem, b->logs, ((spn_dag_log_t) {
        .kind = SPN_DAG_LOG_LINK,
        .subject = ctx->subject,
        .file_name = ctx->file_name,
        .artifact = ctx->log,
      }));
    }
  }

  if (!sp_opt_is_null(emit->link.plan)) {
    const spn_cc_link_plan_t* plan = &emit->link.plan.value;
    si_link_t* ctx = sp_alloc_type(b->mem, si_link_t);
    *ctx = (si_link_t) {
      .plan = plan,
      .file_name = emit->link.output,
      .subject = target_unit_subject(unit),
      .objects = link_objects,
      .libc = libc,
      .output = ids->link,
      .implib = ids->implib,
      .pdb = ids->pdb,
      .log = add_log(g),
    };
    si_da_for(link->deps, it) {
      spn_link_dep_t* dep = &link->deps[it];
      spn_dag_target_ids_t* lib = sp_ht_getp(b->ids.targets, dep->lib);
      sp_assert(lib);
      switch (dep->role) {
        case SPN_LINK_ROLE_ARCHIVE: {
          si_da_push(b->mem, ctx->deps.archives, lib->archive);
          break;
        }
        case SPN_LINK_ROLE_SHARED: {
          si_da_push(b->mem, ctx->deps.shared, lib->implib.occupied ? lib->implib : lib->link);
          break;
        }
        case SPN_LINK_ROLE_WHOLE_ARCHIVE: {
          si_da_push(b->mem, ctx->deps.whole_archives, lib->archive);
          break;
        }
      }
    }

    if (!sp_opt_is_null(emit->link.exports)) {
      const spn_exports_plan_t* exports = &emit->link.exports.value;
      si_exports_t* exports_ctx = sp_alloc_type(b->mem, si_exports_t);
      *exports_ctx = (si_exports_t) {
        .archive = &exports->archive,
        .format = exports->format,
        .rsp = exports->rsp,
        .library = exports->library,
        .subject = target_unit_subject(unit),
        .objects = link_objects,
        .whole_archives = ctx->deps.whole_archives,
      };

      spn_digest_ctx_t digest = sp_zero;
      spn_digest_init(&digest);
      spn_dag_hash_cstr(&digest, "spn.build.exports.v8");
      spn_dag_hash_u64(&digest, toolchain->identity);
      spn_dag_hash_s32(&digest, exports->format);
      spn_dag_hash_s32(&digest, exports->rsp);
      spn_dag_hash_str(&digest, exports->library);
      hash_link_deps(&digest, link);
      spn_dag_action_id_t action = spn_dag_add_action(g, (spn_dag_action_config_t) {
        .identity = spn_dag_hash_final(&digest),
        .execute = si_on_write_exports,
        .user_data = exports_ctx,
      });
      si_da_for(link_inputs, it) {
        spn_dag_action_add_input(g, action, link_inputs[it]);
      }
      add_receiver(b, expansion, action);
      si_da_for(ctx->deps.whole_archives, it) {
        spn_dag_action_add_input(g, action, ctx->deps.whole_archives[it]);
      }
      ctx->exports = spn_dag_add_output(g, exports->file_name);
      exports_ctx->output = ctx->exports;
      spn_try(spn_dag_action_add_output(g, action, ctx->exports));
      si_da_push(mem, link_inputs, ctx->exports);
    }

    spn_digest_ctx_t digest = sp_zero;
    spn_digest_init(&digest);
    spn_dag_hash_str(&digest, sp_str_lit("spn.build.link.v11"));
    spn_dag_hash_u64(&digest, toolchain->identity);
    hash_invocation(&digest, g->roots, &plan->base);
    spn_dag_hash_args(&digest, g->roots, plan->tail);
    hash_link_deps(&digest, link);
    spn_dag_action_id_t action = spn_dag_add_action(g, (spn_dag_action_config_t) {
      .identity = spn_dag_hash_final(&digest),
      .execute = si_on_link,
      .user_data = ctx,
    });
    si_da_for(link_inputs, it) {
      spn_dag_action_add_input(g, action, link_inputs[it]);
    }
    add_receiver(b, expansion, action);
    si_da_for(link->cc.scripts, it) {
      spn_dag_artifact_id_t script = spn_dag_add_file(g, link->cc.scripts[it]);
      spn_dag_action_add_input(g, action, script);
      si_da_push(b->mem, ctx->scripts, script);
    }
    si_da_for(ctx->deps.archives, it) {
      spn_dag_action_add_input(g, action, ctx->deps.archives[it]);
    }
    si_da_for(ctx->deps.shared, it) {
      spn_dag_action_add_input(g, action, ctx->deps.shared[it]);
    }
    si_da_for(ctx->deps.whole_archives, it) {
      spn_dag_action_add_input(g, action, ctx->deps.whole_archives[it]);
    }
    if (libc.occupied) {
      spn_dag_action_add_input(g, action, libc);
    }
    spn_try(spn_dag_action_add_output(g, action, ids->link));
    if (ids->implib.occupied) {
      spn_try(spn_dag_action_add_output(g, action, ids->implib));
    }
    if (ids->pdb.occupied) {
      spn_try(spn_dag_action_add_output(g, action, ids->pdb));
    }
    spn_try(spn_dag_action_add_output(g, action, ctx->log));
    if (root) {
      si_da_push(b->mem, b->logs, ((spn_dag_log_t) {
        .kind = SPN_DAG_LOG_LINK,
        .subject = ctx->subject,
        .file_name = ctx->file_name,
        .artifact = ctx->log,
      }));
    }

    if (toolchain->cc.driver == SPN_CC_DRIVER_ZIG) {
      spn_cc_link_t stub_link = {
        .kind = link->cc.kind,
        .lang = link->cc.lang,
        .system_libs = link->cc.system_libs,
        .min_os = link->cc.min_os,
      };
      spn_zig_stub_t stub = spn_zig_stub(b->mem, &build->profile, &stub_link);

      spn_digest_ctx_t warm_digest = sp_zero;
      spn_digest_init(&warm_digest);
      spn_dag_hash_str(&warm_digest, sp_str_lit("spn.build.warm.v1"));
      spn_dag_hash_u64(&warm_digest, toolchain->identity);
      spn_dag_hash_u64(&warm_digest, toolchain->generation);
      spn_dag_hash_u8(&warm_digest, (u8)stub.triple.arch);
      spn_dag_hash_u8(&warm_digest, (u8)stub.triple.os);
      spn_dag_hash_u8(&warm_digest, (u8)stub.triple.abi);
      spn_dag_hash_u64(&warm_digest, stub.min_os.major);
      spn_dag_hash_u64(&warm_digest, stub.min_os.minor);
      spn_dag_hash_u8(&warm_digest, (u8)stub.kind);
      spn_dag_hash_u8(&warm_digest, (u8)stub.lang);
      spn_dag_hash_u8(&warm_digest, (u8)stub.is_static);
      spn_dag_hash_u8(&warm_digest, (u8)stub.strip);
      spn_dag_hash_u64(&warm_digest, stub.sanitizers);
      spn_dag_hash_u64(&warm_digest, stub.sdk);
      spn_dag_hash_strs(&warm_digest, stub.system_libs);
      spn_dag_digest_t identity = spn_dag_hash_final(&warm_digest);

      spn_dag_artifact_id_t stamp = sp_zero;
      spn_dag_artifact_id_t* existing = sp_ht_getp(b->ids.warm, identity);
      if (existing) {
        stamp = *existing;
      }
      else {
        sp_str_t name = spn_zig_stub_name(b->mem, &stub);
        si_zig_warmup_t* warm = sp_alloc_type(b->mem, si_zig_warmup_t);
        *warm = (si_zig_warmup_t) {
          .cc = &toolchain->cc,
          .profile = &build->profile,
          .libc = libc,
          .link = stub_link,
          .name = name,
          .triple = spn_triple_to_str(b->mem, stub.triple),
        };

        spn_dag_action_id_t warm_action = spn_dag_add_action(g, (spn_dag_action_config_t) {
          .identity = identity,
          .execute = si_on_zig_warmup,
          .user_data = warm,
        });
        spn_dag_action_add_input(g, warm_action, spn_dag_add_file(g, spn_path(b->mem, SPN_DIR_ID_RUNTIME, "zig/stub.c")));
        if (libc.occupied) {
          spn_dag_action_add_input(g, warm_action, libc);
        }
        stamp = spn_dag_add_output(g, name);
        warm->stamp = stamp;
        spn_try(spn_dag_action_add_output(g, warm_action, stamp));
        sp_ht_insert(b->ids.warm, identity, stamp);
      }
      spn_dag_action_add_input(g, action, stamp);
    }
  }

  if (!spn_path_empty(unit->install)) {
    if (ids->archive.occupied) {
      spn_try(add_publish_file(b, ids->archive, spn_path_join(b->mem, unit->install, emit->archive.output)));
    }
    if (ids->link.occupied) {
      spn_try(add_publish_file(b, ids->link, spn_path_join(b->mem, unit->install, emit->link.output)));
    }
    if (ids->implib.occupied) {
      spn_try(add_publish_file(b, ids->implib, spn_path_join(b->mem, unit->install, emit->link.implib)));
    }
    if (ids->pdb.occupied) {
      spn_try(add_publish_file(b, ids->pdb, spn_path_join(b->mem, unit->install, emit->link.pdb)));
    }
  }

  return SPN_OK;
}

spn_err_t si_dag_build_lower(spn_dag_build_t* b, const spn_build_plan_t* plan) {
  spn_dag_t* g = b->graph;

  si_da_for_value(plan->pkgs, pkg) {
    si_om_insert(b->mem, b->ids.packages, pkg, sp_zero_s(si_dag_pkg_ids_t));
  }

  si_da_for_value(plan->targets, target) {
    spn_build_unit_t* build = target->pkg->build;
    if (!si_ht_getp(b->ids.builds, build)) {
      si_dag_build_ids_t ids = sp_zero;
      if (build->profile.libc.some) {
        spn_libc_t* paths = &build->profile.libc.value;

        spn_digest_ctx_t digest = sp_zero;
        spn_digest_init(&digest);
        spn_dag_hash_str(&digest, sp_str_lit("spn.build.libc.v3"));
        spn_dag_hash_path(&digest, g->roots, paths->include);
        spn_dag_hash_path(&digest, g->roots, paths->sys_include);
        spn_dag_hash_path(&digest, g->roots, paths->crt);
        spn_dag_hash_path(&digest, g->roots, paths->msvc_lib);
        spn_dag_hash_path(&digest, g->roots, paths->kernel32_lib);

        si_libc_t* ctx = sp_alloc_type(b->mem, si_libc_t);
        *ctx = (si_libc_t) { .libc = paths };
        spn_dag_action_id_t action = spn_dag_add_action(g, (spn_dag_action_config_t) {
          .identity = spn_dag_hash_final(&digest),
          .execute = si_on_write_libc,
          .user_data = ctx,
        });
        ids.libc = spn_dag_add_output(g, sp_str_lit("libc.txt"));
        ctx->output = ids.libc;
        spn_try(spn_dag_action_add_output(g, action, ids.libc));
      }
      si_ht_insert(b->mem, b->ids.builds, build, ids);
    }
    spn_toolchain_unit_t* toolchain = build->toolchain;
    si_dag_build_ids_t* build_ids = si_ht_getp(b->ids.builds, build);
    sp_for(lang, SPN_LANG_COUNT) {
      if (!target->langs[lang] || build_ids->stdinc[lang].occupied) {
        continue;
      }

      spn_cc_stdinc_plan_t stdinc = si_cc_render_stdinc(b->mem, &toolchain->cc, &build->profile, (spn_lang_t)lang);
      spn_dag_action_config_t config = sp_zero;
      switch (stdinc.kind) {
        case SPN_CC_STDINC_NONE: {
          continue;
        }
        case SPN_CC_STDINC_FRAGMENT: {
          config.execute = si_on_stdinc_fragment;
          break;
        }
        case SPN_CC_STDINC_SEARCH_LIST: {
          config.execute = si_on_stdinc_search_list;
          break;
        }
      }

      spn_digest_ctx_t digest = sp_zero;
      spn_digest_init(&digest);
      spn_dag_hash_str(&digest, sp_str_lit("spn.build.stdinc.v1"));
      spn_dag_hash_u64(&digest, toolchain->identity);
      spn_dag_hash_u8(&digest, (u8)stdinc.kind);
      hash_invocation(&digest, g->roots, &stdinc.query);
      hash_invocation(&digest, g->roots, &stdinc.builtin);
      config.identity = spn_dag_hash_final(&digest);

      spn_dag_artifact_id_t* existing = si_ht_getp(b->ids.stdinc, config.identity);
      if (existing) {
        build_ids->stdinc[lang] = *existing;
        continue;
      }

      si_stdinc_t* ctx = sp_alloc_type(b->mem, si_stdinc_t);
      *ctx = (si_stdinc_t) {
        .plan = stdinc,
        .toolchain = toolchain->cc.name.str,
        .libc = build_ids->libc,
        .output = spn_dag_add_output(g, sp_str_lit("stdinc.txt")),
      };
      config.user_data = ctx;
      spn_dag_action_id_t action = spn_dag_add_action(g, config);
      if (build_ids->libc.occupied) {
        spn_dag_action_add_input(g, action, build_ids->libc);
      }
      spn_try(spn_dag_action_add_output(g, action, ctx->output));
      si_ht_insert(b->mem, b->ids.stdinc, config.identity, ctx->output);
      build_ids->stdinc[lang] = ctx->output;
    }

    if (!sp_opt_is_null(target->prebuilt)) {
      spn_dag_target_ids_t ids = sp_zero;
      if (!spn_path_empty(target->prebuilt.value.path)) {
        ids.link = spn_dag_add_file(g, target->prebuilt.value.path);
      }
      if (!spn_path_empty(target->prebuilt.value.stub)) {
        ids.implib = spn_dag_add_file(g, target->prebuilt.value.stub);
      }
      sp_ht_insert(b->ids.targets, target, ids);
      continue;
    }
    spn_dag_target_ids_t ids = sp_zero;
    if (!sp_str_empty(target->emit.archive.output)) {
      ids.archive = spn_dag_add_output(g, target->emit.archive.output);
    }
    if (!sp_str_empty(target->emit.link.output)) {
      ids.link = spn_dag_add_output(g, target->emit.link.output);
    }
    if (!sp_str_empty(target->emit.link.implib)) {
      ids.implib = spn_dag_add_output(g, target->emit.link.implib);
    }
    if (!sp_str_empty(target->emit.link.pdb)) {
      ids.pdb = spn_dag_add_output(g, target->emit.link.pdb);
    }
    sp_ht_insert(b->ids.targets, target, ids);
  }

  si_da(spn_dag_action_id_t) nodes = sp_zero;
  si_da_for_value(plan->nodes, node) {
    spn_pkg_unit_t* pkg = node->unit;
    spn_dag_artifact_id_t script = sp_zero;
    if (!sp_str_empty(node->fn)) {
      spn_dag_target_ids_t* ids = sp_ht_getp(b->ids.targets, pkg->metaprogram);
      sp_assert(ids);
      script = ids->link;
    }

    spn_digest_ctx_t digest = sp_zero;
    spn_digest_init(&digest);
    spn_dag_hash_str(&digest, sp_str_lit("spn.build.user.v13"));
    spn_dag_hash_str(&digest, pkg->pkg.manifest->name.str);
    spn_dag_hash_u64(&digest, pkg->fingerprint);
    hash_pin(&digest, &pkg->pin);
    spn_dag_hash_str(&digest, node->tag);
    spn_dag_hash_str(&digest, node->fn);
    si_da_for_value(node->deps, dep) {
      spn_dag_hash_str(&digest, spn_node_deref(dep)->tag);
    }

    spn_path_base_t base = { .kind = SPN_PATH_BASE_NODE, .node = node->tag };
    si_user_node_t* ctx = sp_alloc_type(b->mem, si_user_node_t);
    *ctx = (si_user_node_t) {
      .node = node,
      .subject = pkg_unit_subject(pkg),
      .script = script,
      .tree = spn_dag_add_tree(g, si_tree_path(b->mem, g->roots, pkg->paths.roots, base, sp_str_lit(""))),
    };
    spn_dag_action_id_t action = spn_dag_add_action(g, (spn_dag_action_config_t) {
      .kind = SPN_DAG_ACTION_DISCOVERED,
      .identity = spn_dag_hash_final(&digest),
      .execute = si_on_user_node,
      .user_data = ctx,
    });
    if (script.occupied) {
      spn_dag_action_add_input(g, action, script);
    }
    spn_try(spn_dag_action_add_output(g, action, ctx->tree));

    si_dag_pkg_ids_t* pkg_ids = si_om_get(b->ids.packages, pkg);
    sp_assert(pkg_ids);
    si_da_push(b->mem, pkg_ids->nodes, ctx->tree);
    si_da_push(b->mem, nodes, action);
  }

  si_da_for(plan->nodes, it) {
    si_da_for_value(plan->nodes[it]->deps, dep) {
      si_dag_pkg_ids_t* linked = si_om_get(b->ids.packages, dep.pkg);
      sp_assert(linked);
      spn_dag_action_add_order(g, nodes[it], linked->nodes[dep.index]);
    }
  }

  si_da_for(plan->publishes, i) {
    spn_publish_plan_t* publish = &plan->publishes[i];
    spn_pkg_unit_t* pkg = publish->pkg;

    spn_digest_ctx_t digest = sp_zero;
    spn_digest_init(&digest);
    spn_dag_hash_str(&digest, sp_str_lit("spn.build.publish.v3"));
    spn_dag_hash_str(&digest, pkg->pkg.manifest->name.str);
    hash_pin(&digest, &pkg->pin);
    si_da_for(publish->entries, it) {
      hash_publish(&digest, g->roots, &publish->entries[it]);
    }

    si_publish_t* ctx = sp_alloc_type(b->mem, si_publish_t);
    *ctx = (si_publish_t) {
      .pkg = pkg->pkg.manifest->name.str,
      .entries = publish->entries,
      .include = spn_dag_add_tree(g, pkg->paths.include),
      .share = spn_dag_add_tree(g, pkg->paths.share),
    };
    si_dag_pkg_ids_t* ids = si_om_get(b->ids.packages, pkg);
    sp_assert(ids);
    ids->include = ctx->include;
    spn_dag_action_id_t action = spn_dag_add_action(g, (spn_dag_action_config_t) {
      .kind = SPN_DAG_ACTION_DISCOVERED,
      .identity = spn_dag_hash_final(&digest),
      .execute = si_on_publish,
      .user_data = ctx,
    });
    spn_try(spn_dag_action_add_output(g, action, ctx->include));
    spn_try(spn_dag_action_add_output(g, action, ctx->share));
    si_da_for(ids->nodes, it) {
      spn_dag_action_add_order(g, action, ids->nodes[it]);
    }
  }

  si_da_for_value(plan->targets, target) {
    sp_mem_arena_marker_t scratch = sp_mem_begin_scratch();
    spn_err_t err = add_target(b, scratch.mem, target);
    sp_mem_end_scratch(scratch);
    spn_try(err);
  }

  si_da_for_value(plan->stages, stage) {
    si_dag_pkg_ids_t* ids = si_om_get(b->ids.packages, stage.node.pkg);
    sp_assert(ids);
    si_da_push(b->mem, b->stages.checkout, ((si_dag_stage_copy_t) {
      .tree = ids->nodes[stage.node.index],
      .sub = stage.sub,
      .to = stage.to,
    }));
  }

  si_da_for_value(plan->closures, closure) {
    sp_str_t key = closure.exe.target->target->info->name.str;
    spn_dag_target_ids_t* exe = sp_ht_getp(b->ids.targets, closure.exe.target);
    si_da_push(b->mem, b->stages.profile, ((spn_dag_stage_t) {
      .key = key,
      .to = closure.exe.path,
      .artifact = exe->link,
    }));
    if (!spn_path_empty(closure.exe.pdb)) {
      si_da_push(b->mem, b->stages.profile, ((spn_dag_stage_t) {
        .key = key,
        .to = closure.exe.pdb,
        .artifact = exe->pdb,
      }));
    }
    si_da_for_value(closure.libs, lib) {
      spn_dag_target_ids_t* ids = sp_ht_getp(b->ids.targets, lib.target);
      si_da_push(b->mem, b->stages.profile, ((spn_dag_stage_t) {
        .key = key,
        .to = lib.path,
        .artifact = ids->link,
      }));
      if (!spn_path_empty(lib.pdb)) {
        si_da_push(b->mem, b->stages.profile, ((spn_dag_stage_t) {
          .key = key,
          .to = lib.pdb,
          .artifact = ids->pdb,
        }));
      }
    }
    si_da_for_value(closure.files, file) {
      si_da_push(b->mem, b->stages.profile, ((spn_dag_stage_t) {
        .key = key,
        .to = file.path,
        .artifact = spn_dag_add_file(g, file.source),
      }));
    }
  }

  return SPN_OK;
}

/////////
// RUN //
/////////
spn_dag_build_t* si_dag_build_new(spn_op_t* op) {
  spn_session_t* session = op->session;
  const spn_path_roots_t* roots = &op->ctx->roots;
  spn_dag_build_t* b = sp_alloc_type(session->mem, spn_dag_build_t);
  sp_mem_zero(b, sizeof(spn_dag_build_t));
  b->session = session;
  b->mem = spn.mem;
  b->graph = spn_dag_new(spn.mem, roots);
  sp_ht_init(b->mem, b->ids.targets);
  sp_ht_init(b->mem, b->ids.embeds);
  sp_ht_init(b->mem, b->ids.warm);

  b->run = (spn_dag_run_t) {
    .g = b->graph,
    .mem = b->mem,
    .files = &session->dag.files,
    .cache = &session->dag.actions,
    .store = &session->dag.store,
    .discovery = &session->dag.discovery,
    .scratch = session->dag.scratch,
    .cancel = &op->cancelled,
    .children = &op->children,
    .wake = &op->ctx->wake,
    .force = session->force,
    .build = b,
  };

  return b;
}

spn_err_t si_dag_build_run(spn_dag_build_t* b, u32 workers) {
  spn_thread_pool_t pool = sp_zero;
  spn_thread_pool_init(&pool, spn.mem, (spn_thread_pool_config_t) {
    .workers = si_om_empty(b->expansions) ? sp_min(workers, (u32)si_da_size(b->graph->actions.entries)) : workers,
    .on_worker_exit = spn_wasm_thread_exit,
  });

  spn_dag_file_cache_invalidate_all(b->run.files);
  spn_err_t result = spn_dag_run(&b->run, &pool);
  spn_thread_pool_deinit(&pool);
  spn_dag_file_cache_flush(b->run.files, b->session->dag.files_path);

  switch (result) {
    case SPN_OK:
    case SPN_ERR_DAG_CANCELLED:
    case SPN_ERR_DAG_ACTION: {
      return result;
    }
    default: {
      break;
    }
  }

  spn_dag_diag_t* diag = &b->run.diag;
  const spn_path_roots_t* roots = b->graph->roots;
  sp_mem_t mem = b->session->ctx->events->mem;
  spn_dag_artifact_id_t artifact = diag->artifact;
  if (!artifact.occupied && diag->action.occupied) {
    si_da(spn_dag_artifact_id_t) produces = b->graph->actions.produces[diag->action.index];
    if (!si_da_empty(produces)) {
      artifact = produces[0];
    }
  }

  sp_str_t path = sp_zero;
  if (!spn_path_empty(diag->path)) {
    path = spn_path_str(roots, mem, diag->path);
  }
  else if (artifact.occupied) {
    spn_dag_artifact_t at = spn_dag_find_artifact(b->graph, artifact);
    path = spn_path_empty(at.path) ? at.name : spn_path_str(roots, mem, at.path);
  }

  return spn_err_emit(b->session->ctx, (spn_err_union_t) {
    .kind = diag->err,
    .dag = { .path = path },
  });
}
