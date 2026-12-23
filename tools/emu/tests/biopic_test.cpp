// The drawn biomes as painted pictures (bio0..bio6.bin on the card): shown in place of the drawn scenery, dimmed at
// night, and the drawn scenery as before when the card does not have them. Each case has its opposite so it cannot
// pass for the wrong reason: the same screen is rendered with and without the files, by day and by night.
#include "Arduino.h"
#include "Arduino_GFX_Library.h"
#include "Preferences.h"
#include "pet.h"
#include "sdmon.h"
#include "dex.h"
#include <cstdio>
#include <string>
#include <vector>
#include <sys/stat.h>
#ifdef _WIN32
#define MKDIR(d) mkdir(d)
#else
#define MKDIR(d) mkdir(d, 0755)
#endif
uint32_t g_seed = 7; FakeSerial Serial; FakeESP ESP; FakeWire Wire;
volatile int g_touchX = 0, g_touchY = 0; volatile bool g_touchDown = false;
void FakeESP::restart() { exit(0); }
int FakeSerial::available() { return 0; }
String FakeSerial::readStringUntil(char) { return String(""); }
void setup(); void render();
void emuSetSpriteDir(const char *);
extern Arduino_Canvas *gfx;
extern Pet pet;
extern PaintedScene gPainted;

static int bad = 0;
static void ck(bool ok, const char *w) { printf("%s  %s\n", ok ? "PASS" : "FAIL", w); if (!ok) bad++; }
static uint16_t C(int r, int g, int b) { return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)); }

static const uint16_t BIO_COL[PIC_BIO_COUNT] = { C(200, 40, 40), C(40, 200, 40), C(40, 40, 200), C(200, 200, 40), C(40, 200, 200), C(200, 40, 200), C(240, 240, 240) };

static void writeBio(const std::string &dir, int n, uint16_t col) {
  std::vector<uint16_t> px(466 * 466, col);
  FILE *f = fopen((dir + "/bio" + std::to_string(n) + ".bin").c_str(), "wb");
  const uint8_t hd[10] = { 'T', 'S', 'C', 'N', 466 & 255, 466 >> 8, 466 & 255, 466 >> 8, 0, 0 };
  fwrite(hd, 1, 10, f); fwrite(px.data(), 2, px.size(), f); fclose(f);
}
static uint16_t sample() { return gfx->buffer()[300 * 466 + 70]; }   // open scenery: clear of the header, the icons, the notices and the creature
static void frames(int n) { for (int i = 0; i < n; i++) render(); }

int main() {
  const std::string withDir = "biopic_with", emptyDir = "biopic_empty";
  MKDIR(withDir.c_str()); MKDIR(emptyDir.c_str());
  for (int n = 0; n < PIC_BIO_COUNT; n++) writeBio(withDir, n, BIO_COL[n]);
  ck(picIsBiome(PIC_BIO_FIRST) && picIsBiome(PIC_BIO_FIRST + PIC_BIO_COUNT - 1) && !picIsBiome(PIC_BIO_FIRST - 1) && !picIsBiome(PIC_BIO_FIRST + PIC_BIO_COUNT),
     "the picture numbers cover exactly one picture per biome");
  int top = 0;
  for (int d = 1; d <= DEX_COUNT; d++) if (DEX_TBL[d].biome > top) top = DEX_TBL[d].biome;
  ck(top + 1 == PIC_BIO_COUNT && PIC_BIO_FIRST >= PIC_XMAS + 2, "one picture for every biome the dex uses, after the habitats and the Christmas sceneries");

  emuSetSpriteDir(emptyDir.c_str());
  setup(); frames(4);
  if (pet.awaitingStarter()) pet.chooseStarter(4);
  while (pet.hasLearnOffer()) pet.declineLearn();
  pet.pickScenery(-1);
  const int16_t DEX[4] = { 4, 7, 1, 94 };    // fire, water, grass, ghost: four different biomes
  for (int16_t d : DEX) {
    const uint8_t want = DEX_TBL[d].biome;
    pet.dbgHatchAs(d, false); while (pet.hasLearnOffer()) pet.declineLearn();
    pet.lastSeenEpoch = 1767225600UL + 12 * 3600UL;   // noon
    emuSetSpriteDir(emptyDir.c_str()); frames(3);
    const uint16_t drawn = sample();
    ck(drawn != BIO_COL[want], "without the files the drawn scenery is on screen");
    emuSetSpriteDir(withDir.c_str()); gPainted.forget(); frames(3);
    ck(sample() == BIO_COL[want], "with the file the picture of ITS biome is on screen");
    pet.lastSeenEpoch = 1767225600UL + 22 * 3600UL;   // night
    frames(3);
    const uint16_t night = sample();
    ck(night != BIO_COL[want] && night != drawn, "at night the same picture is dimmed");
    ck(((night >> 11) & 31) <= (((BIO_COL[want] >> 11) & 31) * 2 / 5 + 2), "to the night blue the habitats use");
    emuSetSpriteDir(emptyDir.c_str()); gPainted.unload(); gPainted.forget(); frames(3);
    ck(sample() != BIO_COL[want], "and taking the files away puts the drawn scenery back");
  }
  printf(bad ? "FAILURES: %d\n" : "ALL PASSED\n", bad);
  return bad != 0;
}
