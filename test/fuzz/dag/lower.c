#include "fuzz.h"

#include "paths/paths.h"
#include "io/io.h"

typedef struct {
  fz_lowered_t* low;
  u64 action;
} exec_t;

static spn_err_t execute(const si_dag_ctx_t* c, void* user_data) {
  exec_t* exec = (exec_t*)user_data;
  fz_lowered_t* low = exec->low;
  const fz_universe_t* u = low->u;
  const sp_dag_model_action_t* action = &u->graph.actions[exec->action];
  low->execs[exec->action]++;

  sp_da_for(action->orders, it) {
    sp_str_t bytes = sp_zero;
    sp_fs_read(low->mem, fz_artifact_sim_path(low->mem, u, action->orders[it]), &bytes);
    sp_da_push(low->orders, ((fz_order_t) {
      .action = exec->action,
      .artifact = action->orders[it],
      .bytes = bytes,
    }));
  }

  u64 consumed = sp_da_size(action->consumes);
  u64 count = consumed + sp_da_size(action->obs);
  sp_str_t* inputs = sp_alloc_n(low->mem, sp_str_t, count ? count : 1);
  sp_da_for(action->consumes, it) {
    u64 artifact = action->consumes[it];
    switch (u->graph.artifacts[artifact].kind) {
      case SP_DAG_MODEL_VALUE: {
        inputs[it] = fz_content(low->mem, u->contents[artifact]);
        break;
      }
      case SP_DAG_MODEL_SOURCE:
      case SP_DAG_MODEL_OUTPUT: {
        if (sp_fs_read_at(low->mem, si_dag_input_at(c, low->artifacts[artifact]), &inputs[it])) {
          return SPN_ERR_DAG_ACTION;
        }
        break;
      }
    }
  }

  sp_da_for(action->obs, it) {
    sp_dag_model_obs_t obs = action->obs[it];
    sp_str_t path = obs.probe ? fz_phantom_sim_path(low->mem, obs.phantom) : fz_artifact_sim_path(low->mem, u, obs.artifact);
    spn_dag_obs_kind_t kind = SPN_DAG_OBS_FILE;
    sp_err_t read = sp_fs_read(low->mem, path, &inputs[consumed + it]);
    if (obs.probe && read == SP_ERR_SYS_NOT_FOUND) {
      kind = SPN_DAG_OBS_ABSENT;
      inputs[consumed + it] = sp_str_lit("absent");
    }
    else if (read) {
      return SPN_ERR_DAG_ACTION;
    }
    si_dag_observe(c, (spn_dag_obs_t) { .kind = kind, .path = spn_path_make(c->roots, path) });
  }

  sp_da_for(action->produces, it) {
    u64 artifact = action->produces[it];
    sp_str_t bytes = sp_dag_model_output(low->mem, action->identity, inputs, count, artifact);
    if (sp_fs_write_at(si_dag_output_at(c, low->artifacts[artifact]), bytes, SP_FS_WRITE_TRUNCATE, sp_sys_default_file_perms)) {
      return SPN_ERR_DAG_ACTION;
    }
  }
  return SPN_OK;
}

void fz_lower(fz_lowered_t* low, sp_mem_t mem, const fz_universe_t* u, const spn_path_roots_t* roots) {
  *low = (fz_lowered_t) {
    .u = u,
    .g = spn_dag_new(mem, roots),
    .mem = mem,
    .artifacts = sp_da_new(mem, spn_dag_id_t),
    .actions = sp_da_new(mem, spn_dag_id_t),
    .execs = sp_da_new(mem, u64),
    .orders = sp_da_new(mem, fz_order_t),
  };

  sp_da_for(u->graph.artifacts, it) {
    spn_dag_id_t id = sp_zero;
    switch (u->graph.artifacts[it].kind) {
      case SP_DAG_MODEL_VALUE: {
        sp_str_t content = fz_content(mem, u->contents[it]);
        id = spn_dag_add_value(low->g, content.data, content.len);
        break;
      }
      case SP_DAG_MODEL_SOURCE:
      case SP_DAG_MODEL_OUTPUT: {
        id = spn_dag_add_file(low->g, spn_path_make(roots, fz_artifact_sim_path(mem, u, it)));
        break;
      }
    }
    sp_assert(id.index == it);
    sp_da_push(low->artifacts, id);
  }

  sp_da_for(u->graph.actions, at) {
    const sp_dag_model_action_t* action = &u->graph.actions[at];
    exec_t* exec = sp_alloc_type(mem, exec_t);
    *exec = (exec_t) {
      .low = low,
      .action = at,
    };

    sp_str_t identity = sp_fmt(mem, "id{}", sp_fmt_uint(action->identity)).value;
    spn_dag_id_t id = spn_dag_add_action(low->g, (spn_dag_action_config_t) {
      .kind = action->discover ? SPN_DAG_ACTION_DISCOVERED : SPN_DAG_ACTION_STATIC,
      .identity = spn_dag_digest(identity.data, identity.len),
      .execute = execute,
      .user_data = exec,
    });
    sp_assert(id.index == at);

    sp_da_for(action->consumes, ct) {
      spn_dag_action_add_input(low->g, id, low->artifacts[action->consumes[ct]]);
    }
    sp_da_for(action->orders, ot) {
      spn_dag_action_add_order(low->g, id, low->artifacts[action->orders[ot]]);
    }
    sp_da_for(action->produces, pt) {
      spn_err_t err = spn_dag_action_add_output(low->g, id, low->artifacts[action->produces[pt]]);
      sp_assert(!err);
    }
    sp_da_push(low->actions, id);
    sp_da_push(low->execs, 0);
  }
}
