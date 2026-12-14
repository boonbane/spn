#include "paths/paths_test.h"

typedef struct {
  const c8* name;
  const c8* path;
  bool segment;
} segment_test_t;

static const segment_test_t segment_tests [] = {
  { .name = "bare",              .path = "a",      .segment = true },
  { .name = "extension",         .path = "a.c",    .segment = true },
  { .name = "hidden",            .path = ".spn",   .segment = true },
  { .name = "ellipsis_name",     .path = "...b",   .segment = true },
  { .name = "drive_letter",      .path = "C:",     .segment = true },
  { .name = "empty",             .path = "",       .segment = false },
  { .name = "dot",               .path = ".",      .segment = false },
  { .name = "dotdot",            .path = "..",     .segment = false },
  { .name = "nested",            .path = "a/b",    .segment = false },
  { .name = "leading_slash",     .path = "/a",     .segment = false },
  { .name = "trailing_slash",    .path = "a/",     .segment = false },
  { .name = "backslash",         .path = "a\\b",   .segment = false },
};

sp_test_each(paths_segment, check, segment_test_t, segment_tests) {
  sp_expect_eq(t, spn_path_segment(sp_cstr_as_str(it->path)), it->segment);
  return SP_OK;
}
