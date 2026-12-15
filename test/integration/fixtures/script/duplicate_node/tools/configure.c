#include "spn.h"

SPN_EXPORT
spn_err_t configure(spn_t* spn, spn_config_t* config) {
  spn_add_node(config, "N");
  spn_add_node(config, "N");
  return SPN_OK;
}
