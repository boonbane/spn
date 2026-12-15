#include "spn.h"

SPN_EXPORT
spn_err_t configure(spn_t* spn, spn_config_t* config) {
  spn_node_t* a = spn_add_node(config, "A");
  spn_node_set_fn(a, "a");

  spn_node_t* l = spn_add_node(config, "L");
  spn_node_set_fn(l, "linked");
  spn_node_link(a, l);

  spn_node_t* u = spn_add_node(config, "U");
  spn_node_set_fn(u, "unlinked");
  return SPN_OK;
}
