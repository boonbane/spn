#include "spn.h"

SPN_EXPORT
spn_err_t configure(spn_t* spn, spn_config_t* config) {
  spn_try(spn_node_set_fn(spn_add_node(config, "N"), "N"));
  return SPN_OK;
}
