// Desk mode and turning the picture: the maths of a turn, a tap on a turned screen, the pet staying in view
// by day, the night, and games and care counting as steps up to the day's goal.
#include "Arduino.h"
#include "Arduino_GFX_Library.h"
#include "Preferences.h"
#include "pet.h"
#include "audio.h"
#include "party.h"
#include "steps.h"
#include "../../../turn.h"
#include "../../../desk.h"
#include <cstdio>
#include <vector>

uint32_t g_seed = 0xDE5C;
FakeSerial Serial; FakeESP ESP; FakeWire Wire;
volatile int g_touchX = 0, g_touchY = 0; volatile bool g_touchDown = false;
void FakeESP::restart() { exit(0); }
int FakeSerial::available() { return 0; }
String FakeSerial::readStringUntil(char) { return String(""); }
void setup(); void loop(); void render(); void emuSetMillis(uint32_t); void emuFireInterrupt();
extern Pet pet;
extern uint32_t lastInteract;
extern bool screenOff, g_emuUsb, gStandbyOn, gDesk, gDeskOn, clockOpen, menuOpen;
extern uint8_t dimStage, settingsPage, gStandbyClock;
extern Arduino_CO5300 *panel;

static int bad = 0;
static void ck(bool ok, const char *w) { printf("%s  %s\n", ok ? "PASS" : "FAIL", w); if (!ok) bad++; }
static uint32_t T0 = 5000000;
static const uint32_t DAY = 20400UL * 86400UL;
static int hour = 12;
static void at(uint32_t ms) {
  for (int i = 0; i < 2; i++) { pet.lastSeenEpoch = DAY + hour * 3600UL; emuSetMillis(T0 + ms + i); loop(); }
}
static void fresh() {
  pet.fullness = pet.joy = pet.energy = pet.hygiene = 80; pet.poops = 0; pet.sickness = SICK_NONE; pet.sleeping = false; pet.ceremony = CER_NONE;
  while (pet.hasLearnOffer()) pet.declineLearn();
  T0 += 10000000; emuSetMillis(T0);
  if (screenOff) { screenOff = false; pet.setScreenOff(false); }
  menuOpen = clockOpen = false; lastInteract = T0;
  at(10);
}
// a finger on the PANEL, where the turned picture shows the design point (x, y)
static void tapDesign(int x, int y, uint32_t &t) {
  int px = 0, py = 0;
  for (int a = 0; a < 466; a++) { int cx, cy; turnPoint(gTurn, 466, 466, a, 0, cx, cy); if (gTurn & 1 ? cy == y : cx == x) px = a; turnPoint(gTurn, 466, 466, 0, a, cx, cy); if (gTurn & 1 ? cx == x : cy == y) py = a; }
  g_touchX = px; g_touchY = py; g_touchDown = true;
  for (int i = 0; i < 4; i++) { emuFireInterrupt(); emuSetMillis(T0 + (t += 25)); loop(); }
  g_touchDown = false;
  for (int i = 0; i < 4; i++) { emuFireInterrupt(); emuSetMillis(T0 + (t += 25)); loop(); }
}

static void maths() {
  const int W = 50, H = 50;   // not a multiple of the strip, like 466
  std::vector<uint16_t> src(W * H), out(W * H);
  for (int i = 0; i < W * H; i++) src[i] = (uint16_t)i;
  bool all = true, corner = true;
  for (int t = 0; t < 4; t++) {
    for (int y = 0; y < H; y += TURN_STRIP) turnStrip(src.data(), W, H, t, 0, 0, y, H - y < TURN_STRIP ? H - y : TURN_STRIP, &out[y * W]);
    for (int py = 0; py < H; py++) for (int px = 0; px < W; px++) { int x, y; turnPoint(t, W, H, px, py, x, y); if (out[py * W + px] != src[y * W + x]) all = false; }
    const int topLeft[4] = { 0, W - 1, W * H - 1, (H - 1) * W };   // clockwise: top left, top right, bottom right, bottom left
    if (out[topLeft[t]] != src[0]) corner = false;
  }
  ck(all, "in every turn a touch lands on the pixel under the finger");
  ck(corner, "turns go clockwise");
  bool shift = true;
  for (int t = 0; t < 4; t++) {
    turnStrip(src.data(), W, H, t, 3, -2, 16, 16, &out[0]);
    for (int r = 0; r < 16; r++) for (int px = 0; px < W; px++) {
      int x, y; turnPoint(t, W, H, px, 16 + r, x, y);
      if (out[r * W + px] != src[turnClamp(y + 2, H) * W + turnClamp(x - 3, W)]) shift = false;
    }
  }
  ck(shift, "a moved picture repeats its edge, turned or not");
  std::vector<uint16_t> ws(41 * 50), wo(41 * 50);
  for (size_t i = 0; i < ws.size(); i++) ws[i] = (uint16_t)i;
  for (int y = 0; y < 50; y += 16) turnStrip(ws.data(), 41, 50, 2, 0, 0, y, 50 - y < 16 ? 50 - y : 16, &wo[y * 41]);
  ck(wo[0] == ws.back() && wo.back() == ws[0], "the watch's tall glass turns upside down");
  ck(turnValid(1, 410, 502) == 0 && turnValid(2, 410, 502) == 2 && turnValid(3, 466, 466) == 3 && turnValid(255, 410, 502) == 0, "the watch refuses a quarter turn");
  ck(turnNext(3, 466, 466) == 0 && turnNext(0, 410, 502) == 2 && turnNext(2, 410, 502) == 0, "the setting steps round");
  float x, y; turnVec(1, 0, 1, x, y);
  ck(x == 1 && y == 0, "a tilt towards the panel's bottom rolls to the turned picture's right");
}

