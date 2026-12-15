#include "spn.h"

#include <stdio.h>
#include <sys/stat.h>

SPN_EXPORT
s32 gen(spn_t* spn) {
  mkdir("/work/I", 0755);
  FILE* file = fopen("/work/I/G.h", "w");
  if (!file) {
    return 1;
  }
  fputs("#define G 1\n", file);
  fclose(file);
  return 0;
}
