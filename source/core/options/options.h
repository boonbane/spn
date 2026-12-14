#ifndef SPN_OPTIONS_OPTIONS_H
#define SPN_OPTIONS_OPTIONS_H

#include "sp.h"
#include "spn/core.h"

#include "options/types.h"
#include "pkg/types.h"
#include "profile/types.h"
#include "when/types.h"

void si_options_merge(
  sp_mem_t mem,
  spn_option_subject_t subject,
  spn_option_requests_t requests,
  spn_when_facts_t facts,
  const spn_when_t* profile_options,
  spn_pkg_config_map_t config,
  spn_merged_options_t* merged);

void spn_options_env_set(spn_when_env_t* env, const spn_resolved_options_t* options);

#endif
