#include "spn_test.h"

#include "event/event.h"
#include "graph/nodes/nodes.h"

#define ANNOUNCE_TEST_PKGS 26

typedef struct {
  const c8* pkgs;
} expect_t;

typedef struct {
  const c8* name;
  const c8* calls;
  expect_t expect;
} test_t;

static const test_t tests [] = {
  { .name = "first_call_announces", .calls = "A", .expect = { .pkgs = "A" } },
  { .name = "repeat_call_is_silent", .calls = "AA", .expect = { .pkgs = "A" } },
  { .name = "packages_announce_once_each", .calls = "ABAB", .expect = { .pkgs = "AB" } },
};

sp_test_each(core, announce, test_t, tests, .setup = spn_test_ctx_setup) {
  sp_mem_t mem = sp_test_arena(t);
  static const c8 letters [] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";

  si_announce_t announces [ANNOUNCE_TEST_PKGS] = sp_zero;
  sp_carr_for(announces, n) {
    announces[n] = (si_announce_t) {
      .pkg = { .data = &letters[n], .len = 1 },
      .version = { .major = 1, .minor = 2, .patch = 3 },
    };
  }

  sp_str_t calls = sp_cstr_as_str(it->calls);
  sp_for(n, calls.len) {
    si_announce(&announces[calls.data[n] - 'A']);
  }

  sp_str_t pkgs = sp_cstr_as_str(it->expect.pkgs);
  sp_da(spn_event_t) events = spn_event_buffer_drain(mem, spn.events);
  sp_must_eq(t, pkgs.len, sp_da_size(events));
  sp_da_for(events, n) {
    sp_expect_eq(t, events[n].kind, SPN_EVENT_COMPILE_START);
    sp_expect_str_eq(t, events[n].pkg, ((sp_str_t) { .data = &pkgs.data[n], .len = 1 }));
    sp_expect_str_eq_c(t, events[n].compile_start.version, "1.2.3");
  }

  return SP_OK;
}
