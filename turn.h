#pragma once
#include <stdint.h>
#include <string.h>
// Turning the picture for a stand: 0, 90, 180 or 270 degrees clockwise. The round boards' panel cannot swap its
// rows and columns, so the picture is turned as it is sent, a few rows at a time. Pure functions, for the tests.
// A quarter turn needs a square panel: the watch only turns upside down.

#define TURN_STRIP 16   // rows turned at a time: 16 pixels of a source row are about one cache line

inline uint8_t gTurn = 0;                 // quarter turns clockwise, saved under "trn"
inline int8_t gShiftX = 0, gShiftY = 0;   // desk mode: moves the picture a few pixels so none stays lit in one place

static inline uint8_t turnValid(uint8_t t, int w, int h) { t &= 3; return (w != h && (t & 1)) ? 0 : t; }
static inline uint8_t turnNext(uint8_t t, int w, int h) { return w == h ? (uint8_t)((t + 1) & 3) : (uint8_t)(t == 2 ? 0 : 2); }

// A point on the panel -> the same point of the drawn picture (w x h).
static inline void turnPoint(uint8_t t, int w, int h, int px, int py, int &x, int &y) {
  switch (t) {
    case 1: x = py; y = h - 1 - px; break;
    case 2: x = w - 1 - px; y = h - 1 - py; break;
    case 3: x = w - 1 - py; y = px; break;
    default: x = px; y = py;
  }
}
// A direction on the panel (y down) -> the same direction in the picture.
static inline void turnVec(uint8_t t, float px, float py, float &x, float &y) {
  switch (t) {
    case 1: x = py; y = -px; break;
    case 2: x = -px; y = -py; break;
    case 3: x = -py; y = px; break;
    default: x = px; y = py;
  }
}

static inline int turnClamp(int v, int n) { return v < 0 ? 0 : (v >= n ? n - 1 : v); }

// Fills `out` with panel rows y0 .. y0 + rows - 1 of the picture turned by t and moved by (dx, dy) in its own
// directions. What the move uncovers repeats the picture's edge.
static inline void turnStrip(const uint16_t *src, int w, int h, uint8_t t, int dx, int dy, int y0, int rows, uint16_t *out) {
  if (t == 0 || t == 2) {
    for (int r = 0; r < rows; r++) {
      const int py = y0 + r;
      const uint16_t *s = src + (size_t)turnClamp((t ? h - 1 - py : py) - dy, h) * w;
      uint16_t *o = out + (size_t)r * w;
      if (!t && !dx) { memcpy(o, s, (size_t)w * 2); continue; }
      for (int px = 0; px < w; px++) o[px] = s[turnClamp((t ? w - 1 - px : px) - dx, w)];
    }
    return;
  }
  // a quarter turn: each panel column is one picture row, so walk the columns and read that row's few pixels
  for (int px = 0; px < w; px++) {
    const uint16_t *s = src + (size_t)turnClamp((t == 1 ? h - 1 - px : px) - dy, h) * w;
    for (int r = 0; r < rows; r++) {
      const int py = y0 + r;
      out[(size_t)r * w + px] = s[turnClamp((t == 1 ? py : w - 1 - py) - dx, w)];
    }
  }
}
