#include "sp.h"
#include "macro/macro.h"
#include "spn.h"

#include "api/api.h"
#include "api/types.h"
#include "ctx/types.h"
#include "event/types.h"
#include "unit/types.h"

#include "event/event.h"
#include "unit/unit.h"
#include "intern/intern.h"

spn_node_t* spn_add_node(spn_config_t* config, const c8* tag) {
  spn_pkg_unit_t* unit = spn_api_unit(config);

  sp_mem_t mem = spn.mem;
  u32 index = si_da_size(unit->user_nodes);
  spn_user_node_t node = {
    .unit = unit,
    .tag = spn_intern_cstr(tag).str,
  };
  si_da_push(unit->units->mem, unit->user_nodes, node);

  spn_node_t* out = sp_alloc_type(mem, spn_node_t);
  *out = (spn_node_t) {
    .ref = {
      .pkg = unit,
      .index = index,
    },
  };

  return out;
}

spn_err_t spn_node_link(spn_node_t* from, spn_node_t* to) {
  spn_user_node_t* info = spn_node_deref(to->ref);
  si_da_for_value(info->deps, dep) {
    if (dep.pkg == from->ref.pkg && dep.index == from->ref.index) {
      return SPN_OK;
    }
  }
  si_da_push(to->ref.pkg->units->mem, info->deps, from->ref);
  return SPN_OK;
}

spn_err_t spn_node_set_fn(spn_node_t* node, const c8* fn) {
  if (!node->ref.pkg->metaprogram) {
    return SPN_ERR_NODE_NO_SCRIPT;
  }
  spn_node_deref(node->ref)->fn = spn_intern_cstr(fn).str;
  return SPN_OK;
}
