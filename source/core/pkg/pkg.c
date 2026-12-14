#include "pkg/pkg.h"

#include "paths/paths.h"
#include "target/mutate.h"
#include "when/when.h"

typedef struct {
  sp_mem_t mem;
  const spn_path_roots_t* roots;
  spn_tree_roots_t trees;
  spn_when_env_t* env;
} eval_ctx_t;

static si_da(sp_str_t) eval_list(eval_ctx_t* ctx, spn_gated_list_t gated) {
  si_da(sp_str_t) plain = SP_NULLPTR;
  si_da_for_ptr(gated, entry) {
    if (!spn_when_eval(&entry->when, ctx->env)) {
      continue;
    }
    si_da_push(ctx->mem, plain, entry->value);
  }
  return plain;
}

static si_da(spn_requirement_t) eval_requires(eval_ctx_t* ctx, si_da(spn_gated_requirement_t) gated) {
  si_da(spn_requirement_t) plain = SP_NULLPTR;
  si_da_for_ptr(gated, entry) {
    if (!spn_when_eval(&entry->when, ctx->env)) {
      continue;
    }
    si_da_push(ctx->mem, plain, ((spn_requirement_t) { .kind = entry->kind, .name = entry->name }));
  }
  return plain;
}

// What a node writes is in its own directory under the work tree
static spn_path_t eval_path(eval_ctx_t* ctx, spn_tree_t tree, sp_str_t node, sp_str_t path) {
  if (sp_str_empty(node)) {
    return spn_tree_path(ctx->mem, ctx->roots, ctx->trees, tree, path);
  }
  sp_mem_arena_marker_t s = sp_mem_begin_scratch_for(ctx->mem);
  spn_path_t result = spn_tree_path(ctx->mem, ctx->roots, ctx->trees, tree, sp_str_empty(path) ? node : sp_fs_join_path(s.mem, node, path));
  sp_mem_end_scratch(s);
  return result;
}

static si_da(spn_path_t) eval_paths(eval_ctx_t* ctx, spn_gated_path_list_t gated) {
  si_da(spn_path_t) plain = SP_NULLPTR;
  si_da_for_ptr(gated, entry) {
    if (!spn_when_eval(&entry->when, ctx->env)) {
      continue;
    }
    si_da_push(ctx->mem, plain, spn_tree_path(ctx->mem, ctx->roots, ctx->trees, entry->tree, entry->path));
  }
  return plain;
}

static si_da(spn_include_t) eval_includes(eval_ctx_t* ctx, spn_gated_path_list_t gated) {
  si_da(spn_include_t) plain = SP_NULLPTR;
  si_da_for_ptr(gated, entry) {
    if (!spn_when_eval(&entry->when, ctx->env)) {
      continue;
    }
    si_da_push(ctx->mem, plain, ((spn_include_t) {
      .path = eval_path(ctx, entry->tree, entry->node, entry->path),
      .node = entry->node,
    }));
  }
  return plain;
}

static si_da(spn_source_t) eval_sources(eval_ctx_t* ctx, si_da(spn_gated_source_t) gated) {
  si_da(spn_source_t) plain = SP_NULLPTR;
  si_da_for_ptr(gated, entry) {
    if (!spn_when_eval(&entry->when, ctx->env)) {
      continue;
    }
    si_da_push(ctx->mem, plain, ((spn_source_t) {
      .kind = entry->kind,
      .path = eval_path(ctx, entry->tree, entry->node, entry->path),
      .node = entry->node,
    }));
  }
  return plain;
}

static si_da(spn_publish_t) eval_publish(eval_ctx_t* ctx, si_da(spn_gated_publish_t) gated) {
  si_da(spn_publish_t) plain = SP_NULLPTR;
  si_da_for_ptr(gated, entry) {
    if (!spn_when_eval(&entry->source.when, ctx->env)) {
      continue;
    }
    si_da_push(ctx->mem, plain, ((spn_publish_t) {
      .root = entry->root,
      .source = {
        .kind = entry->source.kind,
        .path = spn_tree_path(ctx->mem, ctx->roots, ctx->trees, entry->source.tree, entry->source.path),
      },
      .dest = entry->dest,
    }));
  }
  return plain;
}

