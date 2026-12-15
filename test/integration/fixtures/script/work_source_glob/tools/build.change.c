#include "spn.h"

#include <stdio.h>
#include <sys/stat.h>

static s32 put(const char* path, const char* content) {
  FILE* file = fopen(path, "w");
  if (!file) {
    return 1;
  }
  fputs(content, file);
  fclose(file);
  return 0;
}

SPN_EXPORT
s32 gen(spn_t* spn) {
  mkdir("/work/gen", 0755);
  return put("/work/gen/a.c", "int a() { return 1; }\n")
    || put("/work/gen/b.c", "int b() { return 2; }\n")
    || put("/work/gen/c.c", "int c() { return 3; }\n");
}
