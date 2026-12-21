#pragma once
// Shrinks the game's square RGB565 canvas to a smaller round panel. Pure code, no hardware,
// so tools/lcd146 can run the very same function on a PC.
#include <stdint.h>
#include <string.h>
#include <math.h>

// Not IRAM_ATTR: the Xtensa linker rejects that on template members ("literal placed after use").
template <int SRC, int DST>
class FbScaler {
  static_assert(DST < SRC && SRC < 2 * DST, "two-tap filter: shrink by less than 2x");
  uint16_t idx[DST];        // first source pixel of the pair
  uint8_t wt[DST];          // weight of the second one, 0..32
  uint16_t x0[DST], x1[DST];  // visible span of each row: the corners are not on the glass
  uint32_t rowA[DST], rowB[DST];
  int atA = -1, atB = -1;   // which source rows those two hold
  bool ready = false;

  // RGB565 spread over 32 bits with room between channels: one multiply blends all three
  static inline uint32_t spread(uint32_t p) { return (p | (p << 16)) & 0x07E0F81Fu; }
  static inline uint16_t pack(uint32_t s) { return (uint16_t)(s | (s >> 16)); }
  static inline uint32_t mix(uint32_t a, uint32_t b, uint32_t w) {
    return ((a * (32 - w) + b * w) >> 5) & 0x07E0F81Fu;
  }

  void row(const uint16_t *src, uint32_t *out) const {
    for (int x = 0; x < DST; x++) {
      const uint16_t *p = src + idx[x];
      out[x] = wt[x] ? mix(spread(p[0]), spread(p[1]), wt[x]) : spread(p[0]);
    }
  }

public:
  void begin() {
    for (int i = 0; i < DST; i++) {
      float c = (i + 0.5f) * SRC / DST - 0.5f;   // pixel centres line up
      int k = (int)floorf(c);
      int w = (int)((c - k) * 32.0f + 0.5f);
      if (w == 32) { k++; w = 0; }
      if (k >= SRC - 1) { k = SRC - 1; w = 0; }
      idx[i] = (uint16_t)k;
      wt[i] = (uint8_t)w;
      float dy = i + 0.5f - DST / 2.0f, r = DST / 2.0f + 1.5f;
      int half = (int)ceilf(sqrtf(r * r - dy * dy));
      x0[i] = (uint16_t)(half >= DST / 2 ? 0 : DST / 2 - half);
      x1[i] = (uint16_t)(half >= DST / 2 ? DST : DST / 2 + half);
    }
    ready = true;
  }

  void run(const uint16_t *src, uint16_t *dst) {
    if (!ready) begin();
    atA = atB = -1;                              // new frame, nothing cached
    uint32_t *a = rowA, *b = rowB;
    for (int y = 0; y < DST; y++) {
      const int k = idx[y];
      const uint32_t w = wt[y];
      if (atB == k) {                            // last row's lower line is this one's upper
        uint32_t *t = a; a = b; b = t;
        int n = atA; atA = atB; atB = n;
      }
      if (atA != k) { row(src + (size_t)k * SRC, a); atA = k; }
      uint16_t *out = dst + (size_t)y * DST;
      const int s = x0[y], e = x1[y];
      if (!w) {
        for (int x = s; x < e; x++) out[x] = pack(a[x]);
      } else {
        if (atB != k + 1) { row(src + (size_t)(k + 1) * SRC, b); atB = k + 1; }
        for (int x = s; x < e; x++) out[x] = pack(mix(a[x], b[x], w));
      }
    }
  }
};