int main() {
  maths();
  ck(deskSteps(0, 500, 10000) == 500 && deskSteps(9800, 500, 10000) == 200 && deskSteps(10000, 500, 10000) == 0 && deskSteps(99999, 500, 10000) == 0, "desk steps stop at the goal");
  setup();
  pet.setGameMode(0);
  pet.dbgHatchAs(1, false);
  g_emuUsb = true;

  // the page: turn the screen, then keep tapping it where it now is
  fresh();
  clockOpen = true; settingsPage = 9;   // SET_DESK
  uint32_t t = 100; bool turns = true;
  for (int i = 1; i <= 4; i++) { tapDesign(233, 156, t); turns = turns && gTurn == (i & 3); }
  ck(turns, "each tap turns it once, wherever the button went");
  tapDesign(233, 156, t);
  { Preferences p; p.begin("tamapoke", true); ck(gTurn == 1 && p.getUChar("trn", 9) == 1, "saved"); p.end(); }
  ck(gDesk, "desk mode is ON by default");
  tapDesign(233, 216, t);
  { Preferences p; p.begin("tamapoke", true); ck(!gDesk && !pet.deskMode && p.getUChar("dsk", 9) == 0, "tapped on a turned screen it goes off, saved"); p.end(); }
  tapDesign(233, 216, t);
  { Preferences p; p.begin("tamapoke", true); ck(gDesk && pet.deskMode && p.getUChar("dsk", 9) == 1, "and on again, saved"); p.end(); }

  // both switched on, as it comes from the factory: the clock wins, on a desk too
  gStandbyClock = 1; fresh();
  at(95000); ck(gStandbyOn && !gDeskOn, "left alone by day with the standby clock on: the clock");
  at(400000); ck(gStandbyOn && !gDeskOn && !screenOff, "and it stays");
  { uint32_t w = 400100; tapDesign(233, 240, w); ck(!gStandbyOn && !gDeskOn && dimStage == 0, "a touch brings the pet back"); }
  // the clock switched off: the pet stays in view
  gStandbyClock = 0; fresh();
  at(80000); ck(!gDeskOn && !gStandbyOn, "just used, clock off: the normal screen");
  at(95000); ck(gDeskOn && !gStandbyOn, "left alone on USB by day with the clock off: the pet");
  at(400000); ck(gDeskOn && !screenOff && panel->brightness == DESK_BRIGHT_MAX, "still in view, at a gentle brightness");
  { int8_t x0 = gShiftX, y0 = gShiftY; bool moved = false; for (int m = 1; m < 4; m++) { emuSetMillis(T0 + 400100 + m); pet.lastSeenEpoch = DAY + hour * 3600UL + m * 60; loop(); moved = moved || gShiftX != x0 || gShiftY != y0; } ck(moved, "and it moves a little every minute"); }
  hour = 21; at(500000); ck(!gDeskOn && !gShiftX && !gShiftY, "at night the desk gives way");
  hour = 8; at(600000); ck(gDeskOn, "the pet again in the morning");
  fresh(); g_emuUsb = false; at(100000); ck(!gDeskOn, "on battery it saves power as always"); g_emuUsb = true;
  gStandbyClock = 1; gDesk = false; fresh(); at(95000); while (pet.hasLearnOffer()) pet.declineLearn(); at(95100); ck(gStandbyOn && !gDeskOn, "with desk mode off nothing changes");

  // a touch only wakes it
  gDesk = true; gStandbyClock = 0; fresh(); at(95000); t = 95100; tapDesign(233, 240, t);
  ck(!gDeskOn && dimStage == 0, "a touch brings the buttons back");

  // games and care as steps
  hour = 12; fresh(); pet.deskMode = false;
  uint32_t s0 = pet.stepsToday(); pet.playResult(5); ck(pet.stepsToday() == s0, "without desk mode a game is not a walk");
  pet.deskMode = true;
  uint32_t adv = pet.advSteps, gym = pet.gymSteps; pet.playResult(5);
  ck(pet.stepsToday() == s0 + DESK_STEPS_GAME && pet.advSteps == adv + DESK_STEPS_GAME && pet.gymSteps == gym + DESK_STEPS_GAME, "a game moves the day, the route and the road to the gym");
  for (int i = 0; i < 60; i++) pet.playResult(5);
  ck(pet.stepsToday() == STEP_GOAL, "and stops at the day's goal");
  pet.addSteps(100); ck(pet.stepsToday() == STEP_GOAL + 100, "real steps still count past it");
  printf(bad ? "%d FAILED\n" : "ALL PASSED\n", bad);
  return bad ? 1 : 0;
}
