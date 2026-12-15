#include "spn.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>

#define NAME_SIZE 64

static void upper(char* out, const char* in) {
  while (*in) {
    *out++ = (char)toupper((unsigned char)*in++);
  }
  *out = 0;
}

static spn_err_t generate_enum(spn_t* spn, const char* name) {
  char path [256];
  char prefix [NAME_SIZE];
  char value [NAME_SIZE];
  char constant [NAME_SIZE];
  upper(prefix, name);

  snprintf(path, sizeof(path), "/source/data/%s.txt", name);
  FILE* input = fopen(path, "r");
  snprintf(path, sizeof(path), "/work/%s.h", name);
  FILE* header = fopen(path, "w");
  snprintf(path, sizeof(path), "/work/%s.c", name);
  FILE* source = fopen(path, "w");
  if (!input || !header || !source) {
    return SPN_ERROR;
  }
  spn_log(spn, spn_fmt("generating {}.h and {}.c", name, name));

  fprintf(header, "#ifndef %s_H\n#define %s_H\n\n", prefix, prefix);
  fprintf(header, "typedef enum {\n");
  while (fscanf(input, "%63s", value) == 1) {
    upper(constant, value);
    fprintf(header, "  %s_%s,\n", prefix, constant);
  }
  fprintf(header, "  %s_COUNT,\n", prefix);
  fprintf(header, "} %s_t;\n\n", name);
  fprintf(header, "const char* %s_str(%s_t value);\n\n", name, name);
  fprintf(header, "#endif\n");

  rewind(input);
  fprintf(source, "#include \"%s.h\"\n\n", name);
  fprintf(source, "const char* %s_str(%s_t value) {\n", name, name);
  fprintf(source, "  switch (value) {\n");
  while (fscanf(input, "%63s", value) == 1) {
    upper(constant, value);
    fprintf(source, "    case %s_%s: return \"%s\";\n", prefix, constant, value);
  }
  fprintf(source, "    default: return \"\";\n");
  fprintf(source, "  }\n}\n");

  fclose(input);
  fclose(header);
  fclose(source);
  return SPN_OK;
}

SPN_EXPORT
spn_err_t generate(spn_t* spn) {
  DIR* dir = opendir("/source/data");
  if (!dir) {
    return SPN_ERROR;
  }

  spn_err_t err = SPN_OK;
  struct dirent* entry = NULL;
  while (!err && (entry = readdir(dir))) {
    const char* ext = strrchr(entry->d_name, '.');
    if (!ext || strcmp(ext, ".txt")) {
      continue;
    }
    char name [NAME_SIZE];
    snprintf(name, sizeof(name), "%.*s", (int)(ext - entry->d_name), entry->d_name);
    err = generate_enum(spn, name);
  }
  closedir(dir);
  return err;
}
