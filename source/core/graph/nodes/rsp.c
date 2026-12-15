#include "spn/errors.h"

#include "compiler/rsp.h"
#include "dag/node.h"
#include "graph/build.h"
#include "graph/nodes/nodes.h"
#include "paths/paths.h"

static spn_err_t write_rsp(sp_mem_t mem, const si_dag_ctx_t* c, si_rsp_t* rsp) {
  sp_io_file_writer_t writer = sp_zero;
  if (sp_io_file_writer_from_path_at(&writer, si_dag_output_at(c, rsp->output))) {
    return SPN_ERR_DAG_OUTPUT_WRITE;
  }
  u8 buffer [65536] = sp_zero;
  sp_io_writer_set_buffer(&writer.base, buffer, sizeof(buffer));
  si_da(spn_path_t) objects = si_dag_build_object_paths(mem, c, rsp->objects, rsp->expansion);
  si_da(spn_arg_t) args = sp_zero;
  si_da_for(objects, it) {
    si_da_push(mem, args, spn_arg_path(objects[it]));
  }
  spn_rsp_render(&writer.base, c->roots, rsp->style, args);
  sp_io_file_writer_close(&writer);
  return SPN_OK;
}

spn_err_t si_on_write_rsp(const si_dag_ctx_t* c, void* user_data) {
  sp_mem_arena_marker_t s = sp_mem_begin_scratch();
  spn_err_t err = write_rsp(s.mem, c, (si_rsp_t*)user_data);
  sp_mem_end_scratch(s);
  return err;
}
