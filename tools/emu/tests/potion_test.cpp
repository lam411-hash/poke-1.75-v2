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

uint32_t g_seed = 0x507104;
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
extern char gPotionMsg[48];
bool startWildBattle();
void battleTap(int16_t x, int16_t y);
void startTrainerBattle(uint8_t idx, bool hard);
bool partyUsePotion(uint8_t slot);
bool partyPotionHit(int16_t x, int16_t y);
void btlUsePotion(uint8_t kind);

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
// The grid's cell centres, from the same numbers the sketch draws with (69 + i%2*168, 274 + i/2*52).
static int cellX(int i) { return 69 + (i % 2) * 168 + 80; }
static int cellY(int i) { return 274 + (i / 2) * 52 + 22; }

static void ruleTests() {
  // the conversions are the battle's, and round-trip
  ck(hpFromPct(208, 100) == 208 && hpFromPct(208, 0) == 0 && pctFromHp(208, 208) == 100 && pctFromHp(0, 208) == 0, "100% and 0% are exact");
  ck(pctFromHp(1, 208) == 1 && pctFromHp(207, 208) == 99, "a living one never reads 0, a hurt one never 100");
  // the party screen's pick: the weakest that heals it fully, else the strongest
  uint8_t all[3] = { 5, 5, 5 }, noPot[3] = { 0, 5, 5 }, none[3] = { 0, 0, 0 }, onlyP[3] = { 5, 0, 0 };
  ck(potionPick(95, 200, all) == 0, "10 HP missing: a Potion, not a Super");
  ck(potionPick(80, 200, all) == 1, "40 HP missing: a Super Potion (a Potion would not do)");
  ck(potionPick(70, 200, all) == 2, "60 HP missing: past a Super Potion, so a Hyper Potion");
  ck(potionPick(10, 300, all) == 2, "270 HP missing: a Hyper Potion");
  ck(potionPick(95, 200, noPot) == 1, "no Potions left: the next one up");
  ck(potionPick(10, 300, onlyP) == 0, "only Potions: one, even though it cannot heal it all");
  ck(potionPick(0, 200, all) == -1, "fainted: none (that is the Pokemon Center)");
  ck(potionPick(100, 200, all) == -1, "full: none");
  ck(potionPick(50, 200, none) == -1, "no potions: none");

  // the Tall Grass pool: balls and potions, half and half
  int n[FIND_KINDS] = { 0 };
  for (int r = 0; r < 100; r++) n[Pet::grassFindKindForRoll((uint8_t)r)]++;
  ck(n[FIND_BALL] == 28 && n[FIND_GREAT] == 14 && n[FIND_ULTRA] == 7 && n[FIND_MASTER] == 1, "balls: 28/14/7/1 (50%)");
  ck(n[FIND_POTION] == 30 && n[FIND_SUPER] == 15 && n[FIND_HYPER] == 5, "potions: 30/15/5 (50%)");
  ck(!n[FIND_COINS] && !n[FIND_FOOD] && !n[FIND_SOAP] && !n[FIND_SEED], "no coins, food, soap or seeds in the grass");
  ck(Pet::findKindForRoll(30) == FIND_FOOD, "(the walk's own finds are unchanged)");
}