static si_target_t eval_target(eval_ctx_t* ctx, const si_target_info_t* decl) {
  si_target_t target = {
    .info = decl,
    .source = eval_sources(ctx, decl->source),
    .publish = eval_publish(ctx, decl->publish),
    .include = eval_includes(ctx, decl->include),
    .define = eval_list(ctx, decl->define),
    .flags = eval_list(ctx, decl->flags),
    .link_flags = eval_list(ctx, decl->link_flags),
    .linker_script = eval_paths(ctx, decl->linker_script),
    .requires = eval_requires(ctx, decl->requires),
  };
  si_da_for_value(decl->prebuilt, entry) {
    if (!spn_when_eval(&entry.when, ctx->env)) {
      continue;
    }
    spn_prebuilt_t prebuilt = sp_zero;
    if (!sp_str_empty(entry.path)) {
      prebuilt.path = spn_tree_path(ctx->mem, ctx->roots, ctx->trees, entry.tree, entry.path);
    }
    if (!sp_str_empty(entry.stub)) {
      prebuilt.stub = spn_tree_path(ctx->mem, ctx->roots, ctx->trees, entry.tree, entry.stub);
    }
    si_da_push(ctx->mem, target.prebuilt, prebuilt);
  }
  si_da_for_value(decl->deps, dep) {
    if (!spn_when_eval(&dep.when, ctx->env)) {
      continue;
    }
    si_da_push(ctx->mem, target.deps, dep.name);
  }
  si_da_for_value(decl->embed, embed) {
    if (!spn_when_eval(&embed.when, ctx->env)) {
      continue;
    }
    spn_target_add_embed(ctx->mem, &target, (spn_embed_t) {
      .kind = embed.kind,
      .path = eval_path(ctx, embed.tree, embed.node, embed.path),
      .node = embed.node,
      .dest = embed.dest,
      .types = embed.types,
    });
  }
  return target;
}

si_pkg_t si_evaluate_package(sp_mem_t mem, const si_pkg_info_t* manifest, const spn_path_roots_t* roots, spn_tree_roots_t trees, spn_when_env_t* env) {
  eval_ctx_t ctx = { .mem = mem, .roots = roots, .trees = trees, .env = env };
  si_pkg_t pkg = {
    .manifest = manifest,
    .include = eval_includes(&ctx, manifest->include),
    .define = eval_list(&ctx, manifest->define),
    .public_define = eval_list(&ctx, manifest->publish.define),
    .requires = eval_requires(&ctx, manifest->requires),
    .publish = {
      .entries = eval_publish(&ctx, manifest->publish.entries),
      .requires = eval_requires(&ctx, manifest->publish.requires),
    },
  };
  si_da_for_value(pkg.public_define, define) {
    si_da_push(mem, pkg.define, define);
  }
  si_da_for_value(pkg.publish.requires, require) {
    si_da_push(mem, pkg.requires, require);
  }
  si_om_for_each(manifest->targets, decl) {
    si_om_insert(mem, pkg.targets, decl->id, eval_target(&ctx, decl));
  }
  si_om_for_each(manifest->options, option) {
    if (sp_str_empty(option->define)) {
      continue;
    }
    spn_option_value_t* value = sp_str_ht_get(*env, option->name.str);
    if (!value || value->kind != SPN_OPTION_VALUE_BOOL || !value->b) {
      continue;
    }
    si_da_push(mem, pkg.define, option->define);
    if (option->public) {
      si_da_push(mem, pkg.public_define, option->define);
    }
  }
  return pkg;
}

si_target_t* spn_pkg_get_target(si_pkg_t* pkg, sp_intern_id_t name, spn_target_kind_t kind) {
  si_target_id_t id = { .name = name, .kind = kind };
  return si_om_get(pkg->targets, id);
}
