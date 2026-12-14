#include "spn.h"

#include <stdio.h>

SPN_EXPORT
s32 G(spn_t* spn) {
  FILE* file = fopen("/source/V", "r");
  if (!file) {
    return 1;
  }
  s32 v = fgetc(file);
  fclose(file);

  file = fopen("/work/G.s", "w");
  if (!file) {
    return 1;
  }
  fprintf(file, "/* %c */\n", v);
  fclose(file);

  file = fopen("/work/G.asm", "w");
  if (!file) {
    return 1;
  }
  fprintf(file, "; %c\n  END\n", v);
  fclose(file);
  return 0;
}
