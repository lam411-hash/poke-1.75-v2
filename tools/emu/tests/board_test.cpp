// 2.06 window mode: how the 466x466 canvas is cropped onto the 410x502 glass, and how
// a touch on the glass maps back. Pure functions from window206.h.
#include "Arduino.h"
#include "Preferences.h"
#include "pet.h"
#include "window206.h"
#include <cstdio>
#include <vector>
uint32_t g_seed=5; FakeSerial Serial; FakeESP ESP; FakeWire Wire;
volatile int g_touchX=0,g_touchY=0; volatile bool g_touchDown=false; bool wasPressed=false;
uint32_t millis(){return 0;} void FakeESP::restart(){exit(0);}
int FakeSerial::available(){return 0;} String FakeSerial::readStringUntil(char){return String("");}
void sfxPlay(uint8_t){}
static int bad=0;
static void ck(bool ok,const char*w){printf("%s  %s\n",ok?"PASS":"FAIL",w); if(!ok)bad++;}

int main(){
  const int CW = 466, CH = 466, PW = 410, PH = 502;
  ck(winX0(CW, PW) == 28 && winY0(CH, PH) == 18, "window starts at column 28, glass row 18");

  // crop: every canvas pixel carries its own coordinates
  std::vector<uint16_t> canvas(CW * CH), glass(PW * PH, 0xFFFF);
  for (int y = 0; y < CH; y++) for (int x = 0; x < CW; x++) canvas[y * CW + x] = (uint16_t)((y * 7 + x) & 0x7FFF);
  winCrop(canvas.data(), CW, CH, glass.data(), PW, PH);
  bool rowsOk = true, barsOk = true;
  for (int y = 0; y < PH; y++) for (int x = 0; x < PW; x++) {
    uint16_t g = glass[y * PW + x];
    int cy = y - 18;
    if (cy < 0) { if (g != canvas[(-1 - cy) * CW + x + 28]) barsOk = false; }               // top bar mirrors rows 0, 1, 2...
    else if (cy >= CH) { if (g != canvas[(CH - 1 - (cy - CH)) * CW + x + 28]) barsOk = false; }  // bottom bar mirrors the last rows
    else if (g != canvas[cy * CW + x + 28]) rowsOk = false;
  }
  ck(rowsOk, "glass row y shows canvas row y-18, columns 28..437");
  ck(barsOk, "the 18-row bars mirror the first and last canvas rows");
  ck(glass[18 * PW + 0] == canvas[0 * CW + 28] && glass[(18 + 465) * PW + 409] == canvas[465 * CW + 437], "first and last visible pixels");

  // touch: glass -> canvas
  int16_t cx = -1, cy = -1;
  ck(winTouch(0, 18, CW, CH, PW, PH, &cx, &cy) && cx == 28 && cy == 0, "glass top-left of the window -> canvas (28,0)");
  ck(winTouch(409, 483, CW, CH, PW, PH, &cx, &cy) && cx == 437 && cy == 465, "glass bottom-right of the window -> canvas (437,465)");
  ck(winTouch(205, 251, CW, CH, PW, PH, &cx, &cy) && cx == 233 && cy == 233, "glass centre -> canvas centre (233,233)");
  ck(!winTouch(100, 17, CW, CH, PW, PH, &cx, &cy), "a touch in the top bar is ignored");
  ck(!winTouch(100, 484, CW, CH, PW, PH, &cx, &cy), "a touch in the bottom bar is ignored");
  ck(!winTouch(-1, 200, CW, CH, PW, PH, &cx, &cy) && !winTouch(410, 200, CW, CH, PW, PH, &cx, &cy), "off the glass is ignored");
  ck(!winTouch(200, 502, CW, CH, PW, PH, &cx, &cy) && !winTouch(200, -3, CW, CH, PW, PH, &cx, &cy), "below or above the glass is ignored");

  // round trip: a canvas point drawn on the glass is touched back to itself
  bool rt = true;
  for (int y = 0; y < CH; y += 13) for (int x = 28; x < 438; x += 11) {
    int gx = x - 28, gy = y + 18; int16_t rx, ry;
    if (!winTouch(gx, gy, CW, CH, PW, PH, &rx, &ry) || rx != x || ry != y) rt = false;
  }
  ck(rt, "draw then touch gives the same canvas point");

  // bands: a touch in the 18-row bands is kept (rows -18..-1 and 466..483), only off the glass is refused
  ck(winTouchBand(100, 0, CW, CH, PW, PH, &cx, &cy) && cy == -18 && cx == 128, "glass row 0 is band row -18");
  ck(winTouchBand(100, 501, CW, CH, PW, PH, &cx, &cy) && cy == 483, "glass row 501 is band row 483");
  ck(winTouchBand(100, 18, CW, CH, PW, PH, &cx, &cy) && cy == 0, "band touch: design row 0 stays row 0");
  ck(!winTouchBand(100, 502, CW, CH, PW, PH, &cx, &cy) && !winTouchBand(410, 100, CW, CH, PW, PH, &cx, &cy), "band touch: off the glass is refused");
  // main screen: the top group is drawn 14 rows up, the bottom group 14 rows down; a touch goes back
  ck(winDesignY(20, CH, true) == 34 && winDesignY(-4, CH, true) == 10, "main: a finger on the raised chip row maps down by 14 (design 10 is drawn at -4)");
  ck(winDesignY(60, CH, true) == 60 && winDesignY(200, CH, true) == 200 && winDesignY(320, CH, true) == 320, "main: the middle is untouched");
  ck(winDesignY(340, CH, true) == 326 && winDesignY(483, CH, true) == 465, "main: the lowered buttons map up by 14, the last band row is the last design row");
  ck(winDesignY(-10, CH, false) == 0 && winDesignY(470, CH, false) == 465 && winDesignY(250, CH, false) == 250, "other screens: a band touch counts as the nearest design row");
  // on the 1.75 (same size) the helpers are the identity
  ck(winX0(466, 466) == 0 && winY0(466, 466) == 0 && winTouch(77, 300, 466, 466, 466, 466, &cx, &cy) && cx == 77 && cy == 300, "equal sizes: identity");
  printf("%s\n", bad ? "FAILED" : "all passed");
  return bad ? 1 : 0;
}
