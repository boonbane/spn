#include "B.h"

#if B != 1
#error B
#endif

#if D != 1
#error D
#endif

#ifdef H
#error H
#endif

#if I != 1
#error I
#endif

int G() {
  return 0;
}
