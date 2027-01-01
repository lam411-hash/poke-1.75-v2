// The Default background (every species has a place), the region switches and
// the room check of IMPORT.
#include "Arduino.h"
#include "Preferences.h"
#include "pet.h"
#include "save.h"
#include "habitats.h"
#include "sdmon.h"
#include <cstdio>
#include <vector>
uint32_t g_seed = 11; FakeSerial Serial; FakeESP ESP; FakeWire Wire;
volatile int g_touchX = 0, g_touchY = 0; volatile bool g_touchDown = false;
int FakeSerial::available() { return 0; }
String FakeSerial::readStringUntil(char) { return String(""); }
void FakeESP::restart() { exit(0); }
uint32_t millis() { return 0; }
void sfxPlay(uint8_t) {}

static int bad = 0;
static void ck(bool ok, const char *w) { printf("%s  %s\n", ok ? "PASS" : "FAIL", w); if (!ok) bad++; }

int main() {
  // ---------- habitats ----------
  ck((int)sizeof(HABITAT_OF) == DEX_COUNT + 1, "the table has one entry for every species");
  bool range = true;
  for (int d = 1; d <= DEX_COUNT; d++)
    if (HABITAT_OF[d] < HABITAT_FIRST || HABITAT_OF[d] >= HABITAT_FIRST + HABITAT_COUNT) range = false;
  ck(range, "and every species lives in one of the painted places");
  ck(HABITAT_OF[129] != HABITAT_OF[4] && HABITAT_OF[16] != HABITAT_OF[129],
     "a fish, a fire lizard and a bird do not share their place");
  ck(SCENERY_DEFAULT >= SCENERY_COUNT, "the Default background is not one of the stored sceneries");

  // ---------- which file holds which picture ----------
  ck(PIC_HAB_FIRST == HABITAT_FIRST && PIC_HAB_END == HABITAT_FIRST + HABITAT_COUNT && PIC_XMAS == PIC_HAB_END,
     "the picture numbers line up with habitats.h");
  bool files = true;
  for (int k = 0; k < 10; k++) if (picIsHabitat((uint8_t)k) || picFile((uint8_t)k) != k) files = false;
  for (int k = HABITAT_FIRST; k < HABITAT_FIRST + HABITAT_COUNT; k++) if (!picIsHabitat((uint8_t)k) || picFile((uint8_t)k) != k - HABITAT_FIRST) files = false;
  ck(files, "spooky pictures are scn00-09 and habitats hab00-35");
  ck(picOfPainted(9) == 9 && picOfPainted(10) == PIC_XMAS && picOfPainted(11) == PIC_XMAS + 1, "the Christmas sceneries follow the habitats");
  ck(!picIsHabitat(picOfPainted(10)) && picFile(picOfPainted(10)) == 10 && picFile(picOfPainted(11)) == 11, "and are the files scn10 and scn11");
  ck(SCENERY_XMAS_SQUARE - SCENERY_PAINTED == 10 && SCENERY_XMAS_HOME - SCENERY_PAINTED == 11 && SCENERY_XMAS_HOME < SCENERY_COUNT,
     "the two Christmas sceneries are the last painted ones");

  // ---------- the Christmas sceneries ----------
  {
    Pet x;
    x.begin();
    ck(Pet::sceneryPrice(SCENERY_XMAS_SQUARE) == 220 && Pet::sceneryPrice(SCENERY_XMAS_HOME) == 240, "Christmas prices");
    x.pickScenery(SCENERY_XMAS_HOME);
    ck(x.sceneryPick == -1, "not owned, not picked");
    x.coins = 1000;
    ck(x.buyScenery(SCENERY_XMAS_HOME) && x.ownsScenery(SCENERY_XMAS_HOME) && !x.ownsScenery(SCENERY_XMAS_SQUARE), "bought one");
    x.pickScenery(SCENERY_XMAS_HOME);
    x.pickScenery(SCENERY_XMAS_HOME);
    ck(x.sceneryPick == SCENERY_XMAS_HOME, "picking the one that is up keeps it up");
    Pet y;
    y.begin();
    ck(y.ownsScenery(SCENERY_XMAS_HOME) && y.sceneryPick == SCENERY_XMAS_HOME, "and both come back after a restart");
    y.pickScenery(-1);
    ck(y.sceneryPick == -1, "the Default background takes it down");
  }

  // ---------- region switches ----------
  Pet p;
  p.begin();
  ck(p.sceneryPick == -1, "a new game starts on the Default background");
  gRegionArt = 0xFFFF; gRegionOff = 0;
  ck(regionAvailable(0) && regionAvailable(1) && regionAvailable(REGION_ALL), "every region is in play");
  setRegionOn(1, false);
  ck(!regionAvailable(1) && regionAvailable(0) && regionHasPack(1), "a switched off region is out, its pack still there");
  gRegionOff = 0;
  Pet q;
  q.begin();
  ck(gRegionOff == (1u << 1), "the switch is remembered");
  for (uint8_t r = 0; r < REGION_COUNT; r++) setRegionOn(r, false);
  ck(regionAvailable(0) && regionAvailable(1), "switching every region off is ignored: something must hatch");
  for (uint8_t r = 0; r < REGION_COUNT; r++) setRegionOn(r, true);
  ck(gRegionOff == 0, "and they can all come back on");

  // ---------- IMPORT checks for room ----------
  std::vector<uint8_t> blob(SAVE_MAX_BYTES);
  const size_t n = saveExport(blob.data(), blob.size());
  ck(n > 0 && saveImportEntries(blob.data(), n) > 8, "a backup knows how much room it needs");
  bool full = false;
  ck(!saveImport(blob.data(), n, &full, 3) && full, "with no room it refuses and says so");
  full = true;
  ck(saveImport(blob.data(), n, &full, 4000) && !full, "with room it restores");
  // Over a board that already holds the same save only the growth costs room: after a reinstall a restore is
  // refused for no reason if every key is counted as new.
  ck(saveImportEntries(blob.data(), n) > 100, "the whole backup is a lot of entries");
  full = true;
  ck(saveImport(blob.data(), n, &full, 20) && !full, "over the same save a small room is enough");
  { Preferences c; c.begin("tamapoke", false); c.clear(); c.end(); }
  full = false;
  ck(!saveImport(blob.data(), n, &full, 20) && full, "but on an empty board the same room is not");

  printf(bad ? "FAILURES\n" : "ALL OK\n");
  return bad ? 1 : 0;
}
