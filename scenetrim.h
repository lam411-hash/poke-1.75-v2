// A painted picture can carry a few rows of flat border of its own (the mountain habitat has six grey rows
// on top and a dark band at the bottom). They showed as a strip across the glass. This finds a hard step in
// the first or last rows and paints the border over with the row next to it, so the picture runs to the edge.
#pragma once
#include <stdint.h>
#include <string.h>

// the mean colour of a row, sampled, as the three 8 bit channels
static inline void sceneRowMean(const uint16_t *px, int w, int y, int out[3]) {
  int r = 0, g = 0, b = 0, n = 0;
  for (int x = 0; x < w; x += 3, n++) {
    const uint16_t c = px[(size_t)y * w + x];
    r += ((c >> 11) & 31) << 3; g += ((c >> 5) & 63) << 2; b += (c & 31) << 3;
  }
  out[0] = n ? r / n : 0; out[1] = n ? g / n : 0; out[2] = n ? b / n : 0;
}

static inline int sceneRowStep(const uint16_t *px, int w, int y0, int y1) {
  int a[3], b[3];
  sceneRowMean(px, w, y0, a); sceneRowMean(px, w, y1, b);
  int d = 0;
  for (int i = 0; i < 3; i++) d += a[i] > b[i] ? a[i] - b[i] : b[i] - a[i];
  return d;
}

#define SCENE_TRIM_MAX 12      // the most rows a border can have
#define SCENE_TRIM_STEP 100    // the step between the border and the picture, summed over the channels

// returns how many rows were repainted
static inline int sceneTrimMargins(uint16_t *px, int w, int h) {
  if (!px || w <= 0 || h < 4 * SCENE_TRIM_MAX) return 0;
  int changed = 0;
  for (int y = 0; y < SCENE_TRIM_MAX; y++) {                    // top: the first hard step going down
    if (sceneRowStep(px, w, y, y + 1) < SCENE_TRIM_STEP) continue;
    for (int k = 0; k <= y; k++) memcpy(px + (size_t)k * w, px + (size_t)(y + 1) * w, (size_t)w * 2);
    changed += y + 1;
    break;
  }
  for (int y = h - 1; y > h - 1 - SCENE_TRIM_MAX; y--) {        // bottom: the first hard step going up
    if (sceneRowStep(px, w, y, y - 1) < SCENE_TRIM_STEP) continue;
    for (int k = y; k < h; k++) memcpy(px + (size_t)k * w, px + (size_t)(y - 1) * w, (size_t)w * 2);
    changed += h - y;
    break;
  }
  return changed;
}
