#include "spn_test.h"

#include "intern/intern.h"
#include "manifest.h"
#include "profile/profile.h"
#include "project/types.h"
#include "when/when.h"

#define OVERLAY_MAX_CLAUSES 3
#define OVERLAY_MAX_ENTRIES 2

typedef struct {
  const c8* key;
  const c8* value;
} clause_t;

typedef struct {
  const c8* pkg;
  spn_linkage_t kind;
  sp_opt(bool) defaults;
  clause_t options [OVERLAY_MAX_CLAUSES];
} entry_t;

typedef struct {
  clause_t options [OVERLAY_MAX_CLAUSES];
  entry_t config [OVERLAY_MAX_ENTRIES];
} profile_t;

typedef struct {
  clause_t options [OVERLAY_MAX_CLAUSES];
  entry_t config [OVERLAY_MAX_ENTRIES];
} expect_t;

typedef struct {
  const c8* name;
  profile_t base;
  profile_t over;
  expect_t expect;
} test_t;

static const test_t tests [] = {
  {
    .name = "options_empty_over_keeps_base",
    .base = { .options = { { "A", "X" } } },
    .expect = { .options = { { "A", "X" } } },
  },
  {
    .name = "options_over_wins_same_key",
    .base = { .options = { { "A", "X" } } },
    .over = { .options = { { "A", "Y" } } },
    .expect = { .options = { { "A", "Y" } } },
  },
  {
    .name = "options_base_keeps_other_keys",
    .base = { .options = { { "A", "X" } } },
    .over = { .options = { { "B", "Y" } } },
    .expect = { .options = { { "A", "X" }, { "B", "Y" } } },
  },
  {
    .name = "config_base_entry_survives",
    .base = { .config = { { "A", SPN_LIB_KIND_STATIC } } },
    .expect = { .config = { { "A", SPN_LIB_KIND_STATIC } } },
  },
  {
    .name = "config_over_adds_package",
    .base = { .config = { { "A", SPN_LIB_KIND_STATIC } } },
    .over = { .config = { { "B", SPN_LIB_KIND_SHARED } } },
    .expect = { .config = { { "A", SPN_LIB_KIND_STATIC }, { "B", SPN_LIB_KIND_SHARED } } },
  },
  {
    .name = "config_over_kind_wins",
    .base = { .config = { { "A", SPN_LIB_KIND_STATIC } } },
    .over = { .config = { { "A", SPN_LIB_KIND_SHARED } } },
    .expect = { .config = { { "A", SPN_LIB_KIND_SHARED } } },
  },
  {
    .name = "config_unset_kind_inherits",
    .base = { .config = { { "A", SPN_LIB_KIND_SHARED } } },
    .over = { .config = { { "A", .defaults = sp_opt_some(false) } } },
    .expect = { .config = { { "A", SPN_LIB_KIND_SHARED, .defaults = sp_opt_some(false) } } },
  },
  {
    .name = "config_over_defaults_wins",
    .base = { .config = { { "A", .defaults = sp_opt_some(false) } } },
    .over = { .config = { { "A", .defaults = sp_opt_some(true) } } },
    .expect = { .config = { { "A", .defaults = sp_opt_some(true) } } },
  },
  {
    .name = "config_unset_defaults_inherits",
    .base = { .config = { { "A", .defaults = sp_opt_some(false) } } },
    .over = { .config = { { "A", SPN_LIB_KIND_SHARED } } },
    .expect = { .config = { { "A", SPN_LIB_KIND_SHARED, .defaults = sp_opt_some(false) } } },
  },
  {
    .name = "config_options_overlay_by_key",
    .base = { .config = { { "A", .options = { { "B", "X" } } } } },
    .over = { .config = { { "A", .options = { { "C", "Y" } } } } },
    .expect = { .config = { { "A", .options = { { "B", "X" }, { "C", "Y" } } } } },
  },
};

