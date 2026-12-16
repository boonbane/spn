#include "main.embed.h"

_Static_assert(sizeof(spn_embed_manifest) / sizeof(spn_embed_manifest[0]) == 1, "data/B is excluded");

int A();

int main() {
  return A();
}
