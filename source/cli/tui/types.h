#ifndef SPN_TUI_TYPES_H
#define SPN_TUI_TYPES_H

#include "sp.h"
#include "sp/sp_math.h"
#include "sp/sp_prompt.h"
#include "array/array.h"

#include "spn/host.h"

typedef struct {
  sp_io_writer_t base;
  sp_prompt_ctx_t* prompt;
  sp_io_writer_t* downstream;
  sp_mem_t mem;
  si_da(c8) partial;
  u32 deferred_blanks;
} spn_tui_line_writer_t;

typedef struct {
  sp_str_t pkg;
  sp_str_t message;
} spn_tui_buffered_log_t;

typedef struct {
  spn_ctx_t* ctx;
  bool json;
  bool no_color;
  spn_verbosity_t verbosity;
  sp_sys_event_t wake;
} spn_tui_desc_t;

typedef struct {
  spn_ctx_t* ctx;
  bool json;
  bool interactive;
  spn_verbosity_t verbosity;
  sp_mem_t mem;
  sp_tty_t* out;
  sp_tty_t* err;
  sp_tty_t journal;
  spn_tui_line_writer_t writer;
  u8 jsonl [65536];
  sp_sys_event_t wake;
  sp_str_ht(bool) seen_url;
  sp_str_ht(bool) seen_fetch;
  sp_ht(u64, bool) seen_unit;
  si_da(spn_tui_buffered_log_t) buffered_logs;
  u32 num_downloads;
  sp_ht(u64, u32) thread_ids;

  struct {
    sp_prompt_ctx_t* ctx;
    sp_app_t* app;
    spn_progress_t last;
    bool started;
    bool on;
  } prompt;

  struct {
    bool granted;
  } handoff;
} spn_tui_t;


#endif