static spn_when_t make_options(sp_mem_t mem, const clause_t* clauses) {
  spn_when_t options = sp_zero;
  sp_for(it, OVERLAY_MAX_CLAUSES) {
    if (!clauses[it].key) {
      break;
    }
    si_da_push(mem, options.clauses, ((spn_when_clause_t) {
      .key = sp_cstr_as_str(clauses[it].key),
      .value = spn_option_value_str(sp_cstr_as_str(clauses[it].value)),
    }));
  }
  return options;
}

static spn_profile_decl_t make_decl(sp_mem_t mem, const c8* name, const profile_t* profile) {
  sp_intern_str_t interned = spn_intern_cstr(name);
  spn_profile_decl_t decl = {
    .id = interned.id,
    .name = interned,
    .options = make_options(mem, profile->options),
  };
  sp_for(it, OVERLAY_MAX_ENTRIES) {
    const entry_t* entry = &profile->config[it];
    if (!entry->pkg) {
      break;
    }
    sp_intern_str_t pkg = spn_intern_cstr(entry->pkg);
    spn_pkg_config_t config = {
      .name = pkg,
      .options = make_options(mem, entry->options),
    };
    if (entry->kind) {
      sp_opt_set(config.kind, entry->kind);
    }
    if (!sp_opt_is_null(entry->defaults)) {
      sp_opt_set(config.defaults, sp_opt_get(entry->defaults));
    }
    si_om_insert(mem, decl.config, pkg.id, config);
  }
  return decl;
}

static sp_err_t expect_options(sp_test_t* t, spn_when_t options, const clause_t* expected, u32 count) {
  sp_must_eq(t, count, (u32)si_da_size(options.clauses));
  sp_for(it, count) {
    sp_expect_str_eq_c(t, options.clauses[it].key, expected[it].key);
    sp_expect_str_eq_c(t, options.clauses[it].value.str, expected[it].value);
  }
  return SP_OK;
}

sp_test_each(profile_overlay, resolve, test_t, tests, .setup = spn_test_ctx_setup) {
  sp_mem_t mem = sp_test_arena(t);

  spn_project_t project = { .package = test_manifest_make(sp_str_lit("P")) };
  spn_profile_decl_t base = make_decl(mem, "default", &it->base);
  spn_profile_decl_t over = make_decl(mem, "debug", &it->over);
  si_om_insert(mem, project.profiles, base.id, base);
  si_om_insert(mem, project.profiles, over.id, over);

  spn_profile_override_t overrides = sp_zero;
  spn_triple_t host = { SPN_ARCH_X64, SPN_OS_LINUX, SPN_ABI_GNU };
  spn_profile_info_t merged = sp_zero;
  sp_must_eq(t, (u32)SPN_OK, (u32)si_profile_resolve(mem, &overrides, host, &project, &merged));

  u32 options = 0;
  sp_carr_detect_len(it->expect.options, options, it->expect.options[options].key);
  sp_try(expect_options(t, merged.options, it->expect.options, options));

  u32 count = 0;
  sp_carr_detect_len(it->expect.config, count, it->expect.config[count].pkg);
  sp_must_eq(t, count, (u32)si_om_size(merged.config));
  sp_for(at, count) {
    const entry_t* expected = &it->expect.config[at];
    const spn_pkg_config_t* entry = si_om_at(merged.config, at);
    sp_expect_str_eq_c(t, entry->name.str, expected->pkg);
    sp_expect_eq(t, (u32)expected->kind, sp_opt_is_null(entry->kind) ? (u32)SPN_LIB_KIND_NONE : (u32)sp_opt_get(entry->kind));
    sp_expect_eq(t, (u32)expected->defaults.some, (u32)entry->defaults.some);
    sp_expect_eq(t, sp_opt_get(expected->defaults), sp_opt_get(entry->defaults));
    u32 clauses = 0;
    sp_carr_detect_len(expected->options, clauses, expected->options[clauses].key);
    sp_try(expect_options(t, entry->options, expected->options, clauses));
  }
  return SP_OK;
}
