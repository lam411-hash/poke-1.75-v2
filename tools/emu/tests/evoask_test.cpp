// Evolution by itself or asking first (Settings > Mode): "Automatic" keeps the old behaviour, "Ask me" waits for a
// yes, keep asks again after a while, and the choice is saved and reachable from the settings page.
#include "Arduino.h"
#include "Arduino_GFX_Library.h"
#include "Preferences.h"
#include "pet.h"
#include "i18n.h"
#include <cstdio>
#include <cstring>
uint32_t g_seed = 5; FakeSerial Serial; FakeESP ESP; FakeWire Wire;
volatile int g_touchX = 0, g_touchY = 0; volatile bool g_touchDown = false;
void FakeESP::restart() { exit(0); }
int FakeSerial::available() { return 0; }
String FakeSerial::readStringUntil(char) { return String(""); }
void setup(); void loop(); void render(); void onTap(int16_t, int16_t); void openClock(); void uiConfirmRects(int *, int *, int *, int *);
extern Pet pet; extern uint8_t settingsPage, choiceKind; extern bool clockOpen; extern uint32_t evoAskAt;
static int bad = 0;
static void ck(bool ok, const char *m) { if (!ok) { printf("  FAIL %s\n", m); bad++; } else printf("  ok   %s\n", m); }
static uint32_t NOW = 100000000UL;
static void ready() {                          // a Bulbasaur past its evolution level, cared for, awake
  pet.setGameMode(0); pet.dbgHatchAs(1, false); pet.ceremony = 0; pet.sleeping = false; pet.careMistakes = 0;
  pet.ageMinutes = (uint32_t)(DEX_TBL[1].evolveLevel + 5) * MINUTES_PER_LEVEL;
  pet.fullness = pet.joy = pet.energy = pet.hygiene = 100;
  while (pet.hasLearnOffer()) pet.declineLearn();
}
static void again(uint32_t add) { NOW += add; emuSetMillis(NOW); loop(); }
static void answer(bool yes) { int a, b, c, d; uiConfirmRects(&a, &b, &c, &d); onTap(233, yes ? (a + b) / 2 : (c + d) / 2); }
int main() {
  setup(); emuSetMillis(NOW); loop(); evoAskAt = 0;
  ready(); pet.evoAsk = 0; again(100);
  ck(pet.speciesId != 1 && choiceKind == 0, "automatic: it evolves by itself, with no question");
  again(6000);                                   // the evolution animation is over
  ready(); pet.evoAsk = 1; evoAskAt = 0; again(100);
  ck(pet.speciesId == 1 && choiceKind == 4, "ask me: it waits and the question is up");
  again(100); ck(pet.speciesId == 1, "and it keeps waiting");
  answer(false); ck(choiceKind == 0 && pet.speciesId == 1, "keep: the question goes and nothing changes");
  ck(evoAskAt > NOW + 1700000UL && evoAskAt <= NOW + 1800000UL, "and it will ask again in about half an hour");
  again(60000); pet.fullness = pet.joy = pet.energy = pet.hygiene = 100; again(100); ck(choiceKind == 0, "it does not ask again at once");
  evoAskAt = NOW; again(100); ck(choiceKind == 4, "but it does when that time comes");
  answer(true); ck(choiceKind == 0 && pet.speciesId != 1, "evolve: it changes");
  again(6000);
  ready(); pet.evoAsk = 1; evoAskAt = 0; again(100); ck(choiceKind == 4, "(again, a second creature)");
  again(21000); ck(choiceKind == 0 && pet.speciesId == 1, "unanswered, the question times out and nothing changes");
  pet.evoAsk = 0; pet.fullness = pet.joy = pet.energy = pet.hygiene = 100; again(100); ck(pet.speciesId != 1, "switching to automatic lets it go through");
  // the settings row and its saving
  pet.evoAsk = 0; openClock(); settingsPage = 7; render(); onTap(233, 295);
  ck(pet.evoAsk == 1, "the row on the mode page switches it on");
  { Preferences p; p.begin("tamapoke", true); ck(p.getUChar("evq", 9) == 1, "and it is saved under evq"); p.end(); }
  onTap(233, 295); ck(pet.evoAsk == 0, "and off again"); clockOpen = false;
  printf(bad ? "%d FAILED\n" : "ALL PASSED\n", bad);
  return bad ? 1 : 0;
}
