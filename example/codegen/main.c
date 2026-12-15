#include <stdio.h>

#include "color.h"
#include "shape.h"

int main(void) {
  for (color_t color = 0; color < COLOR_COUNT; color++) {
    printf("%s\n", color_str(color));
  }
  for (shape_t shape = 0; shape < SHAPE_COUNT; shape++) {
    printf("%s\n", shape_str(shape));
  }
  return 0;
}
