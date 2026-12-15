#include "spn.h"

#include <stdio.h>

#define COUNT 16

static spn_err_t write_fib(int n) {
  char path [32];
  snprintf(path, sizeof(path), "/work/fib_%d.c", n);
  FILE* file = fopen(path, "w");
  if (!file) {
    return SPN_ERROR;
  }
  if (n < 2) {
    fprintf(file, "int fib_%d(void) {\n  return %d;\n}\n", n, n);
  }
  else {
    fprintf(file, "int fib_%d(void);\n", n - 1);
    fprintf(file, "int fib_%d(void);\n\n", n - 2);
    fprintf(file, "int fib_%d(void) {\n  return fib_%d() + fib_%d();\n}\n", n, n - 1, n - 2);
  }
  fclose(file);
  return SPN_OK;
}

SPN_EXPORT
spn_err_t generate(spn_t* spn) {
  spn_log(spn, "generating fib_*.c and fibonacci.h");

  for (int n = 0; n < COUNT; n++) {
    spn_try(write_fib(n));
  }

  FILE* header = fopen("/work/fibonacci.h", "w");
  if (!header) {
    return SPN_ERROR;
  }
  fprintf(header, "int fib_%d(void);\n", COUNT - 1);
  fprintf(header, "int fib_%d(void);\n\n", COUNT - 2);
  fprintf(header, "static inline int fibonacci(void) {\n  return fib_%d() + fib_%d();\n}\n", COUNT - 1, COUNT - 2);
  fclose(header);
  return SPN_OK;
}
