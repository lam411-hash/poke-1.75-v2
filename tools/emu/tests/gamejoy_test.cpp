// lastInteract), so here dozeOff() is called the way the sketch calls it.
#include "Arduino.h"
#include "Preferences.h"
#include "pet.h"
#include "party.h"
#include "tourney.h"
#include <cstdio>
uint32_t g_seed=29; FakeSerial Serial; FakeESP ESP; FakeWire Wire;
volatile int g_touchX=0,g_touchY=0; volatile bool g_touchDown=false; bool wasPressed=false;
static uint32_t g_ms=0;
uint32_t millis(){return g_ms;} void FakeESP::restart(){exit(0);}
int FakeSerial::available(){return 0;} String FakeSerial::readStringUntil(char){return String("");}
void sfxPlay(uint8_t){}
static int bad=0;
static void ck(bool ok,const char*w){printf("%s  %s\n",ok?"PASS":"FAIL",w); if(!ok)bad++;}
// Every game, wherever it is opened from, fills the joy ring: the 28 or so of the lists, the ball, the punching bag,
// the reaction test, the school quiz, the Stadium at any place, the contest, music and fishing.
template <class F> static uint8_t gain(Pet &p, F f) {
  p.joy = 40; p.energy = p.fullness = p.hygiene = 80; p.grumpy = false; p.sleeping = false;
  f();
  return p.joy > 40 ? p.joy - 40 : 0;
}
int main() {
  Pet p; p.begin(); p.dbgHatchAs(1, false); p.lastSeenEpoch = 20400UL * 86400UL + 43200UL;
  bool any = true, more = true, grumpy = true; int least = 99;
  for (uint8_t g = 0; g < MINI_COUNT; g++) {
    const int none = gain(p, [&] { p.applyMiniResult(g, 0); }), few = gain(p, [&] { p.applyMiniResult(g, 2); }), lots = gain(p, [&] { p.applyMiniResult(g, 30); });
    if (none < 3) { any = false; printf("      game %d gives %d with no points\n", g, none); }
    if (!(lots > few && few > none)) { more = false; printf("      game %d: %d, %d, %d\n", g, none, few, lots); }
    if (few < least) least = few;
    p.joy = 40; p.grumpy = true; p.applyMiniResult(g, 0); if (p.joy <= 40) grumpy = false; p.grumpy = false;
  }
  printf("      %d games in the lists, the least a poor round gives is %d\n", MINI_COUNT, least);
  ck(any, "every game of the lists cheers it up, even with no points");
  ck(more, "and a better round cheers it up more");
  ck(grumpy, "and still does a little on a grumpy day");
  struct R { const char *n; int lo, hi; };
  const R r[] = {
    { "ball", gain(p, [&] { p.playResult(1); }), gain(p, [&] { p.playResult(20); }) },
    { "punching bag", gain(p, [&] { p.trainStrength(4); }), gain(p, [&] { p.trainStrength(60); }) },
    { "reaction", gain(p, [&] { p.trainSpeed(1); }), gain(p, [&] { p.trainSpeed(20); }) },
    { "school quiz", gain(p, [&] { p.quizDone(0); }), gain(p, [&] { p.quizDone(10); }) },
    { "stadium", gain(p, [&] { p.tourFinish(EV_SPRINT, 3, 1200); }), gain(p, [&] { p.tourFinish(EV_SPRINT, 1, 1100); }) },
  };
  for (const R &x : r) { printf("      %s: %d to %d\n", x.n, x.lo, x.hi); ck(x.lo >= 3 && x.hi > x.lo, x.n); }
  ck(gain(p, [&] { p.enterContest(10); }) >= 3, "the contest, with no ribbon");
  ck(gain(p, [&] { p.playSong(); }) >= 3, "music");
  ck(gain(p, [&] { p.fishCatch(); }) >= 2, "fishing");
  p.joy = 99; p.playResult(20); ck(p.joy == 100, "the ring stops when full");
  printf(bad ? "%d FAILED\n" : "ALL PASSED\n", bad);
  return bad ? 1 : 0;
}
