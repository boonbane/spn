#include "spn.h"

#define countof(array) (sizeof(array) / sizeof((array)[0]))

static const c8* tags [] = { "A/B", "A\\B", ".", "..", "" };

SPN_EXPORT
spn_err_t configure(spn_t* spn, spn_config_t* config) {
  for (u32 it = 0; it < countof(tags); it++) {
    if (spn_node_set_fn(spn_add_node(config, tags[it]), "N") != SPN_ERR_HANDLE_NULL) {
      return SPN_ERROR;
    }
  }
  return SPN_OK;
}
