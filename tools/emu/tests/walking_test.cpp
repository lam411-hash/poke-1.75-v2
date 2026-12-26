// Settings > Walking: the gym and tall grass step presets, the badge-a-week switch,
// and the items found while walking -- on the real Pet, and through a backup taken
// before any of it existed.
#include "Arduino.h"
#include "Preferences.h"
#include "pet.h"
#include "wild.h"
#include "party.h"
#include "save.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
uint32_t g_seed=57; FakeSerial Serial; FakeESP ESP; FakeWire Wire;
volatile int g_touchX=0,g_touchY=0; volatile bool g_touchDown=false; bool wasPressed=false;
static uint32_t g_ms=0;
uint32_t millis(){return g_ms;} void FakeESP::restart(){exit(0);}
int FakeSerial::available(){return 0;} String FakeSerial::readStringUntil(char){return String("");}
void sfxPlay(uint8_t){}
static int bad=0;
static void ck(bool ok,const char*w){printf("%s  %s\n",ok?"PASS":"FAIL",w); if(!ok)bad++;}

static const uint32_t DAY = 86400;
static const uint32_t D0 = 20000 * DAY + 12 * 3600;
static void fresh(Pet &p){
  p.begin();
  p.dbgHatchAs(1,false);
  p.lastSeenEpoch = D0;
  p.badges = p.badgesHard = 0;
  for (int r = 0; r < GYM_REGIONS - 1; r++) p.badgesX[r] = p.badgesHardX[r] = 0;
  p.region = 0;
  p.gymSteps = 0; p.gymLastWinDay = 0;
  p.gymPreset = p.grassPreset = STEPS_NORMAL; p.gymWeekOn = true;
  p.wildCharges = 0; p.wildStepBank = 0; p.wildFreeDay = 0; p.wildEarned = false;
  p.findStepBank = 0; p.findDay = 0; p.findsToday = 0; p.findNew = 0;
  p.stepDay = 0; p.stepCount = 0;
}

