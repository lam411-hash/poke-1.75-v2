#pragma once
#include <stdint.h>
#include <string.h>
// Window mode (2.06 watch): the game draws a cw x ch canvas (466x466) and the glass is
// pw x ph (410x502). The glass shows the canvas' central pw columns, centred vertically,
// with black bars above and below. Pure functions so the desktop tests can reach them.

static inline int winX0(int cw, int pw) { return (cw - pw) / 2; }   // first canvas column shown
static inline int winY0(int ch, int ph) { return (ph - ch) / 2; }   // glass row of canvas row 0

// Copies the window of the canvas into a pw x ph glass buffer. The bars above and below mirror the canvas'
// rows next to them, so a plain page background carries on to the glass edge and a picture carries on too.
static inline void winCrop(const uint16_t *canvas, int cw, int ch, uint16_t *glass, int pw, int ph) {
  const int x0 = winX0(cw, pw), y0 = winY0(ch, ph);
  for (int y = 0; y < ch; y++) {
    const int gy = y + y0;
    if (gy < 0 || gy >= ph) continue;
    memcpy(glass + (size_t)gy * pw, canvas + (size_t)y * cw + x0, (size_t)pw * 2);
  }
  for (int gy = 0; gy < y0 && gy < ph; gy++)
    memcpy(glass + (size_t)gy * pw, canvas + (size_t)(y0 - 1 - gy) * cw + x0, (size_t)pw * 2);
  for (int gy = y0 + ch; gy < ph; gy++)
    memcpy(glass + (size_t)gy * pw, canvas + (size_t)(ch - 1 - (gy - y0 - ch)) * cw + x0, (size_t)pw * 2);
}

// A touch on the glass -> canvas coordinates. False when it is in a black bar or off the glass.
static inline bool winTouch(int px, int py, int cw, int ch, int pw, int ph, int16_t *cx, int16_t *cy) {
  if (px < 0 || px >= pw || py < 0 || py >= ph) return false;
  const int y = py - winY0(ch, ph);
  if (y < 0 || y >= ch) return false;
  *cx = (int16_t)(px + winX0(cw, pw));
  *cy = (int16_t)y;
  return true;
}

// Native main screen: the clock row, steps chip and streak are drawn WTOP_DY rows higher (into the top
// band), the bars, buttons and up arrow WBOT_DY rows lower (into the bottom band).
#define WTOP_DY (-14)
#define WBOT_DY 14
#define WTOP_LIMIT 50     // design rows above this belong to the top group
#define WBOT_FROM 326     // visual rows from here belong to the bottom group (design 312 + WBOT_DY)

// A touch on the glass -> canvas row, bands included (-18 .. ch+17). False when off the glass.
static inline bool winTouchBand(int px, int py, int cw, int ch, int pw, int ph, int16_t *cx, int16_t *cy) {
  if (px < 0 || px >= pw || py < 0 || py >= ph) return false;
  *cx = (int16_t)(px + winX0(cw, pw));
  *cy = (int16_t)(py - winY0(ch, ph));
  return true;
}

// Where a touch lands in design coordinates. On the main screen the two groups were drawn shifted, so a
// finger on a shifted button is moved back to where the hit tests expect it. A touch in a band, on any
// screen, counts as the nearest design row.
static inline int winDesignY(int y, int ch, bool mainScreen) {
  if (mainScreen) {
    if (y < WTOP_LIMIT) y -= WTOP_DY;
    else if (y >= WBOT_FROM) y -= WBOT_DY;
  }
  return y < 0 ? 0 : (y >= ch ? ch - 1 : y);
}
