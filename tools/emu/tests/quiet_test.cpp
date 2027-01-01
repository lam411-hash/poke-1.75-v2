// Quiet when idle: by day too nothing sounds by itself, but what is in use, the alarm and the bedtime reminder do.
#include "Arduino.h"
#include "Arduino_GFX_Library.h"
#include "Preferences.h"
#include "pet.h"
#include "i18n.h"
#include <cstdio>
#include <fstream>
#include <vector>
#include <string>
#include <cstdlib>
extern const uint8_t SET_PAGE_ABOUT;   // by name: this repo adds Settings > Walking before it
uint32_t g_seed = 11; FakeSerial Serial; FakeESP ESP; FakeWire Wire;
volatile int g_touchX = 0, g_touchY = 0; volatile bool g_touchDown = false;
void FakeESP::restart() { exit(0); }
int FakeSerial::available() { return 0; }
String FakeSerial::readStringUntil(char) { return String(""); }
void setup(); void loop(); void render(); void clockTap(int16_t, int16_t); void onSwipe(int); void openClock(); void emuSetMillis(uint32_t);
bool soundQuietNow(uint32_t); void startFunPackGame(uint8_t);
extern Pet pet; extern Arduino_Canvas *gfx; extern uint8_t gIdleQuiet, settingsPage; extern uint32_t lastTouchAt, lastInteract;
extern bool clockOpen, menuOpen, fpOpen, g_emuQuiet, gClassMode; extern int g_emuHeard;
static int bad = 0;
static void ck(bool ok, const char *w) { printf("%s  %s\n", ok ? "PASS" : "FAIL", w); if (!ok) bad++; }
static void shot(const char *p) {
  std::vector<uint8_t> b(466 * 466 * 3); const uint16_t *f = gfx->getFramebuffer();
  for (int i = 0; i < 466 * 466; i++) { b[i*3] = (f[i] >> 11) << 3; b[i*3+1] = ((f[i] >> 5) & 63) << 2; b[i*3+2] = (f[i] & 31) << 3; }
  std::ofstream o(p, std::ios::binary); o << "P6\n466 466\n255\n"; o.write((char *)b.data(), b.size());
}
int main() {
  setup(); pet.setGameMode(0); pet.chooseStarter(1); pet.dbgHatchAs(1, false); pet.ceremony = 0;
  while (pet.hasLearnOffer()) pet.declineLearn();
  const uint32_t day = 20400UL * 86400UL, T = 5000000;
  ck(gIdleQuiet == 1, "on from the factory");
  pet.setClock(day + 12 * 3600); lastTouchAt = T - 120000;
  ck(soundQuietNow(T), "at noon, untouched: nothing sounds by itself");
  lastTouchAt = T - 30000; ck(!soundQuietNow(T), "touched half a minute ago: it sounds");
  lastTouchAt = T - 120000;
  menuOpen = true; ck(soundQuietNow(T), "a menu left open does not let the warnings through"); menuOpen = false;
  pet.learnQueue[0] = 1; pet.learnQCount = 1; ck(soundQuietNow(T), "nor a move waiting to be learnt"); pet.learnQCount = 0;
  startFunPackGame(0); ck(fpOpen && !soundQuietNow(T), "a game played by tilting still sounds"); fpOpen = false;
  // the switch
  openClock(); settingsPage = 1; render();
  if (const char *d = getenv("QUIET_SHOTS")) for (int l = 0; l < LANG_COUNT; l++) { setLang((Lang)l); render(); shot((std::string(d) + "/" + std::to_string(l) + ".ppm").c_str()); }
  clockTap(233, 300); ck(!gIdleQuiet, "a tap on the pill switches it off");
  { Preferences p; p.begin("tamapoke", true); ck(p.getUChar("iqt", 9) == 0, "and it is saved"); p.end(); }
  render(); clockOpen = false; lastTouchAt = T - 120000;
  ck(!soundQuietNow(T), "off: the day sounds as before");
  pet.setClock(day + 23 * 3600); ck(soundQuietNow(T), "and the night is quiet either way");
  openClock(); settingsPage = 1; clockTap(233, 300); ck(gIdleQuiet == 1, "and back on");
  settingsPage = SET_PAGE_ABOUT; onSwipe(-1); ck(settingsPage == 0, "About is the last page: the next one is the first"); clockOpen = false;
  // the bedtime reminder, by day (20:00) and untouched for long
  pet.parentBed = 20; pet.bedRemDay = 0;
  uint32_t t = 9000000; emuSetMillis(t); lastTouchAt = t - 600000; lastInteract = t;
  pet.setClock(day + 19 * 3600 + 1800); loop();
  ck(g_emuQuiet, "before the hour it is quiet");
  const int heard = g_emuHeard;
  pet.setClock(day + 20 * 3600 + 5); t += 1500; emuSetMillis(t); loop();
  ck(!pet.bedReminderDue() && g_emuHeard > heard, "the bedtime reminder is heard");
  gClassMode = true; pet.bedRemDay = 0; const int before = g_emuHeard; lastTouchAt = t - 600000; t += 1500; emuSetMillis(t); loop();
  ck(!pet.bedReminderDue() && g_emuHeard == before, "but not in class mode"); gClassMode = false;
  printf(bad ? "%d FAILED\n" : "ALL PASSED\n", bad);
  return bad ? 1 : 0;
}
