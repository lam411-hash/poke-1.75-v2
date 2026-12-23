// Class mode, for a device that children share: the settings open on one page and nothing else, the four
// digits the teacher chose lock and unlock it, a wrong code does nothing, and the code is saved.
#include "Arduino.h"
#include "Arduino_GFX_Library.h"
#include "Preferences.h"
#include "pet.h"
#include "i18n.h"
#include <cstdio>
#include <cstring>
uint32_t g_seed = 4; FakeSerial Serial; FakeESP ESP; FakeWire Wire;
volatile int g_touchX = 0, g_touchY = 0; volatile bool g_touchDown = false;
void FakeESP::restart() { exit(0); }
int FakeSerial::available() { return 0; }
String FakeSerial::readStringUntil(char) { return String(""); }
void setup(); void render(); void onTap(int16_t, int16_t); void onSwipe(int); void openClock(); void classSet(uint16_t);
extern Pet pet; extern uint8_t settingsPage, classPad;
extern bool clockOpen, gClassMode; extern uint16_t gClassCode;
static int bad = 0;
static void ck(bool ok, const char *m) { if (!ok) { printf("  FAIL %s\n", m); bad++; } else printf("  ok   %s\n", m); }
static void key(char c) { const char *K = "123456789<0"; int k = (int)(strchr(K, c) - K); onTap(233 - 128 + (k % 3) * 88 + 40, 136 + (k / 3) * 52 + 23); }
static void type4(const char *s) { for (; *s; s++) key(*s); }
#define OKBTN onTap(233, 382)
#define ROW onTap(233, 150)
int main() {
  setup(); pet.setGameMode(0); pet.chooseStarter(1); pet.dbgHatchAs(1, false); pet.ceremony = 0; while (pet.hasLearnOffer()) pet.declineLearn(); render();
  openClock(); settingsPage = 10; render(); ROW; ck(classPad == 1, "the switch asks for a new code");
  render(); type4("48"); OKBTN; ck(!gClassMode && !classPad, "two digits are no code");
  ROW; type4("4823"); key('<'); key('1'); render(); OKBTN; ck(gClassMode && gClassCode == 4822, "four digits lock it");
  clockOpen = false; openClock(); ck(settingsPage == 10, "the settings open on the class page");
  onSwipe(-1); ck(settingsPage == 10, "and no swipe leaves it"); render();
  ROW; ck(classPad == 2, "to leave it asks"); type4("1111"); OKBTN; ck(gClassMode, "a wrong code does nothing");
  render(); type4("4821"); OKBTN; ck(!gClassMode, "the right one opens it");
  onSwipe(-1); ck(settingsPage == 11 || settingsPage == 9, "and the pages turn again"); clockOpen = false;
  { classSet(1); Preferences p; p.begin("tamapoke", true); ck(p.getUShort("cls", 0) == 1, "0000 is a code too, and it is saved"); p.end(); ck(gClassMode, "and it locks"); classSet(0); ck(!gClassMode, "and classSet(0) opens"); }
  printf(bad ? "%d FAILED\n" : "ALL PASSED\n", bad);
  return bad ? 1 : 0;
}
