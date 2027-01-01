// The date set by hand: Settings, the time page, the date pill.
#include "Arduino.h"
#include "Arduino_GFX_Library.h"
#include "Preferences.h"
#include "pet.h"
#include "clockdate.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>
uint32_t g_seed = 12; FakeSerial Serial; FakeESP ESP; FakeWire Wire;
volatile int g_touchX = 0, g_touchY = 0; volatile bool g_touchDown = false;
void FakeESP::restart() { exit(0); }
int FakeSerial::available() { return 0; }
String FakeSerial::readStringUntil(char) { return String(""); }
void setup(); void render(); void clockTap(int16_t, int16_t); void openClock();
extern Pet pet; extern Arduino_Canvas *gfx; extern int clockY, clockMo, clockD, clockH; extern bool clockOpen, clockDateMode; extern uint8_t gClock24;
static int bad = 0;
static void ck(bool ok, const char *w) { printf("%s  %s\n", ok ? "PASS" : "FAIL", w); if (!ok) bad++; }
static void shot(const char *n) {
  const char *d = getenv("CLOCK_SHOTS"); if (!d) return;
  std::vector<uint8_t> b(466 * 466 * 3); const uint16_t *f = gfx->getFramebuffer();
  for (int i = 0; i < 466 * 466; i++) { b[i*3] = (f[i] >> 11) << 3; b[i*3+1] = ((f[i] >> 5) & 63) << 2; b[i*3+2] = (f[i] & 31) << 3; }
  std::ofstream o(std::string(d) + "/" + n, std::ios::binary); o << "P6\n466 466\n255\n"; o.write((char *)b.data(), b.size());
}
static uint32_t dayNow() { return pet.lastSeenEpoch / 86400; }
int main() {
  bool inv = true;
  for (uint32_t d = daysFromCivil(DATE_YEAR_MIN, 1, 1); d <= daysFromCivil(DATE_YEAR_MAX, 12, 31); d++) { int y, m, dd; Pet::civilDate(d, y, m, dd); if (daysFromCivil(y, m, dd) != d) inv = false; }
  ck(inv, "every day from 2025 to 2099 goes there and back");
  { int y = 2028, m = 1, d = 31; dateStep(y, m, d, 1, 1); ck(m == 2 && d == 29, "31 January, month +: 29 February in a leap year");
    dateStep(y, m, d, 2, 1); ck(y == 2029 && d == 28, "and 28 February the year after");
    d = 1; dateStep(y, m, d, 0, -1); ck(d == 28 && m == 2, "the day wraps inside its month");
    y = DATE_YEAR_MAX; dateStep(y, m, d, 2, 1); ck(y == DATE_YEAR_MIN, "and the year inside its range"); }
  setup(); pet.setGameMode(0); pet.chooseStarter(1); pet.dbgHatchAs(1, false); pet.ceremony = 0; while (pet.hasLearnOffer()) pet.declineLearn();
  const uint32_t d0 = daysFromCivil(2026, 12, 24);
  extern void rtcSetEpoch(uint32_t); rtcSetEpoch(d0 * 86400 + 9 * 3600); pet.setClock(d0 * 86400 + 9 * 3600);
  openClock(); render(); shot("time.ppm");
  ck(!clockDateMode && clockD == 24 && clockMo == 12 && clockY == 2026, "the page opens on the time, knowing today");
  const uint8_t was = gClock24; clockTap(130, 300); ck(gClock24 != was && !clockDateMode, "the left pill is still 12/24 h"); clockTap(130, 300);
  clockTap(330, 300); render(); shot("date.ppm"); ck(clockDateMode && gClock24 == was, "the right pill shows the date");
  const int h = clockH; clockTap(378, 220); clockTap(262, 220); clockTap(90, 220);
  ck(clockY == 2027 && clockMo == 1 && clockD == 23 && clockH == h, "year +, month + (December to January) and day - change the date, not the hour");
  ck(dayNow() == d0, "nothing is applied before OK");
  clockTap(233, 380); ck(!clockOpen && dayNow() == daysFromCivil(2027, 1, 23) && pet.lastSeenEpoch % 86400 / 3600 == 9, "OK sets the new date and keeps the hour");
  openClock(); clockTap(200, 220); clockTap(233, 380); ck(dayNow() == daysFromCivil(2027, 1, 23) && pet.lastSeenEpoch % 86400 / 3600 == 10, "the time alone leaves the date as it was");
  // back from a wrong date in the future: the animal is as it was
  const uint32_t age = pet.ageMinutes; const int full = pet.fullness, joy = pet.joy;
  pet.stepDay = dayNow(); pet.stepHistDay = dayNow();
  const uint32_t e0 = pet.lastSeenEpoch;
  pet.setGameMode(1); pet.dailyDay = (e0 - 8 * 3600) / 86400; pet.streak = 5; pet.lastCareDay = dayNow();
  pet.jobKind = 1; pet.jobUntil = e0 + 1800; pet.plantEpoch = e0 - 600; pet.wishKind = 1; pet.wishUntil = e0 + 900; pet.megaDex = pet.speciesId; pet.megaUntil = e0 + 300;
  const uint32_t steps = pet.stepsToday();
  openClock(); clockTap(330, 300); clockTap(322, 220); clockTap(233, 380);
  ck(dayNow() == daysFromCivil(2026, 1, 23), "a year back");
  ck(pet.ageMinutes == age && pet.fullness == full && pet.joy == joy, "changing the date does not age it, nor make it hungry");
  ck(pet.stepDay <= dayNow() && pet.stepHistDay <= dayNow(), "and the steps are not left waiting in the future");
  ck(pet.atWork() && pet.jobUntil == pet.lastSeenEpoch + 1800, "one at work comes home when it was going to, not in a year");
  ck(pet.gardenPercent() < 100 && pet.plantEpoch == pet.lastSeenEpoch - 600 && pet.hasWish(), "the garden and the wish wait just as long");
  ck(pet.megaActive() && pet.megaLeft() == 300, "a Mega keeps the time it had left");
  ck(pet.stepsToday() == steps && pet.lastCareDay == dayNow() && pet.streak == 5, "today's steps and the streak are kept");
  ck(pet.daily(), "it is a companion of a few days"); pet.jobKind = 0;
  openClock(); clockTap(330, 300); for (int i = 0; i < 3; i++) clockTap(378, 220); clockTap(233, 380); pet.dailyStep();
  ck(dayNow() == daysFromCivil(2029, 1, 23) && !pet.isEgg() && !pet.ceremony && pet.speciesId == 1, "three years on: a companion of a few days does not leave");
  openClock(); clockTap(330, 300); for (int i = 0; i < 3; i++) clockTap(322, 220); clockTap(233, 380);
  openClock(); clockTap(330, 300); clockTap(90, 220); clockOpen = false; openClock(); clockTap(233, 380);
  ck(dayNow() == daysFromCivil(2026, 1, 23), "a date edited and cancelled is forgotten");
  printf(bad ? "%d FAILED\n" : "ALL PASSED\n", bad);
  return bad ? 1 : 0;
}
