// A move waiting for an answer survives a restart; answered ones do not come back.
#include "Arduino.h"
#include "Preferences.h"
#include "pet.h"
#include "moves.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
uint32_t g_seed = 5; FakeSerial Serial; FakeESP ESP; FakeWire Wire;
void sfxPlay(uint8_t){}
uint32_t millis() { return 0; }
void FakeESP::restart() { exit(0); }
int FakeSerial::available() { return 0; }
String FakeSerial::readStringUntil(char) { return String(""); }
static int bad = 0;
static void ck(bool ok, const char *m) { printf("%s  %s\n", ok ? "PASS" : "FAIL", m); if (!ok) bad++; }
static void grown(Pet &p) {                    // the animal of the report: level 44, four moves known
  p.dbgHatchAs(155, false); p.ceremony = 0; p.lvlBonus = 0;
  uint8_t mv[4] = { 28, 2, 1, 67 }; memcpy(p.moves, mv, 4);
  p.lastLearnLevel = 1; p.learnQCount = 0; memset(p.learnQueue, 0, sizeof(p.learnQueue));
  p.ageMinutes = 59UL * MINUTES_PER_LEVEL; p.checkLearnGates();
}
int main() {
  Pet a; a.begin(); grown(a); a.saveAlarm();
  ck(a.learnQCount >= 2 && a.lastLearnLevel == a.level(), "two moves wait, and their levels count as handled");
  uint8_t first = a.learnQueue[0], second = a.learnQueue[1];
  { Pet b; b.begin(); ck(b.learnQCount == a.learnQCount && b.learnQueue[0] == first && b.learnQueue[1] == second, "after a restart both are still asked, in order");
    b.declineLearn(); }
  { Pet c; c.begin(); ck(c.learnQCount == a.learnQCount - 1 && c.learnOffer() == second, "the declined one does not come back");
    c.acceptLearn(0); }
  { Pet d; d.begin(); ck(d.learnQCount == a.learnQCount - 2 && d.moves[0] == second, "the accepted one is learnt and the rest still wait"); }
  { Preferences p; p.begin("tamapoke", false); uint8_t q[8] = { 255, 0, first, 0, 0, 0, 0, 0 }; p.putBytes("mvq", q, 8); p.end();
    Pet e; e.begin(); ck(e.learnQCount >= 1 && e.learnOffer() == first, "junk is skipped"); }
  { Preferences p; p.begin("tamapoke", false); p.remove("mvq"); p.end();
    Pet f; f.begin(); ck(!f.hasLearnOffer(), "a save from before this loads with nothing pending"); }
  { Pet g; g.begin(); grown(g); g.saveAlarm(); g.dbgHatchAs(1, false); while (g.hasLearnOffer()) g.declineLearn(); g.saveAlarm();
    Pet h; h.begin(); ck(!h.hasLearnOffer(), "a new animal does not inherit the question"); }
  printf(bad ? "%d FAILED\n" : "ok\n", bad); return bad ? 1 : 0;
}
