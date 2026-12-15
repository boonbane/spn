#include "spn.h"

#include <stdio.h>
#include <sys/stat.h>

SPN_EXPORT
s32 generate(spn_t* spn) {
  spn_log(spn, "generating fibonacci.c");

  mkdir("/work/generated", 0755);
  FILE* file = fopen("/work/generated/fibonacci.c", "w");
  if (!file) {
    return 1;
  }
  fprintf(file, "int fibonacci [] = {");
  int a = 0;
  int b = 1;
  for (int i = 0; i < 16; i++) {
    fprintf(file, "%s %d", i ? "," : "", a);
    int next = a + b;
    a = b;
    b = next;
  }
  fprintf(file, " };\n");
  fclose(file);
  return 0;
}

SPN_EXPORT
spn_err_t configure(spn_t* spn, spn_config_t* config) {
  spn_node_t* node = spn_add_node(config, "generate");
  spn_node_set_fn(node, "generate");
  return SPN_OK;
}