int main(){
  // --- the presets divide the steps; NONE needs none
  {
    ck(Pet::presetSteps(10000, STEPS_NORMAL) == 10000 && Pet::presetSteps(10000, STEPS_HALF) == 5000 &&
       Pet::presetSteps(10000, STEPS_QUARTER) == 2500 && Pet::presetSteps(10000, STEPS_NONE) == 0, "normal, half, quarter, none");
    ck(Pet::presetSteps(10000, 200) == 0, "a preset past the list counts as none, never as a huge shift");
  }

  // --- the gym road follows its preset, everywhere it is asked
  {
    Pet p; fresh(p);
    ck(p.gymStepsNeed(0) == 10000 && p.gymStepsNeed(7) == 24000, "normal: exactly as before");
    p.gymPreset = STEPS_HALF;
    ck(p.gymStepsNeed(0) == 5000 && p.gymStepsNeed(7) == 12000, "half: Brock 5 000, Giovanni 12 000");
    p.addSteps(4999);
    ck(!p.gymWalked() && !p.gymChallengeReady(), "half: 4 999 steps, not yet");
    p.addSteps(1);
    ck(p.gymWalked() && p.gymChallengeReady() && p.gymStepsOk(0, 0, false), "half: 5 000 steps and Brock is ready");
    p.addSteps(20000);
    ck(p.gymSteps == 5000, "the road still stops at its leader, at the new distance");
    p.gymPreset = STEPS_QUARTER;
    ck(p.gymStepsNeed(0) == 2500 && p.gymChallengeReady(), "quarter: a road already walked stays walked");
  }
  {
    Pet p; fresh(p);
    p.gymPreset = STEPS_NONE;
    ck(p.gymStepsNeed(0) == 0 && p.gymWalked() && p.gymChallengeReady() && p.gymStepsOk(0, 0, false), "none: Brock is ready without a step");
    p.addSteps(3000);
    ck(p.gymSteps == 0, "none: nothing banks on a road that needs nothing");
    p.winBadge(0, 0, false);
    ck(p.gymWaitDays() == GYM_WEEK_DAYS && !p.gymChallengeReady() && !p.gymStepsOk(0, 1, false),
       "none still waits the week while the switch is on");
    p.gymPreset = STEPS_NORMAL;
    ck(!p.gymWalked(), "and back to normal the walk is owed again");
  }

  // --- the badge-a-week switch
  {
    Pet p; fresh(p);
    p.addSteps(10000);
    p.winBadge(0, 0, false);
    p.addSteps(12000);
    ck(p.gymWalked() && p.gymWaitDays() == GYM_WEEK_DAYS && !p.gymChallengeReady(), "on: Misty walked, the week still running");
    p.gymWeekOn = false;
    ck(p.gymWaitDays() == 0 && p.gymChallengeReady() && p.gymStepsOk(0, 1, false), "off: Misty is ready now");
    p.gymWeekOn = true;
    ck(p.gymWaitDays() == GYM_WEEK_DAYS, "on again: the week since the last badge counts again");
  }

  // --- the tall grass follows its preset
  {
    Pet p; fresh(p);
    p.wildSpend();                                  // the free one
    p.grassPreset = STEPS_HALF;
    ck(p.wildStepsPer() == 250 && p.wildStepsLeft() == 250, "half: one every 250 steps");
    p.addSteps(249);
    ck(p.wildCharges == 0 && !p.wildAvailable(), "249 steps: not yet");
    p.addSteps(1);
    ck(p.wildCharges == 1 && p.wildEarned, "250 steps earn one, and it is announced");
    p.grassPreset = STEPS_QUARTER;
    p.addSteps(500);
    ck(p.wildCharges == 3, "quarter: 125 each, and still at most 3 from steps");
    p.wildCharges = 0;
    p.wildStepBank = 400;                           // banked under normal, then switched down
    ck(p.wildStepsLeft() == 0, "a bank already past the new distance says 0 left, not a wrap-around");
    p.addSteps(1);
    ck(p.wildCharges >= 1 && p.wildStepBank < 125, "and the next step pays it out");
  }
  {
    Pet p; fresh(p);
    p.wildSpend();
    p.grassPreset = STEPS_NONE;
    ck(p.wildUnlimited() && p.wildAvailable() && p.wildCount() == 0, "none: open with nothing banked");
    for (int i = 0; i < 20; i++) p.wildSpend();
    ck(p.wildAvailable() && p.wildCharges == 0, "none: twenty encounters use nothing");
    p.wildCharges = 2;
    p.wildSpend();
    ck(p.wildCharges == 2, "...not even charges saved up from before");
    p.addSteps(5000);
    ck(p.wildStepBank == 0 && p.wildCharges == 2, "none: steps bank nothing for the grass");
    p.grassPreset = STEPS_NORMAL;
    p.wildCharges = 0; p.wildFreeDay = p.lastSeenEpoch / DAY + 1;
    ck(!p.wildAvailable() && !p.wildSpend(), "back to normal: no charges means no encounter");
  }

  // --- the finds: every 500 steps, ten a day
  {
    Pet p; fresh(p);
    uint32_t c0 = p.coins;
    p.addSteps(499);
    ck(p.findsToday == 0 && !p.findNew, "499 steps: nothing found yet");
    p.addSteps(1);
    ck(p.findsToday == 1 && p.findNew == 1 && p.findKind != FIND_NONE, "500 steps: one find, waiting to be told");
    p.addSteps(20000);
    ck(p.findsToday == FINDS_PER_DAY, "ten a day at most");
    ck(p.findStepBank < FIND_STEPS, "and the bank never grows past one find");
    ck(p.coins >= c0, "finding never costs anything");
    p.lastSeenEpoch = D0 + DAY;
    ck(p.findsTodayCount() == 0, "a new day shows none found yet");
    p.addSteps(500);
    ck(p.findsToday == 1 && p.findDay == D0 / DAY + 1, "and walking finds again");
  }
  {
    // every branch, from its roll
    ck(Pet::findKindForRoll(0) == FIND_COINS && Pet::findKindForRoll(24) == FIND_COINS, "rolls 0-24: coins");
    ck(Pet::findKindForRoll(25) == FIND_FOOD && Pet::findKindForRoll(39) == FIND_FOOD, "25-39: food (15%)");
    ck(Pet::findKindForRoll(40) == FIND_BALL && Pet::findKindForRoll(64) == FIND_BALL, "40-64: a Poke Ball (25%)");
    ck(Pet::findKindForRoll(65) == FIND_GREAT && Pet::findKindForRoll(77) == FIND_GREAT, "65-77: a Great Ball (13%)");
    ck(Pet::findKindForRoll(78) == FIND_ULTRA && Pet::findKindForRoll(83) == FIND_ULTRA, "78-83: an Ultra Ball (6%)");
    ck(Pet::findKindForRoll(84) == FIND_MASTER && Pet::findKindForRoll(83) != FIND_MASTER && Pet::findKindForRoll(85) != FIND_MASTER, "84: a Master Ball (1%)");
    ck(Pet::findKindForRoll(85) == FIND_SOAP && Pet::findKindForRoll(92) == FIND_SOAP, "85-92: soap (8%)");
    ck(Pet::findKindForRoll(93) == FIND_SEED && Pet::findKindForRoll(99) == FIND_SEED, "93-99: a seed (7%)");
    { int n[FIND_KINDS] = {0}; for (int r = 0; r < 100; r++) n[Pet::findKindForRoll((uint8_t)r)]++;
      ck(n[FIND_COINS] == 25 && n[FIND_FOOD] == 15 && n[FIND_BALL] == 25 && n[FIND_GREAT] == 13 && n[FIND_ULTRA] == 6 &&
         n[FIND_MASTER] == 1 && n[FIND_SOAP] == 8 && n[FIND_SEED] == 7, "the whole table: 25/15/25/13/6/1/8/7"); }
    Pet p; fresh(p);
    for (auto &f : p.foodCount) f = 0;
    p.wildBalls[0] = p.wildBalls[1] = 0; p.soapCount = 0; p.seedCount = 0;
    uint32_t c0 = p.coins;
    p.walkFind(30, 1);  ck(p.findKind == FIND_FOOD && p.findWhat == 1 && p.foodCount[1] == 1, "food goes in the bag");
    p.walkFind(30, FOOD_SHOP_COUNT + 2); ck(p.findWhat == 2 && p.findWhat < FOOD_SHOP_COUNT, "only foods the shop sells");
    p.walkFind(60, 0);  ck(p.wildBalls[0] == 1, "a Poke Ball");
    p.walkFind(70, 0);  ck(p.wildBalls[1] == 1, "a Great Ball");
    p.walkFind(85, 0);  ck(p.soapCount == 1, "a soap");
    p.walkFind(95, 0);  ck(p.seedCount == 1, "a seed");
    p.wildBalls[2] = p.wildBalls[3] = 0;
    p.walkFind(80, 0);  ck(p.wildBalls[2] == 1 && p.findKind == FIND_ULTRA, "an Ultra Ball");
    p.walkFind(84, 0);  ck(p.wildBalls[3] == 1 && p.findKind == FIND_MASTER, "a Master Ball");
    ck(!p.buyBall(WILD_BALL_MASTER) && p.wildBalls[3] == 1, "a Master Ball cannot be bought, whatever the coins");
    p.walkFind(10, 7);  ck(p.findKind == FIND_COINS && p.findWhat == 10 && p.coins == c0 + 10, "coins, 3 to 10");
    p.wildBalls[0] = BALL_STACK_MAX;
    uint32_t c1 = p.coins;
    p.walkFind(60, 0);  ck(p.wildBalls[0] == BALL_STACK_MAX && p.findKind == FIND_COINS && p.coins > c1, "a full stack becomes coins");
  }

  // --- everything survives a save and a power cut
  {
    Pet p; fresh(p);
    p.gymPreset = STEPS_QUARTER; p.grassPreset = STEPS_NONE; p.gymWeekOn = false;
    p.addSteps(1720);
    p.saveNow();
    Pet q; q.begin(); q.lastSeenEpoch = D0;
    ck(q.gymPreset == STEPS_QUARTER && q.grassPreset == STEPS_NONE && !q.gymWeekOn, "the settings come back");
    ck(q.findsToday == 3 && q.findStepBank == 220 && q.findDay == D0 / DAY, "and the day's finds and the bank");
    p.addSteps(300);                                // 2020: the 4th find, then an unplug
    p.saveSteps();
  }

  // --- a backup from before this existed: restores, and plays exactly as it did
  {
    Pet p; fresh(p);
    p.gymPreset = STEPS_HALF; p.grassPreset = STEPS_QUARTER; p.gymWeekOn = false;
    p.coins = 1234;
    p.saveNow();
    std::vector<uint8_t> buf(saveExportSize());
    size_t n = saveExport(buf.data(), buf.size());
    ck(n > 0, "a backup is taken");
    // strip the new keys back out, as an older firmware would have written it
    std::vector<uint8_t> old(buf.begin(), buf.begin() + SAVE_HDR);
    size_t at = SAVE_HDR; uint16_t kept = 0; bool hadNew = false;
    while (at + 4 <= n - 2) {
      uint8_t kl = buf[at];
      size_t vat = at + 1 + kl;
      uint16_t vl = (uint16_t)buf[vat + 1] | ((uint16_t)buf[vat + 2] << 8);
      std::string key((const char *)&buf[at + 1], kl);
      size_t next = vat + 3 + vl;
      bool isNew = key == "gymP" || key == "wldP" || key == "gymWk" || key == "fndB" || key == "fndD" || key == "fndN";
      hadNew |= isNew;
      if (!isNew) { old.insert(old.end(), buf.begin() + at, buf.begin() + next); kept++; }
      at = next;
    }
    ck(hadNew, "a new backup carries the walking settings");
    old[5] = (uint8_t)(kept & 0xFF); old[6] = (uint8_t)(kept >> 8);
    uint16_t c = 0xFFFF;                            // the same CRC-16 as save.cpp
    for (size_t i = 0; i < old.size(); i++) {
      c ^= (uint16_t)old[i] << 8;
      for (int b = 0; b < 8; b++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
    }
    old.push_back((uint8_t)(c & 0xFF)); old.push_back((uint8_t)(c >> 8));
    ck(saveImport(old.data(), old.size()), "an old backup restores");
    Pet q; q.begin();
    ck(q.coins == 1234, "with what it held");
    ck(q.gymPreset == STEPS_NORMAL && q.grassPreset == STEPS_NORMAL && q.gymWeekOn, "and the walking settings at normal, as before");
    ck(saveImport(buf.data(), n), "the new backup restores too");
    Pet r; r.begin();
    ck(r.gymPreset == STEPS_HALF && r.grassPreset == STEPS_QUARTER && !r.gymWeekOn && r.coins == 1234, "with its walking settings");
  }

  // a save from before the Master Ball: "wbal" is 3 bytes, and loads into the front
  {
    Pet p; fresh(p);
    p.wildBalls[0] = 7; p.wildBalls[1] = 4; p.wildBalls[2] = 2; p.wildBalls[3] = 5;
    p.saveNow();
    { Preferences pr; pr.begin("tamapoke", false); uint8_t three[3] = { 7, 4, 2 }; pr.putBytes("wbal", three, 3); pr.end(); }
    Pet q; q.begin();
    ck(q.wildBalls[0] == 7 && q.wildBalls[1] == 4 && q.wildBalls[2] == 2 && q.wildBalls[3] == 0, "an old 3-ball save keeps its balls, with no Master Ball");
    q.wildBalls[3] = 1; q.saveNow();
    Pet r; r.begin();
    ck(r.wildBalls[3] == 1 && r.wildBalls[0] == 7, "and a Master Ball is saved and comes back");
  }
  printf(bad ? "walking test FAILED (%d)\n" : "walking test passed\n", bad);
  return bad ? 1 : 0;
}
