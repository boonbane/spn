#include "spn.h"

SPN_EXPORT
spn_err_t configure(spn_t* spn, spn_config_t* config) {
  spn_node_t* node = spn_add_node(config, "fibonacci");
  spn_try(spn_node_set_fn(node, "generate"));
  return SPN_OK;
}
