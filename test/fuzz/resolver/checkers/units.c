#include "fuzz.h"

#include "semver/compare.h"
#include "str/str.h"

typedef struct {
  spn_resolved_pkg_t* node;
  s32 pkg;
} fz_instance_t;

typedef si_da(fz_instance_t) fz_instance_arr_t;

typedef struct {
  sp_hash_t label;
  u32 kind;
  u32 public;
} fz_label_record_t;

static s32 fz_find_inst(fz_instance_arr_t arr, spn_pkg_id_t id) {
  si_da_for(arr, it) {
    spn_pkg_id_t other = arr[it].node->id;
    if (other.name == id.name && spn_semver_eq(other.version, id.version) && other.hash == id.hash) {
      return (s32)it;
    }
  }
  return -1;
}

static fz_release_t* fz_inst_release(fz_universe_t* u, fz_instance_t* instance) {
  sp_da_for(u->pkgs[instance->pkg].releases, rt) {
    if (spn_semver_eq(u->pkgs[instance->pkg].releases[rt].version, instance->node->id.version)) {
      return &u->pkgs[instance->pkg].releases[rt];
    }
  }
  return SP_NULLPTR;
}

static spn_dep_edge_t fz_classify(fz_universe_t* u, fz_instance_t* owner, fz_dep_t dep) {
  switch (dep.kind) {
    case SPN_DEP_KIND_BUILD:
    case SPN_DEP_KIND_TOOL: {
      return SPN_DEP_EDGE_PROCESS;
    }
    case SPN_DEP_KIND_TEST: {
      return SPN_DEP_EDGE_SCOPE;
    }
    case SPN_DEP_KIND_PACKAGE: {
      break;
    }
  }
  if (!dep.public && fz_pkg_shared(u, owner->pkg)) {
    return SPN_DEP_EDGE_PRIVATE;
  }
  return SPN_DEP_EDGE_SCOPE;
}

static fz_err_t fz_check_edges(fz_universe_t* u, fz_instance_arr_t instances, s32 index) {
  fz_instance_t* instance = &instances[index];
  sp_da(fz_dep_t) deps = instance->pkg < 0 ? u->roots : fz_inst_release(u, instance)->deps;

  u64 expected = 0;
  sp_da_for(deps, dt) {
    fz_dep_t dep = deps[dt];
    spn_dep_edge_t edge_kind = fz_classify(u, instance, dep);

    bool counted = false;
    for (u64 jt = 0; jt < dt; jt++) {
      fz_dep_t prior = deps[jt];
      if (prior.pkg == dep.pkg && prior.kind == dep.kind && prior.public == dep.public) {
        counted = true;
        break;
      }
    }
    if (!counted) {
      expected++;
    }

    spn_resolved_dep_t* held = SP_NULLPTR;
    si_da_for(instance->node->edges, et) {
      spn_resolved_dep_t* edge = &instance->node->edges[et];
      if (edge->kind != dep.kind || edge->public != dep.public) {
        continue;
      }
      s32 target = fz_find_inst(instances, edge->id);
      if (target < 0 || instances[target].pkg != (s32)dep.pkg) {
        continue;
      }
      held = edge;
      break;
    }
    if (!held) {
      return FZ_ERR_EDGE_MISSING;
    }
    if (held->edge != edge_kind) {
      return FZ_ERR_EDGE_MISCLASSIFIED;
    }
    if (!fz_range_sat(dep, held->id.version)) {
      return FZ_ERR_EDGE_OUT_OF_RANGE;
    }
  }

  if (expected != si_da_size(instance->node->edges)) {
    return FZ_ERR_EDGE_EXTRA;
  }
  return FZ_OK;
}