static void giveTests() {
  Pet p; p.dbgHatchAs(1, false);
  for (auto &b : p.wildBalls) b = 0;
  for (auto &q : p.potions) q = 0;
  ck(p.giveGrassFind(60) == FIND_POTION && p.potions[0] == 1, "a Potion goes in the bag");
  ck(p.giveGrassFind(97) == FIND_HYPER && p.potions[2] == 1, "a Hyper Potion");
  p.potions[0] = BALL_STACK_MAX;
  ck(p.giveGrassFind(60) == FIND_SUPER && p.potions[1] == 1, "99 Potions: the next kind down, never coins");
  for (auto &b : p.wildBalls) b = BALL_STACK_MAX;
  for (auto &q : p.potions) q = BALL_STACK_MAX;
  uint32_t c = p.coins;
  ck(p.giveGrassFind(0) == FIND_NONE && p.coins == c, "everything at 99: nothing at all, not coins");
  // saved, and an old save has none
  Pet a; a.begin(); a.potions[0] = 3; a.potions[1] = 2; a.potions[2] = 1; a.saveNow();
  Pet b; b.begin();
  ck(b.potions[0] == 3 && b.potions[1] == 2 && b.potions[2] == 1, "potions are saved");
  { Preferences pr; pr.begin("tamapoke", false); pr.remove("ptn"); pr.end(); }
  Pet o; o.begin();
  ck(o.potions[0] == 0 && o.potions[1] == 0 && o.potions[2] == 0, "a save from before potions: none, and it loads");
}

static void battleTests() {
  // a wild fight: BALLS -> POTIONS -> a Super Potion
  ready();
  pet.potions[0] = 2; pet.potions[1] = 1; pet.potions[2] = 0;
  ck(startWildBattle() && battleOpen && btlWild, "a wild fight");
  btlMsgCount = 0;
  btlYou.hp = btlYou.maxHp / 4;
  btlFoe.hp = btlFoe.maxHp;
  btlMenu = 0;
  battleTap(cellX(1), cellY(1));
  ck(btlMenu == 4, "BALLS opens the balls");
  battleTap(233 - 65, 384 + 22);
  ck(btlMenu == 6, "the bar's POTIONS opens the potions");
  battleTap(233 + 65, 384 + 22);
  ck(btlMenu == 0, "and its BACK goes back");
  btlMenu = 6;
  battleTap(cellX(2), cellY(2));                 // the Hyper Potion: none left
  ck(pet.potions[2] == 0 && btlMsgCount == 0, "none of that kind: nothing happens");
  const uint16_t before = btlYou.hp;
  btlMenu = 6;
  battleTap(cellX(1), cellY(1));                 // a Super Potion
  ck(pet.potions[1] == 0, "a Super Potion is used up");
  ck(btlMsgCount >= 1 && strstr(btlMsg[0], "recovered") && strstr(btlMsg[0], "50"), "it says how much it healed");
  ck(btlMsgCount >= 2, "and it cost the turn: the foe moved");
  ck(btlYou.hp + 0 >= before || btlYou.fainted(), "(health went up before the foe's move)");
  // at full health: refused, nothing spent, no turn lost
  btlMsgCount = 0;
  btlYou.hp = btlYou.maxHp;
  const uint16_t foeHp = btlFoe.hp;
  btlMenu = 6;
  battleTap(cellX(0), cellY(0));
  ck(pet.potions[0] == 2 && btlFoe.hp == foeHp && btlMsgCount == 1 && strstr(btlMsg[0], "healthy"), "full health: no potion spent, no turn lost");
  // it lasts after the fight: run away and look at the stored health
  btlMsgCount = 0;
  btlYou.hp = btlYou.maxHp / 2;
  btlMenu = 6;
  battleTap(cellX(0), cellY(0));
  const uint8_t pctAfter = pctFromHp(btlYou.hp, btlYou.maxHp);
  btlMsgCount = 0; btlMenu = 0;
  battleTap(cellX(3), cellY(3));                 // RUN ...
  battleTap(cellX(2), cellY(2));                 // ... YES
  ck(!battleOpen || btlOver, "running away ends it");
  ck(pet.hpPct == pctAfter || btlYou.fainted(), "the healed health is what is stored");
  battleOpen = false; btlOver = false; btlMenu = 0; btlMsgCount = 0;

  // a trainer's fight: FIGHT and ITEM
  ready();
  pet.potions[0] = 1;
  startTrainerBattle(0, false);
  btlMsgCount = 0; btlMenu = 0;
  btlYou.hp = btlYou.maxHp / 3;
  battleTap(cellX(1), cellY(1));
  ck(btlMenu == 6, "a trainer fight: ITEM opens the potions");
  battleTap(cellX(0), cellY(0));
  ck(pet.potions[0] == 0 && btlMsgCount >= 1 && strstr(btlMsg[0], "recovered"), "a Potion works on a gym leader's fight");
  btlMsgCount = 0; btlMenu = 0;
  battleTap(cellX(0), cellY(0));
  ck(btlMenu == 1, "FIGHT still opens the moves (the left half)");
  battleOpen = false; btlOver = false; btlMenu = 0;

  // over the link: ITEM does nothing (the protocol has no item message)
  ready();
  pet.potions[0] = 3;
  startTrainerBattle(0, false);
  btlLink = true; btlMsgCount = 0; btlMenu = 0;
  btlYou.hp = btlYou.maxHp / 3;
  battleTap(cellX(1), cellY(1));
  ck(btlMenu == 0, "LAN: ITEM does not open");
  btlUsePotion(0);
  ck(pet.potions[0] == 3, "LAN: no potion can be used");
  btlLink = false;
  battleOpen = false; btlOver = false; btlMenu = 0; btlMsgCount = 0;
}

