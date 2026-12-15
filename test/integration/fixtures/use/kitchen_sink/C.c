#include "B.h"

#if B != 1
#error B
#endif

#ifdef D
#error D
#endif

int C() {
  return G();
}