static fz_err_t fz_check_unit(sp_mem_t mem, fz_universe_t* u, fz_instance_arr_t instances, si_da(s32) roots) {
  s32 named[FZ_MAX_PKGS];
  sp_carr_for(named, it) {
    named[it] = -1;
  }

  si_da(s32) work = sp_zero;
  si_da(u8) visited = sp_zero;
  si_da_for(instances, it) {
    si_da_push(mem, visited, 0);
  }
  si_da_for(roots, it) {
    si_da_push(mem, work, roots[it]);
  }

  while (!si_da_empty(work)) {
    s32 index = *si_da_back(work);
    si_da_pop(work);
    if (visited[index]) continue;
    visited[index] = 1;

    fz_instance_t* inst = &instances[index];
    if (inst->pkg >= 0) {
      if (named[inst->pkg] >= 0 && named[inst->pkg] != index) {
        return FZ_ERR_UNIT_DUPLICATE;
      }
      named[inst->pkg] = index;
    }

    si_da_for(inst->node->edges, et) {
      if (inst->node->edges[et].edge != SPN_DEP_EDGE_SCOPE) continue;
      si_da_push(mem, work, fz_find_inst(instances, inst->node->edges[et].id));
    }
  }

  return FZ_OK;
}

static fz_err_t fz_check_process(sp_mem_t mem, fz_universe_t* u, fz_instance_arr_t instances, s32 root) {
  s32 named[FZ_MAX_PKGS];
  sp_carr_for(named, it) {
    named[it] = -1;
  }

  si_da(s32) work = sp_zero;
  si_da(u8) visited = sp_zero;
  si_da_for(instances, it) {
    si_da_push(mem, visited, 0);
  }
  si_da_push(mem, work, root);

  while (!si_da_empty(work)) {
    s32 index = *si_da_back(work);
    si_da_pop(work);
    if (visited[index]) continue;
    visited[index] = 1;

    fz_instance_t* inst = &instances[index];
    if (fz_pkg_shared(u, inst->pkg)) {
      if (named[inst->pkg] >= 0 && named[inst->pkg] != index) {
        return FZ_ERR_SHARED_DUP_MISSED;
      }
      named[inst->pkg] = index;
    }

    si_da_for(inst->node->edges, et) {
      spn_dep_edge_t kind = inst->node->edges[et].edge;
      if (kind != SPN_DEP_EDGE_SCOPE && kind != SPN_DEP_EDGE_PRIVATE) continue;
      si_da_push(mem, work, fz_find_inst(instances, inst->node->edges[et].id));
    }
  }

  return FZ_OK;
}

static bool fz_acyclic_at(fz_instance_arr_t instances, u8* states, s32 index) {
  if (states[index] == 2) return true;
  if (states[index] == 1) return false;
  states[index] = 1;

  si_da_for(instances[index].node->edges, et) {
    s32 target = fz_find_inst(instances, instances[index].node->edges[et].id);
    if (!fz_acyclic_at(instances, states, target)) {
      return false;
    }
  }

  states[index] = 2;
  return true;
}

static s32 fz_sort_label_record(const void* a, const void* b) {
  const fz_label_record_t* lhs = (const fz_label_record_t*)a;
  const fz_label_record_t* rhs = (const fz_label_record_t*)b;
  if (lhs->label != rhs->label) return lhs->label < rhs->label ? -1 : 1;
  if (lhs->kind != rhs->kind) return lhs->kind < rhs->kind ? -1 : 1;
  if (lhs->public != rhs->public) return lhs->public < rhs->public ? -1 : 1;
  return 0;
}

static sp_hash_t fz_label(sp_mem_t mem, fz_instance_arr_t instances, sp_hash_t* labels, u8* done, s32 index) {
  if (done[index]) {
    return labels[index];
  }

  spn_resolved_pkg_t* node = instances[index].node;
  si_da(fz_label_record_t) records = sp_zero;
  si_da_for(node->edges, et) {
    spn_resolved_dep_t* edge = &node->edges[et];
    si_da_push(mem, records, ((fz_label_record_t) {
      .label = fz_label(mem, instances, labels, done, fz_find_inst(instances, edge->id)),
      .kind = (u32)edge->kind,
      .public = (u32)edge->public,
    }));
  }
  si_da_sort(records, fz_sort_label_record);

  sp_hash_t label = sp_hash_str(node->name.str);
  label = sp_hash_bytes(&node->id.version, sizeof(spn_semver_t), label);
  if (!si_da_empty(records)) {
    label = sp_hash_bytes(records, si_da_size(records) * sizeof(fz_label_record_t), label);
  }

  labels[index] = label;
  done[index] = 1;
  return label;
}

