#include "Arduino.h"
#include "Preferences.h"
#include "pet.h"
#include "party.h"
#include "save.h"
#include <cstdio>
#include <set>
#include <string>
uint32_t g_seed=7; FakeSerial Serial; FakeESP ESP; FakeWire Wire;
volatile int g_touchX=0,g_touchY=0; volatile bool g_touchDown=false; bool wasPressed=false;
uint32_t millis(){return 0;} void FakeESP::restart(){exit(0);}
int FakeSerial::available(){return 0;} String FakeSerial::readStringUntil(char){return String("");}
void sfxPlay(uint8_t){}
static int bad=0;
static void ck(bool ok,const char*w){printf("%s  %s\n",ok?"PASS":"FAIL",w); if(!ok)bad++;}

static const uint32_t DAY0 = 20795UL * 86400;
static uint32_t at(int day, int h, int m = 0) { return DAY0 + day * 86400UL + h * 3600UL + m * 60UL; }

int main() {
  Pet pet; pet.begin();
  pet.dbgHatchAs(1, false);                       // BULBASAUR: two evolutions
  pet.setClock(at(0, 10));
  pet.setGameMode(1); pet.setDailyCycle(1);        // the original rhythm; a new game now starts on 3 days
  ck(!pet.dailyStep() && pet.speciesId == 1, "turning it on keeps today's companion");
  ck(!pet.canFarewellNow() && !pet.canRunawayNow(), "no farewell button and no running away");
  pet.setClock(at(0, 13, 59)); pet.dailyStep();
  ck(!pet.canEvolveNow(), "not before 14:00");
  pet.setClock(at(0, 14)); pet.dailyStep(); pet.fullness = 0;
  ck(pet.canEvolveNow(), "at 14:00 it can, however it was looked after");
  ck(pet.level() >= 19, "and it has levelled up with the day");
  pet.evolve();
  ck(pet.speciesId == 2 && !pet.canEvolveNow(), "once");
  pet.setClock(at(0, 20)); pet.dailyStep();
  ck(pet.canEvolveNow(), "again at 20:00");
  pet.evolve();
  ck(pet.speciesId == 3, "to its last form");
  pet.setClock(at(1, 7, 59));
  ck(!pet.dailyStep() && pet.speciesId == 3, "it stays the night");
  pet.setClock(at(1, 8));
  ck(pet.dailyStep(), "at 8:00 the next one comes");
  ck(pet.endedKind == CER_FAREWELL && pet.endedToBox && pet.endedMon.dex == 3 && pet.endedMon.level >= 72,
     "and this one is on its way to the box");
  ck(pet.isEgg() && pet.dailyEvos == 0, "the new one is an egg for now, so it can be seen");
  ck(!pet.dailyStep(), "nothing more until the box has taken it");
  pet.endedKind = CER_NONE; pet.endedToBox = false;
  ck(eggHatchMin(true) == 10 && eggHatchMin(false) == 3, "an egg waits 10 minutes in One a day and 3 in Classic");
  pet.update(9 * 60000UL);
  ck(pet.isEgg(), "still an egg after 9 minutes");
  pet.update(10 * 60000UL);
  ck(!pet.isEgg() && pet.level() < 5 && pet.dailyEvos == 0, "it hatches by itself at 10 minutes");

  // the ball is off while the egg waits: the minutes are counted when it comes back
  pet.setClock(at(2, 8));
  ck(pet.dailyStep() && pet.isEgg(), "the next morning brings an egg again");
  pet.endedKind = CER_NONE; pet.endedToBox = false;
  pet.dbgSetSeen(at(2, 8));
  pet.syncClock(at(2, 8, 9));
  ck(pet.isEgg(), "off for 9 minutes: still an egg");
  pet.syncClock(at(2, 8, 12));
  ck(!pet.isEgg(), "off for 12 minutes: it hatched while away");

  // three taps open it at once
  pet.setClock(at(3, 8));
  ck(pet.dailyStep() && pet.isEgg(), "and another egg on day three");
  pet.endedKind = CER_NONE; pet.endedToBox = false;
  pet.eggTap(); pet.eggTap();
  ck(pet.isEgg(), "two taps are not enough");
  pet.eggTap();
  ck(!pet.isEgg(), "the third tap hatches it");

  pet.dbgHatchAs(4, false);                       // nothing tapped, and the ball off for five days
  pet.setClock(at(6, 15));
  ck(pet.dailyStep() && pet.endedMon.dex == 6, "evolutions not tapped happen before it leaves");
  pet.endedKind = CER_NONE;
  ck(!pet.dailyStep(), "missed days bring only one");
  pet.update(20 * 60000UL);                       // the morning egg hatches by itself
  ck(!pet.isEgg() && (pet.canEvolveNow() || DEX_TBL[pet.speciesId].evolvesTo == 0), "and once hatched it can evolve right away that afternoon");

  const int16_t now6 = pet.speciesId;
  pet.setClock(at(2, 12));
  ck(!pet.dailyStep() && pet.speciesId == now6, "a clock set back changes nothing");

  pet.renameTrainer("DAY");
  Pet p2; p2.begin();
  ck(p2.daily() && p2.dailyDay == pet.dailyDay && p2.lvlBonus == pet.lvlBonus, "the mode and the day are saved");

  pet.setGameMode(0);
  const uint16_t lv = pet.level();
  pet.setClock(at(20, 9));
  ck(!pet.dailyStep() && pet.level() == lv, "classic mode does none of it and keeps the level");

  // ---- the cycle: a new Pokemon every 1, 2 or 3 days ----
  ck(dailyEvosDue(5 * 3600UL, 1) == 0 && dailyEvosDue(6 * 3600UL, 1) == 1 && dailyEvosDue(12 * 3600UL, 1) == 2,
     "one day: evolutions at 14:00 and 20:00 as ever");
  const uint32_t H = 3600UL, D1 = 86400UL;   // seconds since 8:00 on day one
  ck(dailyEvosDue(12 * H - 1, 2) == 0 && dailyEvosDue(12 * H, 2) == 1 && dailyEvosDue(D1 + 4 * H - 1, 2) == 1 &&
     dailyEvosDue(D1 + 4 * H, 2) == 2, "two days: 20:00 on day one, 12:00 on day two");
  ck(dailyEvosDue(D1 - 1, 3) == 0 && dailyEvosDue(D1, 3) == 1 && dailyEvosDue(2 * D1 - 1, 3) == 1 &&
     dailyEvosDue(2 * D1, 3) == 2, "three days: 8:00 on day two and 8:00 on day three");
  ck(dailyLevelFloor(dailyCycleSecs(1) - 1, 1) == dailyLevelFloor(dailyCycleSecs(2) - 1, 2) &&
     dailyLevelFloor(dailyCycleSecs(2) - 1, 2) == dailyLevelFloor(dailyCycleSecs(3) - 1, 3), "every cycle ends at the same level");
  ck(dailyLevelFloor(86400UL, 2) < dailyLevelFloor(86400UL, 1), "a longer cycle grows slower by the clock");
  // the report: a creature that starts late in a 1-day cycle (17 h in) is level 51 and already owes an evolution,
  // which is what the default of 3 days avoids -- there nothing is owed and the level stays low the whole first day
  ck(dailyLevelFloor(17 * 3600UL, 1) > 50 && dailyEvosDue(17 * 3600UL, 1) >= 1, "1 day: 17 hours in it is level 50+ and owes an evolution");
  ck(dailyLevelFloor(86399UL, 3) < 26 && dailyEvosDue(86399UL, 3) == 0, "3 days: the whole first day it is small and owes nothing");
  ck(dailyCycleClamp(0) == 1 && dailyCycleClamp(9) == 3 && dailyCycleClamp(2) == 2, "the cycle is clamped to 1..3");

  { Preferences wipe; wipe.begin("tamapoke", false); wipe.clear(); wipe.end(); }   // a brand new game, to see its default
  Pet c; c.begin();
  c.setGameMode(0); c.dbgHatchAs(1, false); c.ceremony = CER_NONE; c.endedKind = CER_NONE;
  c.setClock(at(30, 10));
  c.setGameMode(1);
  ck(c.dailyCycle == DAILY_CYCLE_DEFAULT && DAILY_CYCLE_DEFAULT == 3, "three days is the default for a new game");
  c.setDailyCycle(9); ck(c.dailyCycle == 3, "nine becomes three");
  c.setDailyCycle(0); ck(c.dailyCycle == 1, "zero becomes one");
  c.setDailyCycle(2);
  ck(c.dailyCycle == 2 && !c.dailyStep() && c.speciesId == 1, "two days: changing it never sends the one at home away");
  c.setClock(at(30, 19, 59)); c.dailyStep(); ck(!c.canEvolveNow(), "two days: not before 20:00");
  c.setClock(at(30, 20)); c.dailyStep(); c.fullness = 0;
  ck(c.canEvolveNow(), "two days: the first evolution at 20:00 on day one");
  c.evolve();
  ck(c.speciesId == 2, "evolved once");
  c.setClock(at(31, 7, 59)); ck(!c.dailyStep() && c.speciesId == 2, "it stays through the first night");
  c.setClock(at(31, 8)); ck(!c.dailyStep() && c.speciesId == 2, "and the 8:00 of day two is not a new Pokemon");
  c.setClock(at(31, 11, 59)); c.dailyStep(); ck(!c.canEvolveNow(), "day two: not before 12:00");
  c.setClock(at(31, 12)); c.dailyStep();
  ck(c.canEvolveNow(), "day two: the second evolution at 12:00");
  c.evolve();
  ck(c.speciesId == 3 && !c.canEvolveNow(), "its last form");
  c.setClock(at(31, 23)); ck(!c.dailyStep() && c.speciesId == 3, "the evening of day two changes nothing");
  c.setClock(at(32, 7, 59)); ck(!c.dailyStep() && c.speciesId == 3, "it stays the second night too");
  c.setClock(at(32, 8));
  ck(c.dailyStep() && c.endedKind == CER_FAREWELL && c.endedMon.dex == 3 && c.endedMon.level >= 72 && c.isEgg(),
     "two days: the next Pokemon only comes at the 8:00 after day two, with the level of a full cycle");

  // three days, with the ball off for a week: still only one new Pokemon
  Pet t; t.begin();
  t.setGameMode(0); t.dbgHatchAs(4, false); t.ceremony = CER_NONE; t.endedKind = CER_NONE;
  t.setClock(at(50, 9)); t.setGameMode(1); t.setDailyCycle(3);
  t.setClock(at(52, 15)); t.dailyStep();
  ck(!t.isEgg() && t.speciesId >= 4, "three days: day three is still the same one");
  t.setClock(at(53, 7, 59)); ck(!t.dailyStep(), "and it stays until 8:00 after day three");
  t.setClock(at(60, 12));
  ck(t.dailyStep() && t.isEgg(), "a week away brings exactly one new Pokemon");
  t.endedKind = CER_NONE; t.ceremony = CER_NONE;
  ck(!t.dailyStep(), "and no second");

  t.saveNow();
  Pet t2; t2.begin();
  ck(t2.dailyCycle == 3, "the cycle length is saved");
  static uint8_t sbuf[8192];
  const size_t sn = saveExport(sbuf, sizeof(sbuf));
  t.setDailyCycle(1); t.saveNow();
  ck(saveImport(sbuf, sn), "a backup restores");
  Pet t3; t3.begin();
  ck(t3.dailyCycle == 3, "and carries the cycle length");

  printf("%s\n", bad ? "FAILURES" : "all good");
  return bad ? 1 : 0;
}
