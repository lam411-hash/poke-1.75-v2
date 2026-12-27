// Potions: found in the Tall Grass, used in battle (ITEM / the wild ball menu's
// POTIONS) and from the party sheet. On the real sketch, through the real taps.
#include "Arduino.h"
#include <cstring>
#include "Arduino_GFX_Library.h"
#include "Preferences.h"
#include "pet.h"
#include "audio.h"
#include "party.h"
#include "moves.h"
#include "battle.h"
#include "wild.h"
#include "save.h"
#include <chrono>
#include <thread>

uint32_t g_seed = 0xBE7C4;
FakeSerial Serial;
FakeESP ESP;
FakeWire Wire;
volatile int g_touchX = 0, g_touchY = 0;
volatile bool g_touchDown = false;
void FakeESP::restart() { exit(0); }
int FakeSerial::available() { return 0; }
String FakeSerial::readStringUntil(char) { return String(""); }

void setup(); void loop();
extern Pet pet;
extern Party party;
extern bool battleOpen, btlOver, btlWon, btlWild, btlLink, partyOpen;
extern uint8_t btlMenu, btlMsgCount, partyDetail;
extern Combatant btlFoe, btlYou;
extern char btlMsg[12][40];
bool startWildBattle();
void battleTap(int16_t x, int16_t y);
void startTrainerBattle(uint8_t idx, bool hard);

static int bad = 0;
static void ck(bool ok, const char *what) {
  printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok) bad++;
}
static void pumpMs(int ms) {
  for (int i = 0; i < ms / 30; i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    loop();
  }
}
static void click(int x, int y) {
  g_touchX = x; g_touchY = y; g_touchDown = true;
  emuFireInterrupt();
  pumpMs(150);
  g_touchDown = false;
  emuFireInterrupt();
  pumpMs(150);
}
static void ready() {
  pet.dbgHatchAs(6, false);
  pet.ageMinutes = 40UL * MINUTES_PER_LEVEL;
  pet.ceremony = CER_NONE;
  pet.sleeping = false;
  pet.fullness = pet.joy = pet.energy = pet.hygiene = 80;
  pet.sickness = SICK_NONE;
  pet.poops = 0;
  pet.hpPct = 100;
  while (pet.hasLearnOffer()) pet.declineLearn();
  pet.wildBalls[0] = 10;
  pet.wildFreeDay = 0; pet.wildCharges = 0;
  battleOpen = false; btlMsgCount = 0;
}
extern uint8_t btlSquadN, btlSquadAt;
extern Combatant btlSquad[];
uint8_t btlBench(uint8_t *out);
void btlBenchCellCenter(uint8_t c, int16_t &x, int16_t &y);

static PartyMon mk(int16_t dex, const char *nick) {
  PartyMon m; m.dex = dex; m.level = 30; snprintf(m.nick, sizeof(m.nick), "%s", nick); return m;
}
static void fullTeam() {
  for (uint8_t i = 0; i < PARTY_SLOTS; i++) if (!party.slots[i].empty()) party.releaseAt(i);
  static const int16_t D[6] = { 25, 7, 1, 4, 143, 131 };
  static const char *N[6] = { "ONE", "TWO", "THREE", "FOUR", "FIVE", "SIX" };
  for (int k = 0; k < 6; k++) party.add(mk(D[k], N[k]));
  for (int k = 0; k < 6; k++) party.hpPct[k] = 100;
  party.save();
}

int main() {
  setup();
  pumpMs(120);
  click(233, 108 + 30);
  pumpMs(60);
  click(233, 145);
  if (pet.awaitingStarter()) { printf("FAIL: no starter\n"); return 1; }
  pumpMs(120);

  // a full party and the live pet: the squad is six (like the games), the bench five
  ready();
  fullTeam();
  ck(startWildBattle(), "a wild fight with a full party");
  ck(btlSquadN == TRAINER_TEAM_MAX, "the squad is six: the pet and the first five");
  uint8_t bench[6];
  uint8_t nb = btlBench(bench);
  ck(nb == btlSquadN - 1, "the bench is everyone but the one fighting: five");

  // every bench cell switches to exactly the creature it shows
  for (uint8_t c = 0; c < nb; c++) {
    btlMsgCount = 0;
    btlYou.hp = btlYou.maxHp;
    nb = btlBench(bench);
    const uint8_t want = bench[c];
    char name[16]; snprintf(name, sizeof(name), "%s", btlSquad[want].name);
    btlMenu = 2;
    int16_t bx, by; btlBenchCellCenter(c, bx, by);
    battleTap(bx, by);
    char what[80]; snprintf(what, sizeof(what), "bench cell %u brings on %s", (unsigned)c, name);
    ck(btlSquadAt == want && !strcmp(btlYou.name, name), what);
    if (!battleOpen || btlOver) break;
  }
  // the fighter is never listed; nobody is listed twice
  nb = btlBench(bench);
  bool ok = true;
  for (uint8_t a = 0; a < nb; a++) { ok &= bench[a] != btlSquadAt; for (uint8_t b = a + 1; b < nb; b++) ok &= bench[a] != bench[b]; }
  ck(ok && nb == btlSquadN - 1, "after switching around: still everyone else, once each");

  // BACK is the sixth cell
  btlMsgCount = 0;                        // a tap pages through waiting messages first
  ck(battleOpen && !btlOver, "(still fighting)");
  btlMenu = 2;
  { int16_t bx, by; btlBenchCellCenter(5, bx, by); battleTap(bx, by); }
  ck(btlMenu == 0, "BACK, the sixth cell, goes back without switching");

  // a fainted bench member is shown but refused
  nb = btlBench(bench);
  const uint8_t who = bench[nb - 1];
  btlSquad[who].hp = 0;
  const uint8_t at = btlSquadAt;
  btlMsgCount = 0;
  btlMenu = 2;
  { int16_t bx, by; btlBenchCellCenter(nb - 1, bx, by); battleTap(bx, by); }
  ck(btlSquadAt == at && btlMenu == 2, "a fainted one cannot be brought on");

  if (bad) { printf("FAILURES: %d\n", bad); return 1; }
  printf("bench test passed\n");
  return 0;
}