fz_err_t fz_check_units(sp_mem_t mem, fz_universe_t* u, spn_resolve_query_t* query) {
  fz_instance_arr_t instances = sp_zero;
  s32 root = -1;

  sp_ht_for_kv(query->result, it) {
    spn_resolved_pkg_t* node = it.val;
    fz_instance_t instance = { .node = node, .pkg = -1 };

    if (sp_str_equal(node->name.str, sp_cstr_as_str(fz_root_name))) {
      root = si_da_size(instances);
    }
    else {
      instance.pkg = fz_pkg_from_name(u, node->name.str);
      must(instance.pkg >= 0, FZ_ERR_SOLVE_FOREIGN_PKG);
      must(fz_inst_release(u, &instance), FZ_ERR_SOLVE_FOREIGN_VERSION);
    }

    si_da_push(mem, instances, instance);
  }
  must(root >= 0, FZ_ERR_ROOT_MISSING);

  si_da_for(instances, it) {
    si_da_for(instances[it].node->edges, et) {
      if (fz_find_inst(instances, instances[it].node->edges[et].id) < 0) {
        return FZ_ERR_DEP_UNRESOLVED;
      }
    }
  }

  si_da_for(instances, it) {
    try(fz_check_edges(u, instances, it));
  }

  si_da(u8) states = sp_zero;
  si_da_for(instances, it) {
    si_da_push(mem, states, 0);
  }
  si_da_for(instances, it) {
    must(fz_acyclic_at(instances, states, it), FZ_ERR_GRAPH_CYCLE);
  }

  si_da(s32) roots = sp_zero;
  si_da_push(mem, roots, root);
  try(fz_check_unit(mem, u, instances, roots));

  si_da_for(instances, it) {
    si_da(s32) privates = sp_zero;
    si_da(s32) builds = sp_zero;
    si_da_for(instances[it].node->edges, et) {
      spn_resolved_dep_t* edge = &instances[it].node->edges[et];
      switch (edge->edge) {
        case SPN_DEP_EDGE_PROCESS: {
          si_da_push(mem, builds, fz_find_inst(instances, edge->id));
          break;
        }
        case SPN_DEP_EDGE_PRIVATE: {
          si_da_push(mem, privates, fz_find_inst(instances, edge->id));
          break;
        }
        case SPN_DEP_EDGE_SCOPE: {
          break;
        }
      }
    }
    if (!si_da_empty(builds)) {
      try(fz_check_unit(mem, u, instances, builds));
    }
    if (!si_da_empty(privates)) {
      try(fz_check_unit(mem, u, instances, privates)); // :3
    }
  }

  try(fz_check_process(mem, u, instances, root));
  si_da_for(instances, it) {
    si_da_for(instances[it].node->edges, j) {
      if (instances[it].node->edges[j].edge != SPN_DEP_EDGE_PROCESS) continue;
      try(fz_check_process(mem, u, instances, fz_find_inst(instances, instances[it].node->edges[j].id)));
    }
  }

  si_da(sp_hash_t) labels = sp_zero;
  si_da(u8) done = sp_zero;
  si_da_for(instances, it) {
    si_da_push(mem, labels, 0);
    si_da_push(mem, done, 0);
  }
  si_da_for(instances, it) {
    fz_label(mem, instances, labels, done, it);
  }
  si_da_for(instances, it) {
    for (u64 jt = it + 1; jt < si_da_size(instances); jt++) {
      if (instances[it].pkg < 0 || instances[it].pkg != instances[jt].pkg) continue;
      if (!spn_semver_eq(instances[it].node->id.version, instances[jt].node->id.version)) continue;
      if (labels[it] == labels[jt]) {
        return FZ_ERR_IDENTITY_SPLIT;
      }
    }
  }

  return FZ_OK;
}