static void partyTests() {
  for (uint8_t i = 0; i < PARTY_SLOTS; i++) if (!party.slots[i].empty()) party.releaseAt(i);
  PartyMon m; m.dex = 9; m.level = 50; snprintf(m.nick, sizeof(m.nick), "TANK");
  party.add(m);
  const uint16_t maxHp = party.vitOf(party.slots[0]);
  party.hpPct[0] = 90;                            // missing ~10% of maxHp
  pet.potions[0] = 1; pet.potions[1] = 1; pet.potions[2] = 1;
  partyOpen = true; partyDetail = 1;
  const uint16_t missing = (uint16_t)(maxHp - hpFromPct(maxHp, 90));
  click(233, 388 + 22);                           // the sheet's POTION button
  const int used = (pet.potions[0] == 0) + 2 * (pet.potions[1] == 0) + 4 * (pet.potions[2] == 0);
  printf("      max HP %u, %u missing -> used %s\n", (unsigned)maxHp, (unsigned)missing,
         used == 1 ? "Potion" : used == 2 ? "Super Potion" : used == 4 ? "Hyper Potion" : "?");
  const int want = missing <= 20 ? 1 : missing <= 50 ? 2 : 4;
  ck(used == want, "the sheet uses the weakest potion that heals it fully");
  ck(party.hpPct[0] == 100, "and it is back to full");
  ck(partyDetail == 1 && strstr(gPotionMsg, "recovered"), "the sheet stays open and says so");
  click(233, 388 + 22);
  ck(pet.potions[0] + pet.potions[1] + pet.potions[2] == 2 && strstr(gPotionMsg, "healthy"), "at full health: nothing spent");
  party.hpPct[0] = 0;
  click(233, 388 + 22);
  ck(pet.potions[0] + pet.potions[1] + pet.potions[2] == 2 && strstr(gPotionMsg, "Center"), "fainted: nothing spent, it points at the Center");
  party.hpPct[0] = 30;
  for (auto &q : pet.potions) q = 0;
  click(233, 388 + 22);
  ck(party.hpPct[0] == 30 && strstr(gPotionMsg, "No potions"), "no potions: it says so");
  ck(partyPotionHit(233, 410) && !partyPotionHit(233, 360), "the button is its own target, clear of SWAP/RELEASE");
  partyDetail = 0; partyOpen = false;
}

int main() {
  ruleTests();
  setup();
  pumpMs(120);
  click(233, 108 + 30);
  pumpMs(60);
  click(233, 145);
  if (pet.awaitingStarter()) { printf("FAIL: no starter\n"); return 1; }
  pumpMs(120);
  giveTests();
  battleTests();
  partyTests();
  if (bad) { printf("FAILURES: %d\n", bad); return 1; }
  printf("potion test passed\n");
  return 0;
}
