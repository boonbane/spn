#include "ctx/types.h"
#include "spn/errors.h"
#include "unit/types.h"

#include "dag/node.h"
#include "event/event.h"
#include "external/wasm/wasm.h"
#include "graph/nodes/nodes.h"

spn_err_t si_on_user_node(const si_dag_ctx_t* c, void* user_data) {
  si_user_node_t* ctx = (si_user_node_t*)user_data;
  spn_user_node_t* node = ctx->node;
  spn_pkg_unit_t* unit = node->unit;

  spn_event_buffer_push(spn.events, (spn_event_t) {
    .kind = SPN_EVENT_SCRIPT_USER_FN,
    .script_user_fn = { .subject = ctx->subject, .tag = node->tag }
  });

  // @rip node-work: declared outputs were deleted from the shared /work here, and their parent directories created

  if (ctx->script.occupied) {
    spn_wasm_script_t script = sp_zero;
    if (spn_wasm_script_open(unit, si_dag_resolve_input(c, ctx->script), c->obs, &script)) {
      return SPN_ERR_DAG_ACTION;
    }
    spn_err_t err = spn_wasm_script_call(&script, node->fn, SP_NULLPTR, 0);
    // @rip wasi-writes: a write the script made outside a writable mount failed the node here
    spn_wasm_script_close(&script);
    if (err) {
      return SPN_ERR_DAG_ACTION;
    }
  }

  // @rip node-work: declared outputs were copied from the shared /work to their staging paths here

  return SPN_OK;
}
