#include "spn.h"

#define countof(array) (sizeof(array) / sizeof((array)[0]))

// @rip node-outputs: each node listed the generated files it writes under the work root here
static const c8* codegens [] = {
  "codegen",
  "codegen_test",
};

SPN_EXPORT
spn_err_t configure(spn_t* spn, spn_config_t* config) {
  for (u32 it = 0; it < countof(codegens); it++) {
    spn_node_t* node = spn_add_node(config, codegens[it]);
    spn_try(spn_node_set_fn(node, codegens[it]));
  }

  return SPN_OK;
}
