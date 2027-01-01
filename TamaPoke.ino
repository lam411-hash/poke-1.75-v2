// TamaPoke - pixel art tamagotchi inspired by gen 1
// for Waveshare ESP32-S3-Touch-AMOLED-1.75
//
// Libraries (Library Manager or the Waveshare repo):
//   - "GFX Library for Arduino" (moononournation), with CO5300 QSPI support
//   - "SensorLib" (Lewis He), CST9217 touch driver
//
// Board: ESP32S3 Dev Module | Flash 16MB | PSRAM: OPI PSRAM | USB CDC On Boot: Enabled
//
// Sprites and the species table are generated with tools/sprites.py (emit).

#include <Arduino.h>
#include <Wire.h>
#include "Arduino_GFX_Library.h"
#include "pin_config.h"
#include "touchdrv.h"
#include "window206.h"
// The watch's layout (side items pulled in, rectangular pages, four-row choosers). On for the
// watch itself, and for the desktop snapshot tool (-DTP_LAYOUT_206) so the screens can be reviewed.
#if defined(TP_BOARD_206) || defined(TP_LAYOUT_206)
#define TP_WATCH_LAYOUT
#endif
#include "species.h"
#include "dex.h"
#include "types.h"
#include "moves.h"
#include "battle.h"
#include "trainers.h"
#include "link.h"
#include "linknow.h"
#include "backs.h"
#include "habitats.h"
#include "wild.h"
#include "arcade.h"
#include "badges.h"
#include "avatars.h"
#include "desk.h"
#include "turn.h"
#include "cjk.h"
#include <stdarg.h>
#include "party.h"
#include "save.h"
#include "pet.h"
#include "sdmon.h"
#include "rtcbat.h"
#include "charge.h"
#include "depth.h"
#include "wifisync.h"
#include "weather.h"
#include "standby.h"
#include "clockdate.h"
#include "tourney.h"
#include "imu_fifo.h"
#include "powersave.h"
#include <esp_sleep.h>
#include <driver/gpio.h>
#include "talk.h"
#include "imu.h"
#include "steps.h"
#include "i18n.h"
#include "logo.h"
#include "uifont.h"
#include "audio.h"
#include "cry.h"

// Version del firmware. Subir este numero en cada release (y manifest.json para
// el instalador web). Se muestra en la pantalla de ajustes y por serie al arrancar.
extern PaintedScene gPainted;   // the painted picture on screen (drawPainted)

#define FW_VERSION "3.14-funpack.97-walk6"
#define PET_CRY_GAP_MS 6000  // minimum time between cries from petting

Arduino_DataBus *bus = new Arduino_ESP32QSPI(
  LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3);
#ifdef TP_BOARD_146
BoardPanel *panel = new BoardPanel(bus);   // SPD2010 LCD + PWM backlight (board146.h)
#else
Arduino_CO5300 *panel = new Arduino_CO5300(
  bus, LCD_RESET, 0 /*rotation*/, PANEL_W, PANEL_H, PANEL_COL_OFFSET, 0, 0, 0);
#endif
// Framebuffer completo en PSRAM: dibujamos todo y hacemos flush() (sin parpadeo)
// Canvas that also draws UTF-8 text (zh/ko): ASCII still goes through the stock
// 5x7 font, everything else from the generated 12x12 table in cjkfont.h.
static const int GLASS_W = PANEL_W, GLASS_H = PANEL_H;   // the real panel; further down PANEL_W is also a menu width
#ifndef TP_EMU_CANVAS   // the emulator's stub canvas does this in print() itself
class TpCanvas : public Arduino_Canvas {
public:
  using Arduino_Canvas::Arduino_Canvas;
  size_t write(uint8_t c) override {
    int r = cjkFeed(cjk, c);
    if (r == 1) return Arduino_Canvas::write(c);
    if (r == 2) {
      // the hanzi is 12 rows against the stock font's 7, so lift it to stay level
      cjkDraw(*this, cursor_x, cursor_y - 2 * textsize_x, textsize_x, textcolor, cjk.cp);
      cursor_x += 12 * textsize_x;
    }
    return 1;
  }
#ifdef TP_BOARD_146
  // The canvas is 466x466, the glass 412x412: the finished frame is shrunk, then sent.
  void flush(bool force_flush = false) override {
    (void)force_flush;
    if (_framebuffer && _output) boardPushFrame(_framebuffer, _output);
  }
#endif
#ifdef TP_BOARD_206
  // Window mode: the glass is 410x502 and the design canvas 466x466. The frame buffer is allocated
  // 466x502, with the design area in the middle: every normal drawing call and every direct
  // frame-buffer access (photo, sprites) lands there exactly as before. The 18 rows above and
  // below (the "bands") are drawn only inside bandBegin()..bandEnd(), in glass rows 0..501, for
  // the watch's native layouts. A frame with no band drawing repeats the first and last design
  // row into the bands, so a plain page background reaches the glass edge.
  static const int BAND = (PANEL_H - LCD_HEIGHT) / 2;
  bool begin(int32_t speed = GFX_NOT_DEFINED) override {
    if (!_framebuffer) {
      base = (uint16_t *)heap_caps_aligned_alloc(16, (size_t)WIDTH * PANEL_H * 2, MALLOC_CAP_SPIRAM);
      if (!base) return false;
      memset(base, 0, (size_t)WIDTH * PANEL_H * 2);
      _framebuffer = base + (size_t)BAND * WIDTH;
    }
    return Arduino_Canvas::begin(speed);
  }
  // Draw a group of elements dy rows higher (dy < 0, into the top band) or lower (dy > 0, into the
  // bottom band) than the design coordinates say: canvas row 0 becomes glass row BAND + dy.
  void shiftView(int dy) {
    if (!base) return;
    if (dy < 0) bandPrep(true, false); else if (dy > 0) bandPrep(false, true);
    const int top = BAND + dy;
    _framebuffer = base + (size_t)top * WIDTH; HEIGHT = _height = PANEL_H - top; MAX_Y = _max_y = _height - 1;
    bandOn = true;
  }
  void viewEnd() {
    if (!bandOn) return;
    _framebuffer = base + (size_t)BAND * WIDTH; HEIGHT = _height = LCD_HEIGHT; MAX_Y = _max_y = LCD_HEIGHT - 1;
    bandOn = false;
  }
  // First use in a frame: the bands take the page background (the design's first and last row), so
  // anything drawn in them sits on the landscape or the panel, not on black.
  // Each band takes the page background the first time it is needed in a frame: the top one from the
  // design's first row, the bottom one from its last row. The bottom one is asked for by the lowered
  // group, which draws AFTER the lower panel is painted, so it copies the panel and not the landscape.
  void bandPrep(bool top = true, bool bottom = true) {
    if (keepBands) return;   // the stretched backdrop is in them: a menu drawn over it must not turn it into a mirror
    if (top && !topPrep) {
      for (int y = 0; y < BAND; y++) memcpy(base + (size_t)y * WIDTH, base + (size_t)(2 * BAND - 1 - y) * WIDTH, (size_t)WIDTH * 2);   // a mirror of the rows next to it: a picture carries on, a flat page stays flat
      topPrep = true;
    }
    if (bottom && !botPrep) {
      for (int y = 0; y < BAND; y++) memcpy(base + (size_t)(BAND + LCD_HEIGHT + y) * WIDTH, base + (size_t)(BAND + LCD_HEIGHT - 1 - y) * WIDTH, (size_t)WIDTH * 2);
      botPrep = true;
    }
  }
  // The glass is 502 rows and the pictures 466: spread the design rows over all of them (a 7% stretch nobody
  // sees in a landscape) so the backdrop reaches both edges with no seam. Call it right after the backdrop
  // is drawn and before anything on top: the bands then hold the backdrop and are not rebuilt.
  void stretchToGlass() {
    if (!base) return;
    viewEnd();
    const int G = PANEL_H, H = LCD_HEIGHT;
    for (int g = G - 1; g >= G / 2; g--) {         // lower half: sources are above, so go bottom-up
      const int s = BAND + (int)((int32_t)g * H / G);
      if (s != g) memmove(base + (size_t)g * WIDTH, base + (size_t)s * WIDTH, (size_t)WIDTH * 2);
    }
    for (int g = 0; g < G / 2; g++) {              // upper half: sources are below, so go top-down
      const int s = BAND + (int)((int32_t)g * H / G);
      if (s != g) memmove(base + (size_t)g * WIDTH, base + (size_t)s * WIDTH, (size_t)WIDTH * 2);
    }
    topPrep = botPrep = true;
    keepBands = true;
  }
  // Any screen that repaints everything puts the bands back to the plain rule.
  void fillScreen(uint16_t color) { keepBands = false; Arduino_Canvas::fillScreen(color); }
  void flush(bool force_flush = false) override {
    if (!_output || !base) return;
    viewEnd();
    if (!glass) {
      glass = (uint16_t *)heap_caps_calloc((size_t)PANEL_W * PANEL_H, 2, MALLOC_CAP_SPIRAM);
      if (!glass) return;
    }
    bandPrep();         // plain bands: carry the page background on
    topPrep = botPrep = false;
    const int x0 = winX0(WIDTH, PANEL_W);
    for (int y = 0; y < PANEL_H; y++) memcpy(glass + (size_t)y * PANEL_W, base + (size_t)y * WIDTH + x0, (size_t)PANEL_W * 2);
    sendTurned(glass, PANEL_W, PANEL_H);
  }
#elif !defined(TP_BOARD_146)   // the 1.46 has its own flush above: it shrinks the frame for its smaller glass
  void flush(bool force_flush = false) override {
    if (_output) sendTurned(_framebuffer, WIDTH, HEIGHT);
  }
#endif
private:
  // Sends the finished picture, turned and moved as asked (turn.h). The strip lives in the chip's own memory:
  // turning inside PSRAM would cost far more time.
  void sendTurned(uint16_t *px, int w, int h) {
    const uint8_t t = turnValid(gTurn, w, h);
    if ((t || gShiftX || gShiftY) && !strip) strip = (uint16_t *)heap_caps_malloc((size_t)w * TURN_STRIP * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if ((!t && !gShiftX && !gShiftY) || !strip) { _output->draw16bitRGBBitmap(0, 0, px, w, h); return; }
    for (int y = 0; y < h; y += TURN_STRIP) {
      const int n = h - y < TURN_STRIP ? h - y : TURN_STRIP;
      turnStrip(px, w, h, t, gShiftX, gShiftY, y, n, strip);
      _output->draw16bitRGBBitmap(0, y, strip, w, n);
    }
  }
  uint16_t *strip = nullptr;
  CjkState cjk;
#ifdef TP_BOARD_206
  uint16_t *glass = nullptr, *base = nullptr;
  bool bandOn = false, topPrep = false, botPrep = false, keepBands = false;
#endif
};
#endif
TpCanvas *gfx = new TpCanvas(LCD_WIDTH, LCD_HEIGHT, panel);
#ifdef TP_WATCH_LAYOUT
static inline void backdropToGlass() { gfx->stretchToGlass(); }
#else
static inline void backdropToGlass() {}
#endif
#ifdef TP_WATCH_LAYOUT
// Draws what is in scope dy rows higher/lower than the design coordinates (see shiftView).
struct WView {
  explicit WView(int dy) { gfx->shiftView(dy); }
  ~WView() { gfx->viewEnd(); }
};
#else
struct WView { explicit WView(int) {} };
#endif

TpTouch touch;
Pet pet;

// animated sprite from the SD for the current species (if the file exists)
SdMon mon;          // B/W sprite (fallback and minigame when there is no PMD)
PmdMon pmd;         // multi-action PMD sprite (main screen)
PmdMon evoPmd;      // previous form, only during the evolution blink
int16_t monFor = -2;
bool monShinyFor = false;
bool monMegaFor = false;     // the sprite loaded is the Mega form
static bool megaBtnHit(int16_t x, int16_t y);
static void megaBtnTap();

// on-screen behaviour of the creature
struct {
  uint8_t mode = 0;     // 0 idle, 1 walk, 2 one-shot gesture
  uint8_t act = PMD_IDLE;
  uint32_t t0 = 0;      // start of the animation in progress
  uint32_t until = 0;   // end of the current state
  float x = 233, targetX = 233;
  float y = 0, ty = 0;   // rows off the ground line (+ nearer the viewer), see PET_DEPTH
  bool faceR = true;     // the way it last walked, for a walk that is mostly in depth
} beh;
#define PET_GROUND 304  // the pet's ground line
#define PET_ZOOM 120    // main-screen creature zoom, percent (on top of the integer base scale)
#define PET_MAX_PX 205  // ...capped to this drawn height so it stays below the name
// The creature also wanders in depth (depth.h): a little higher and smaller when further away
static inline int petGround() { return PET_GROUND + (int)beh.y; }
static inline int petZoom() { return depthZoom(PET_ZOOM, (int)beh.y); }
PmdMon galleryPmd;  // large sprite for the gallery detail view (PMD/TPK2, legal)

// pokedex gallery
bool galleryOpen = false;
bool galleryDirty = false;
// 16 to a page, and the Pokedex is browsed ONE REGION AT A TIME. Three
// generations flat is 25 pages of swiping to reach Hoenn, which is not a
// Pokedex, it is a scroll. A vertical swipe changes region and a horizontal one
// pages within it, so nothing is ever more than ten pages from the front.
// ALL is deliberately not offered here -- it is the thing being replaced.
#define GAL_PER_PAGE 16
#define GAL_REGIONS (REGION_COUNT - 1)          // the real regions, not ALL
#define GAL_LO (REGIONS[galleryRegion % GAL_REGIONS].lo)
#define GAL_HI (REGIONS[galleryRegion % GAL_REGIONS].hi)
#define GAL_SPAN (GAL_HI - GAL_LO + 1)
#define GAL_PAGES ((GAL_SPAN + GAL_PER_PAGE - 1) / GAL_PER_PAGE)
uint8_t galleryRegion = 0;
// Both the Pokedex and the gym ladder now open on a REGION CHOOSER rather than
// dropping you into whichever region was last viewed. The vertical swipe that
// changes region still works, but it is invisible, so on its own it meant the
// Johto and Hoenn content looked absent.
bool galleryPick = false;
bool gymPick = false;
uint8_t rpickPage = 0;      // the region chooser is paged; shared by all 3 modes
int galleryPage = 0;        // GAL_PAGES pages of GAL_PER_PAGE
int16_t galleryDetail = 0;  // dex in detail view, 0 = grid

bool screenOff = false;       // short press of the PWR button
bool cardOpen = false;        // creature card (vertical swipe)
bool kbOpen = false;
enum : uint8_t { KB_PET = 0, KB_TRAINER };
uint8_t kbTarget = KB_PET;          // keyboard for renaming the creature
char nameBuf[12] = "";
uint8_t nameLen = 0;
#define CARD_PAGES 4   // profile, stats, moves, progress -- medals moved to
                       // the player card, where the totals already live
uint8_t cardPage = 0;         // 0 profile, 1 stats+medals
// Menu overlay: opened by tapping the pet's name on the main screen. The
// horizontal swipe is already taken by the Pokedex (it pages through 10 pages
// internally), so a hub on that axis would be ambiguous; the header was inert
// and is the only free surface left.
bool menuOpen = false;
#define MENU_X 73
// Four rows: PARTY and GYMS came out, since a swipe right and a swipe left now
// reach them directly. Sized to the bezel -- the panel is 320 wide, so 160 from
// the centre, and sqrt(233^2 - 160^2) = 169 means it can only span y 64..402.
#define MENU_Y 75
#define MENU_W 320
#define MENU_H 316
#define MENU_ROW_H 52
#define MENU_ROW_GAP 6
// 5 rows: STATS / POKEDEX / SETTINGS / RETIRE / CLOSE. At MENU_Y 75 the panel
// spans 75..391 and the round display gives a half-width of 171 there against
// the 160 a row needs, so the corners stay on glass.
#define MENU_ROWS 5
#define MENU_ROW_Y(i) (MENU_Y + 16 + (i) * (MENU_ROW_H + MENU_ROW_GAP))

// Party screen. partyPick != 0 means the newcomer needs a slot: the player
// either taps someone to replace or lets it go.
bool partyOpen = false;
bool partyPick = false;
uint8_t partyDetail = 0;   // 0 = the grid, else slot + 1
// The box, reached from the party screen. `boxSwapFrom` is the party slot
// waiting for something to trade with, 0 when nothing is pending.
bool boxOpen = false;
uint8_t boxPage = 0;
uint8_t boxSwapFrom = 0;   // party slot + 1, armed from the party side
uint16_t boxSel = 0;       // box slot + 1, armed from the box side
// The box gets the same detail sheet the party has. Tapping a box slot used to
// yank the creature into the party immediately, which is a surprising amount to
// happen from one tap -- and left nowhere to put a RELEASE button.
uint16_t boxDetail = 0;       // box slot + 1 whose sheet is open
// The RELEASE confirm, on whichever sheet is up. One flag rather than two,
// because only one sheet can be open at a time and partyDetail/boxDetail
// already say which.
bool releaseConfirm = false;
// SWAP on a team member's sheet asks WHERE: with the creature at home, or into the
// box. It used to be a two-tap SWAP that also left the slot quietly armed for the
// box, so a second tap that missed SWAP closed the sheet and landed on the party
// screen's BOX button underneath -- "swap went to the box". Now one tap asks, and
// nothing behind the question answers while it is up.
bool swapChoice = false;
#define BOX_PER_PAGE 6
#define BOX_PAGES (BOX_SLOTS / BOX_PER_PAGE)
// the page row under the box: "<<  <  n/168  >  >>"  (the double ones jump ten pages)
#define BOX_NAV_Y 366
static const int16_t BOX_NAV_DX[4] = { -140, -78, 78, 140 };
static const int8_t BOX_NAV_STEP[4] = { -10, -1, 1, 10 };
uint32_t partyBannerUntil = 0;   // "<name> joined the party!"
char partyBannerName[14] = "";
#define PARTY_CELL_W 170   // wide enough for the longest species name (CRABOMINABLE)
#define PARTY_CELL_H 70
#define PARTY_GRID_X 58
#define PARTY_GRID_Y 88

bool clockOpen = false;       // pantalla de ajuste de hora (deslizar abajo)
int clockH = 12, clockM = 0;  // hora en edicion
int clockY = 2026, clockMo = 1, clockD = 1;   // the date being edited
bool clockDateMode = false;                    // the time page is showing the date
bool clockDateEdited = false;                  // a date button was pressed: OK applies the date too
// settings pages, swiped left/right
enum { SET_TIME, SET_VOLUME, SET_BRIGHT, SET_LANG, SET_ALARM, SET_PARENT, SET_CARE, SET_MODE, SET_REGIONS, SET_DESK, SET_CLASS, SET_WALK,
#if defined(TP_BOARD_206) || defined(TP_LAYOUT_206)
       SET_CHARGE,    // watch: the charge current (100..500 mA); the ball keeps the chip's own value
#endif
       SET_ABOUT,     // always the last page
       SET_PAGES };
// The page numbers tests need, by name: pages are added upstream and here, so a
// literal number in a test goes stale (and collided once in a merge).
extern const uint8_t SET_PAGE_WALK = SET_WALK, SET_PAGE_ABOUT = SET_ABOUT;
bool gDesk = true;              // desk mode, ON by default (saved under "dsk"): plugged in and untouched by day, the pet stays in view
uint16_t gClassCode = 0;        // class mode: the teacher's 4 digits + 1, 0 = off (saved under "cls", never in a backup)
bool gClassMode = false;        // class mode: no sound at all, settings and letting go locked behind the code
uint8_t classPad = 0;           // the keypad on the class page: 0 closed, 1 choosing the code, 2 asking for it
char classTyped[5] = "";
bool gDeskOn = false;           // plugged in and untouched in desk mode: only the pet and its place show
uint8_t gChargeSet = 0;        // charge current in hundreds of mA the owner picked, 0 = never touched (saved under "chg")
uint8_t gBright = 7;           // screen brightness 1..10, saved under "bri"
uint8_t gSaverMode = BSM_AUTO;   // battery saver: auto (saves at 20 % and 10 %), off, always; saved under "bsm"
uint8_t gPowerLevel = PL_NORMAL;
static PowerLog gPowerLog;
uint8_t gScreenOffSaver = 1;   // 1 = with the screen off the chip runs slower and the loop sleeps (steps still count); saved under "sos"
#ifdef TP_BOARD_206
uint8_t gScreenTimeout = 2;    // watch: the screen goes off after 20 s on battery (index into screenTimeoutBaseMs, saved under "sto")
uint8_t gStandbyClock = 1;     // watch: standby clock when plugged in, never on battery (saved under "sbc")
#else
uint8_t gScreenTimeout = 0;    // ball: never (as before)
uint8_t gStandbyClock = 1;
#endif
// The dedication on the boot screen, set from the installer page with DEDIC: a name (<= 20 chars) and a message
// (<= 3 lines joined with '|', <= 62 chars), printable ASCII only. Saved under "ddn" / "ddm".
char gDedName[21] = "";
char gDedMsg[63] = "";
uint8_t gIdleQuiet = 1;      // 1 = nothing sounds by itself, day or night, unless touched in the last minute (saved under "iqt")
uint8_t gTapWake = 1;        // 0 = with the screen off, only the PWR button wakes it (saved under "twk")
uint8_t gTempF = 0;            // 1 = the weather in Fahrenheit, not Celsius (saved under "tmf")
uint8_t gClock24 = 0;         // 1 = show the time as 13:05, not 1:05 PM (saved under "h24")
uint8_t settingsPage = 0;

// bath scene: foam over the creature, cleaned up when it bursts
uint32_t bathUntil = 0;
bool bathPending = false;
uint32_t sweepStart = 0, sweepUntil = 0;   // the broom over the poop (phase 32)
uint8_t sweepN = 0;                       // how many piles it is sweeping
struct { int16_t x, y; uint8_t r, ph; uint32_t born, popAt; } bubbles[14];   // popAt: when a finger popped it
bool bathPlay = false;        // a bubble was popped: the wash became a bubble game
uint8_t bathPops = 0;
uint32_t feedMenuUntil = 0;   // food picker open until this millis

// "taps" minigame: keep the pokeball in the air
bool gameOpen = false;
uint32_t gameOverUntil = 0;
// The ball game used to run until you missed three times or walked away, so a
// session had no length and the reward no shape. The bag is 10 s and the
// reaction test 15 s; this sits between them, and whichever comes first --
// the clock or three misses -- ends it.
#define GAME_MS 20000UL
uint32_t gameUntil = 0;
float ballX, ballY, ballVX, ballVY, gamePetX;
uint8_t gameScore, gameMisses;
float hitX, hitY;             // last hit (impact ring)
uint32_t hitTime = 0;
bool gameNewHi = false;

// punching bag (trains strength)
bool sackOpen = false;
uint32_t sackUntil = 0, sackOverUntil = 0;
uint16_t sackHits = 0;
float sackShake = 0;
uint8_t sackGain = 0;
bool sackNewHi = false;

// training submenu (the 5th icon): routes to the trainer for each stat.
// DEF has no minigame -- it rises on its own from good wellbeing -- so its row
// is informational and does not respond to a tap.
bool trainOpen = false;
// Fun Pack: the picker (MORE GAMES row of the training panel), the game that is
// up, and the toast that says why something was refused or what a dose did.
uint8_t fpMenuCat = 0;     // 0 = closed, else FP_CAT_* + 1: the open game list
bool fpOpen = false;
uint8_t fpGame = 0;
extern uint32_t fpOverUntil;   // defined with the other game state further down
StrId fpToast = S_TOO_SICK;
int16_t fpToastNum = -1;      // >= 0: fpToast is a format with one %u
char fpToastText[48] = "";    // set: shown instead of fpToast
uint16_t fpToastColor = 0;
uint32_t fpToastUntil = 0;
void walkFindToast();         // says what the walk just found (next to foodName)
void findText(char *out, size_t n, uint8_t kind, uint8_t what);   // "It found: X" (next to foodName)
// Coins: the two panels behind the top buttons
bool missionsOpen = false;
bool walletOpen = false;
// Shop and bag: the purse opens the hub, the hub opens the rest
bool hubOpen = false;
bool trophyOpen = false;     // the trophies list (from the purse)
uint8_t trophyPage = 0;
bool choresOpen = false, piggyOpen = false, diaryOpen = false;   // more of the purse
uint8_t chorePage = 0;   // phase 37: the chores come in pages
uint8_t diaryPage = 0;
bool alarmRinging = false;   // the alarm clock is going off
bool questView = false;      // the missions panel shows the weekly quest
bool gSwapNoPhoto = false;     // the species changed because the player swapped it, not because it evolved: no photo
bool photoPending = false;   // the next main-screen frame goes into the album
bool albumOpen = false;      // browsing the photos
uint8_t albumIdx = 0, albumShown = 255;   // the photo asked for, and the one in the buffer
uint8_t albumDlg = 0;        // 0 none, 1 delete: this one / all / cancel, 2 "all but the favourites?"
uint8_t mapPage = 0;         // the map has three pages of places
bool tripCallAsk = false;    // "call it back?" is showing over the sign
bool centerHpOnly = false;   // the Center healed her Pokemon but the rest costs coins
bool fitToFight();           // somebody who is not fainted
#define TRIP_CALL_W 170
#define TRIP_CALL_H 48
#define TRIP_CALL_Y 266
uint8_t arcadeView = 0;      // 1 the prize counter, 2 the weekly records (phase 26)
uint8_t boardPage = 0;
bool mailOpen = false;       // the letter of the day
uint8_t mailShown = 0;       // which letter is on screen
float gAccX = 0, gAccY = 0, gAccZ = 1;  // the last accelerometer sample
float gAccX0 = 0, gAccY0 = 0;             // how the board sat when a tilt game began: level is relative to it
// the tilt since the game began, with a small dead zone so a board resting on its stand stays still
static float tiltX() { float v = gAccX - gAccX0; return fabsf(v) < 0.04f ? 0 : v - (v > 0 ? 0.04f : -0.04f); }
static float tiltY() { float v = gAccY - gAccY0; return fabsf(v) < 0.04f ? 0 : v - (v > 0 ? 0.04f : -0.04f); }
bool gAccFresh = false;
MotionDetector gMotion;     // a swing (throw a ball) or a shake (play), read beside the step counter
uint32_t gLastStepMs = 0;   // when the step counter last counted
uint32_t aboutSecretUntil = 0;
uint8_t gWalkRun = 0;       // steps in the current walking spell (a gap over 1.5 s starts a new one)
bool shopOpen = false;
bool bagOpen = false;
bool hatAdjust = false;      // the hat-moving pad is up on the main screen
uint8_t shopPage = 0, bagPage = 0;
int8_t shopConfirm = -1;     // the item whose purchase dialog is open
// The try-on mirror (phase 24): what is being tried, in RAM only -- trying never
// touches pet.hatOn / accOn, so backing out has nothing to undo or save.
int8_t mirrorItem = -1, tryHat = -1, tryAcc = -1;
uint8_t catListPage = 0;            // the shop/bag category list page (4 a page)
int8_t shopCat = -1, bagCat = -1;   // -1 = the category list
// the food menu: -1 its first page, else MEALS / SWEETS / DRINKS
bool foodOpen = false;
int8_t foodCat = -1;
// the bath and sleep menus, and the scrub game
bool bathOpen = false, sleepOpen = false, scrubOpen = false;
uint8_t bathKind = 0;        // the bath under way: 0 a quick wash, 1 a bubble bath
// places: the GO OUT map, and the scene that is up (PLACE_*, 0 = none)
bool mapOpen = false;
uint8_t placeScene = 0;
// Where the sprite drawn last by drawPmdActZ() really starts: its first painted
// row and the middle of the painted pixels just below it. The frame's canvas
// top is not enough for a hat -- the canvas has padding, and it changes with
// every animation frame.
struct SprTop { bool ok; int x, y, w; uint32_t sc; };
SprTop gSprTop = { false, 0, 0, 0, 100 };

// move picker, opened from the MOVES card page. Most learnsets are level 0, so
// a level-up "you learned a move" prompt would almost never fire -- the moveset
// is edited on demand instead.
bool movePickOpen = false;
uint8_t movePickSlot = 0;   // which of the 4 slots is being replaced
uint8_t movePickParty = 0;  // 0 = the live pet, else the party slot + 1
uint8_t movePickPage = 0;
#define MOVE_ROW_Y(i) (96 + (i) * 58)
#define MOVE_PICK_PER_PAGE 5
#define MOVE_PICK_Y(i) (76 + (i) * 58)
// level-up learn prompt: modal, and deliberately without a timeout -- it
// decides what the creature is for the rest of its life, and once banked into
// the party, forever.
#define LEARN_ROW_Y(i) (104 + (i) * 56)
#define LEARN_SKIP_Y 334

// ---------- battle ----------
// The move menu is a 2x2 grid rather than four stacked rows: the round panel
// has to fit both creatures, both HP bars and the menu, and four full-width
// rows do not leave room for the sprites.
bool battleOpen = false;

enum : uint8_t {
  SCR_STARTER = 0, SCR_REGION, SCR_GALLERY, SCR_DEXPICK, SCR_MOVEPICK, SCR_BOX,
  SCR_PARTY, SCR_KEYBOARD, SCR_CARD, SCR_PLAYER, SCR_CLOCK, SCR_GYM, SCR_GYMPICK,
  SCR_LAN, SCR_PICK, SCR_BATTLE, SCR_WIN, SCR_LEARN, SCR_TRAIN, SCR_MENU,
  SCR_GAME, SCR_MAIN, SCR_COUNT
};
extern const char *const SCREEN_NAME[SCR_COUNT];   // const is internal linkage in C++

// Declared HERE, above every use. tools/emu/build.sh generates a proto.h with
// every prototype at the top, so the emulator compiled these happily while
// arduino-cli -- which relies on the IDE's auto-prototyping and does not always
// produce one -- did not. A green emulator build is not proof the firmware
// builds; only arduino-cli is.
void bootReport();
uint8_t uiCurrentScreen();
// Declared here because renderMonSheet() and the sheet's tap handlers use both
// ~4000 lines above where they are defined. The emulator generates a proto.h and
// would compile it either way; arduino-cli would not, and that has shipped once.
void uiConfirmRects(int *b1Top, int *b1Bot, int *b2Top, int *b2Bot);
void renderParty();
void renderBox();
void drawConfirmPanel(const char *q, const char *sub1, const char *sub2,
                      uint16_t subCol, const char *o1, uint16_t c1, uint16_t t1,
                      const char *o2, uint16_t c2, uint16_t t2);
const char *const SCREEN_NAME[SCR_COUNT] = {
  "starter", "region", "gallery", "dexpick", "movepick", "box",
  "party", "keyboard", "card", "player", "clock", "gym", "gympick",
  "lan", "pick", "battle", "win", "learn", "train", "menu",
  "minigame", "main"
};

// Badge art for a region, or nullptr when that region has none yet.
//
// NEVER `BADGES_ART[region % BADGE_REGIONS]`. The moment GYM_REGIONS outgrew
// BADGE_REGIONS -- which happened when Kalos landed and the upstream badge set
// stops at Unova -- 5 % 5 = 0 silently dressed Kalos in KANTO's badges, on both
// the win screen and the player card. A wrong badge is worse than an honest
// blank: it claims you won something you did not. The callers draw a
// placeholder instead, and static_assert below stops the array being indexed
// out of range whatever the two counts are.
static_assert(BADGE_REGIONS <= GYM_REGIONS,
              "more badge sheets than ladders -- BADGES_ART would be indexed by a region that does not exist");
static const BadgeArt *badgeArtFor(uint8_t region, uint8_t i) {
  if (region >= BADGE_REGIONS || i >= TRAINER_GYMS) return nullptr;
  return &BADGES_ART[region][i];
}

// Does this region have its own badge art? Split out with a primitive return
// type so the tests can ask: the emulator's genproto.py emits every prototype
// ABOVE the includes, where the BadgeArt struct does not exist yet.
bool badgeArtExists(uint8_t region, uint8_t i) { return badgeArtFor(region, i) != nullptr; }

Combatant btlYou, btlFoe;
bool btlOver = false;
bool btlWon = false;
bool btlNewBadge = false;
uint32_t btlWinUntil = 0;   // the win screen is up
// A trainer fight is a run of 1v1s: both sides queue their squad and the next
// one steps up when the current one faints. This is the whole difficulty curve
// -- no gating, just attrition, so one strong creature sweeps Brock and dies
// four deep into Lance.
// The ladder is now sequential: a leader opens once the previous one is beaten,
// tracked per difficulty so hard mode is its own run. This replaces the earlier
// "no gating, attrition is the gate" rule -- with both ladders level-capped,
// nothing stopped you opening with Lance and simply losing, which read as a
// dead end rather than a challenge.
// reaction test (trains SPEED)
bool spdOpen = false;
uint32_t spdUntil = 0, spdOverUntil = 0, spdBorn = 0;
int16_t spdX = 0, spdY = 0;
uint16_t spdHits = 0, spdMisses = 0;
uint8_t spdGain = 0;
bool spdNewHi = false;

bool gymOpen = false;
bool gymCardOpen = false;   // phase 34: the next leader's challenge card
bool stepsOpen = false;     // phase 35: the steps panel
int8_t gymToastFor = -1;    // the challenge already announced this boot (region * 16 + leader)
bool gymHard = false;   // which ladder the list is showing

// LAN battle. `lanOpen` is the pairing screen; once both squads are known the
// normal battle screen takes over with btlLink set.
bool lanOpen = false;
Link lan;
// What the shared region chooser is being used FOR. It only changes the
// subtitle and whether there is a way back: at first boot every count would
// read zero, which tells the player nothing, and there is nowhere to go back to.
#define RPICK_FOR_GYMS  0
#define RPICK_FOR_DEX   1
#define RPICK_FOR_START 2
// Three rows is what the round panel fits above the BACK label. The dex now
// lists four regions and will list more, so the chooser PAGES rather than
// growing -- and every paged screen in this sketch has to be driven by
// swipe_test, which is why that test exists at all.
#ifdef TP_WATCH_LAYOUT
#define RPICK_PER_PAGE  4   // the taller watch glass fits four rows (the gym chooser keeps three: LAN button)
#else
#define RPICK_PER_PAGE  3
#endif
extern uint8_t rpickPage;
static void renderRegionPick(uint8_t mode);   // the region chooser, defined below
// Not static: swipe_test drives these so it asks the FIRMWARE for the page
// count instead of recomputing it from its own copy of RPICK_PER_PAGE, which
// would prove the transcription rather than the screen.
uint8_t rpickRegions(uint8_t mode);           // rows this mode lists (gyms: 3)
uint8_t rpickPageCount(uint8_t mode);
uint8_t rpickModeNow();                       // which chooser is up, or 0xFF
static bool rpickSwipe(int dir);              // true if it handled the gesture
static int regionPickTap(int16_t x, int16_t y, uint8_t mode);
static void drawEggRegion();          // defined with the egg screen helpers
static bool fpThumb(int16_t dex, int cx, int cy, int s, bool sil);   // defined with the Fun Pack scenes
static int eggRegionTap(int16_t x, int16_t y);
static void drawBtlBack();
static void drawBtlBar2(const char *left);              // [left][BACK]: balls <-> potions
static uint8_t btlBar2Tap(int16_t x, int16_t y);
static void btlLinkPoll();   // defined with the battle code, called from render()
static void btlSwitchTo(uint8_t i);
static void btlResolve(uint8_t yourMove);
// The peer's whole team, kept live. A trainer's replacements are built fresh
// from TRAINERS[] because they only ever arrive once; a linked opponent can
// switch OUT and back IN, so its creatures have to remember how battered they
// are. Host side only -- the guest takes absolute health off the wire.
Combatant btlFoeSquad[TRAINER_TEAM_MAX];
uint8_t btlFoeSquadN = 0;
uint8_t btlMyAct = 0;        // host: our own action, latched until theirs lands
// Which ladder the gym screen and the current fight belong to. The battle keeps
// its own copy so that leaving the gym list mid-fight cannot retarget the badge.
// The BOX button on the party screen. It was 150x32 with a pixel-exact hit
// test, which is a small target on a round panel -- reported as hard to press,
// same complaint as the battle grid. Now bigger AND padded: the drawn size grew
// too, so the button looks like the size it actually is rather than hiding a
// generous hit area behind a small graphic.
// The smallest a button may be. Three separate "hard to hit" reports -- the
// battle grid's bottom row, the party screen's BOX, and the LAN button -- were
// all the same mistake: a control sized to fit its label rather than a finger.
// 44 px is the usual guidance and roughly a fingertip on this 466 px panel.
#define UI_TAP_MIN 44

// The LAN battle button on the gym region chooser.
#define LANBTN_W 190
#define LANBTN_H UI_TAP_MIN
#define LANBTN_X (233 - LANBTN_W / 2)
#define LANBTN_Y 336

#define BOXBTN_X 146
#define BOXBTN_Y 320
#define BOXBTN_W 174
#define BOXBTN_H UI_TAP_MIN
#define BOXBTN_PAD 8
// CLOSE sits below BOX with a real gap between them. They used to touch at
// y=372, and BOX's padding then reached to 380 -- so the top of CLOSE was
// inside BOX's hit area and taps there opened the box instead of closing the
// screen. Padding one button into its neighbour just moves the problem along.
#define PARTYCLOSE_Y 376
#define PARTYCLOSE_H UI_TAP_MIN
#define PARTYCLOSE_X 133
#define PARTYCLOSE_W 200

// The confirm panel, in ONE place. Three callers draw it -- the evolve/farewell/
// retire dialog on the main screen, and letting a banked creature go from the
// party or box sheet -- and hit_test asserts against the same numbers through
// uiConfirmRects(). Copies of this geometry in the tap handler are exactly how
// a YES button ends up somewhere the drawing is not.
#define CONFIRM_X 73
#define CONFIRM_Y 126   // grown upward so two TINY cost lines fit above the buttons
#define CONFIRM_W 320
#define CONFIRM_H 218
#define CONFIRM_BTN_X 93
#define CONFIRM_BTN_W 280
#define CONFIRM_BTN_H 52
#define CONFIRM_B1_Y 206
#define CONFIRM_B2_Y 268

// The two buttons on the party/box detail sheet. A third full-width row would
// not fit above BACK, and BRING BACK was h=38 -- under UI_TAP_MIN, the shape
// section 4 of CLAUDE.md keeps warning about.
//
// THEY ARE NOT EQUAL HALVES, and that is the whole point. The first version
// centred the pair on 233 with a dead gap between them -- which put the gap at
// the CENTRE OF THE PANEL, the one place a thumb naturally lands, so BRING BACK
// "did not work" and was reported as broken. Worse, every build up to v3.5 drew
// BRING BACK as a FULL-WIDTH button centred exactly there, so muscle memory
// aimed straight at the dead zone.
//
// The primary action now owns the centre. RELEASE is narrower, offset right,
// and still over UI_TAP_MIN -- it is irreversible, so it should be reachable
// but never the thing you hit by aiming at the middle. The gap between them is
// wider than before, not narrower.
#define PDET_BTN_Y 336
#define PDET_BTN_H 48
#define PDET_L_X 70
#define PDET_L_W 180
#define PDET_R_X 266
#define PDET_R_W 120
static_assert(PDET_L_X < 233 && 233 < PDET_L_X + PDET_L_W,
              "the panel centre must land on the sheet's PRIMARY button, not between the two");
static_assert(PDET_R_X > PDET_L_X + PDET_L_W + 8,
              "the destructive button needs a real dead gap before it");

uint8_t gymRegion = 0;
uint8_t btlRegion = 0;
// The way out of a game: a marked X at the top centre, and nothing else. The touch
// area is wider than the drawing so a child's finger finds it, and stays inside
// the round edge.
#define EXIT_BTN_Y 22
#define EXIT_BTN_R 14
#define EXIT_HIT_R 38
bool exitHit(int16_t x, int16_t y) {
  int dx = x - 233, dy = y - EXIT_BTN_Y;
  return dx * dx + dy * dy <= EXIT_HIT_R * EXIT_HIT_R;
}
void drawExitBtn();

#define TRAINERS (TRAINER_SETS[gymRegion % GYM_REGIONS].list)
#define BTL_TRAINERS (TRAINER_SETS[btlRegion % GYM_REGIONS].list)
bool gShowAllAvatars = false;  // emulator screenshot aid, never set on hardware
bool btlPetIn = false;       // was the live pet in the squad?
uint8_t btlTrainGain = 0;    // what the win trained, for the win screen
uint8_t btlTrainWhich = 0;
bool btlLink = false;      // this fight is against another device
bool btlLinkHost = false;
static bool gymUnlocked(uint8_t idx, bool hard) {
  return idx == 0 || pet.hasBadge(gymRegion, idx - 1, hard);
}

// Team select. Candidate 0 is the live pet, 1..PARTY_SLOTS are the banked
// members, so one bitmask covers the whole pool.
bool pickOpen = false;
// The team picker serves the gym ladder and the LAN screen both. PICK_LAN is
// not a trainer index: squadCap() already returns an uncapped six for anything
// past the roster, which is what a LAN battle wants -- two players who know
// each other can bring what they like.
#define PICK_LAN 0xFF
static void lanOffer(bool host);
uint8_t pickTrainer = 0;
bool pickHard = false;
bool lanWantHost = true;   // which button opened the picker
uint16_t squadMask = 0xFFFF;   // everything, until the player says otherwise
uint8_t pickPage = 0;
#define PICK_PER_PAGE 6
#define PICK_CELL_W 150
#define PICK_CELL_H 74
#define PICK_X(i) (78 + ((i) % 2) * (PICK_CELL_W + 10))
#define PICK_Y(i) (86 + ((i) / 2) * (PICK_CELL_H + 6))
#define PICK_GO_Y 350
// BACK beside FIGHT on the team-select screen. There was no way out of it but a
// swipe, which is invisible -- the same complaint as everywhere else.
#define PICK_BTN_W 155
#define PICK_BTN_H UI_TAP_MIN
#define PICK_BACK_X (233 - PICK_BTN_W - 7)
#define PICK_GO_X (233 + 7)
bool playerOpen = false;
// One badge page per gym region, then the medals. Three ladders will not fit on
// one page, and the page you are on IS the region -- no extra control needed,
// and horizontal paging already works everywhere else.
uint8_t playerPage = 0;
#define PLAYER_PAGES (GYM_REGIONS + 1)
#define playerBadgeRegion (playerPage % GYM_REGIONS)
uint8_t gymPage = 0;
#define GYM_ROWS 5
#define GYM_ROW_Y(i) (110 + (i) * 50)
int8_t btlTrainer = -1;      // index into TRAINERS, -1 = a one-off fight
bool btlWild = false;        // a wild encounter: BALLS on the menu
PartyMon btlWildMon;         // what a catch of this foe adds to the team
bool btlHard = false;
Combatant btlSquad[TRAINER_TEAM_MAX + 1];
uint8_t btlSquadN = 0, btlSquadAt = 0;
uint8_t btlFoeAt = 0;

// Animation. Deliberately built on the thumbnails the screen already draws
// rather than on PmdMon: three PmdMon blobs are live already, and the battle
// has to stay graceful on a board with no SD at all (S_NO_SPRITES). Index 0 is
// you, 1 is the foe.
uint32_t btlLungeUntil[2] = { 0, 0 };   // acted: leans toward the opponent
uint32_t btlHitUntil[2] = { 0, 0 };     // was hit: jitters and flashes
uint16_t btlHpShown[2] = { 0, 0 };      // bars ease toward the real value
// Two streamed sprites, so the creatures can actually swing and flinch. They
// cost ~135 KB of PSRAM each on average and are freed when the fight ends. The
// player's side is NOT the global `pmd`: the active creature may be a banked
// party member rather than the live pet.
PmdMon btlPmd[2];
int16_t btlPmdDex[2] = { 0, 0 };
// A faint used to swap the next creature in instantly, inside the same call
// that resolved the turn -- which is why it felt like a jump cut. The swap is
// now deferred: the fainted one drops out of frame, and the replacement slides
// in only once the player dismisses that message.
uint32_t btlFaintUntil[2] = { 0, 0 };
uint32_t btlEnterUntil[2] = { 0, 0 };
int8_t btlSwapWho = -1;        // 0 = your side, 1 = the foe's, -1 = nothing due
#define BTL_FAINT_MS 700
#define BTL_ENTER_MS 420
// battle menu: 0 = FIGHT/POKEMON, 1 = the moves, 2 = the switch list
uint8_t btlMenu = 0;
uint8_t btlSwingKind = 0;       // the ball that is waiting for a swing (menu 5)
uint32_t btlSwingUntil = 0;
#define BTL_LUNGE_MS 260
#define BTL_HIT_MS 420
#define BTL_MSG_MAX 12
char btlMsg[BTL_MSG_MAX][40];
uint8_t btlMsgCount = 0;   // queued lines, shown 4 at a time: a tap shows the next page
uint8_t btlMsgPage = 0;
#define BTL_CELL_W 160
#define BTL_CELL_H 44
#define BTL_GRID_X 69
#define BTL_GRID_Y 274
#define BTL_CELL_X(i) (BTL_GRID_X + ((i) % 2) * (BTL_CELL_W + 8))
#define BTL_CELL_Y(i) (BTL_GRID_Y + ((i) / 2) * (BTL_CELL_H + 8))

// A cell's HIT area is bigger than the cell that is drawn. On the board the two
// bottom buttons were much harder to hit than the top two: the drawn cells are
// only 44 px tall, there was an 8 px dead gap between the rows, and everything
// below the bottom row was dead too -- so a finger landing low, or a touch panel
// reading a few pixels high, missed entirely. Nothing else is tappable in this
// area while the grid is open, so the slop costs nothing.
//
// The gap between the two rows and the two columns is split down the middle, and
// the bottom row additionally claims the empty space beneath it.
#define BTL_HIT_PAD 4
// The bottom row keeps extra room downward, but not so much that it reaches the
// BACK bar below it -- the mistake made once already with BOX and CLOSE.
#define BTL_HIT_BOTTOM 6
// BACK, under the grid: the move and switch screens had no way out except
// choosing something.
// The gym list's EASY/HARD pill. It was 24 px tall, which is half a fingertip.
// Sits between the title and the first leader row. At 72 with a 44 px height it
// ran to 116 and overlapped the first row, which begins at 110 -- introduced
// when the pill was enlarged to a real tap target.
#define GYMDIF_Y 60
#define GYMDIF_H UI_TAP_MIN
#define BTL_BACK_W 190
#define BTL_BACK_H UI_TAP_MIN
#define BTL_BACK_X (233 - BTL_BACK_W / 2)
#define BTL_BACK_Y 384
#define BTL_HIT_X0(i) (BTL_CELL_X(i) - BTL_HIT_PAD)
// The far edges stop one pixel short so the four boxes TILE: the gap between
// two cells is split down the middle with no pixel left over and none shared.
#define BTL_HIT_X1(i) (BTL_CELL_X(i) + BTL_CELL_W + BTL_HIT_PAD - 1)
#define BTL_HIT_Y0(i) (BTL_CELL_Y(i) - BTL_HIT_PAD)
#define BTL_HIT_Y1(i) (BTL_CELL_Y(i) + BTL_CELL_H - 1 + \
                       ((i) / 2 ? BTL_HIT_BOTTOM : BTL_HIT_PAD))

// Which cell a point falls in, or -1. Exposed (not static) so a test can sweep
// the panel and prove there are no dead pixels between the cells -- the bug that
// made the bottom row hard to press was a gap, not a wrong rectangle.
int btlCellIndexAt(int16_t x, int16_t y);

// Used by BOTH the move grid and the switch grid. They had a copy each of the
// same rectangle test, which is exactly how two halves of one control drift.
// The switch menu's BENCH: everyone in the squad but the one fighting -- five, with
// a squad of TRAINER_TEAM_MAX (6, like the games). It was the 2 x 2 move grid with
// the fighter in it, so only three of the bench ever showed. Now 2 x 3 at the move
// cells' full width (CRABOMINABLE is 121 px even in TINY, so three columns cannot
// hold the names), and the sixth cell is BACK -- the back bar's own space is where
// the third row goes. Starts at y 258, just under the player's plate (ends 248) and
// the panel's top (254); the bottom row's corners at y 398 sit on the panel's
// chord (half-width 164 there, the grid's is 164).
#define BTL_BENCH_MAX 5
#define BTL_BENCH_COLS 2
#define BTL_BENCH_W BTL_CELL_W
#define BTL_BENCH_H UI_TAP_MIN
#define BTL_BENCH_Y0 258
#define BTL_BENCH_STEP (BTL_BENCH_H + 4)
#define BTL_BENCH_BACK BTL_BENCH_MAX                 // the cell after the last bench one
#define BTL_BENCH_X(c) (BTL_GRID_X + ((c) % BTL_BENCH_COLS) * (BTL_BENCH_W + 8))
#define BTL_BENCH_Y(c) (BTL_BENCH_Y0 + ((c) / BTL_BENCH_COLS) * BTL_BENCH_STEP)
static_assert(TRAINER_TEAM_MAX - 1 <= BTL_BENCH_MAX, "the bench grid must hold the whole squad but the one fighting");
static_assert(BTL_BENCH_Y(BTL_BENCH_BACK) + BTL_BENCH_H <= 398, "the bottom row must stay inside the round panel");

static inline bool btlCellHit(int i, int16_t x, int16_t y) {
  return x >= BTL_HIT_X0(i) && x <= BTL_HIT_X1(i) &&
         y >= BTL_HIT_Y0(i) && y <= BTL_HIT_Y1(i);
}

// THE bench, in squad order: the drawing and the taps both read it, so a cell can
// never show one creature and switch to another.
uint8_t btlBench(uint8_t *out) {         // out holds BTL_BENCH_MAX
  uint8_t n = 0;
  for (uint8_t i = 0; i < btlSquadN && n < BTL_BENCH_MAX; i++)
    if (i != btlSquadAt) out[n++] = i;
  return n;
}
// Tiles with no dead pixels: the 4 px row gap is split between the rows above and below.
static inline bool btlBenchHit(int c, int16_t x, int16_t y) {
  const int x0 = BTL_BENCH_X(c), y0 = BTL_BENCH_Y(c);
  return x >= x0 - BTL_HIT_PAD && x <= x0 + BTL_BENCH_W + BTL_HIT_PAD &&
         y >= y0 - 2 && y < y0 + BTL_BENCH_H + 2;
}
// For tests: where bench cell c is (c == BTL_BENCH_BACK is BACK).
void btlBenchCellCenter(uint8_t c, int16_t &x, int16_t &y) {
  x = (int16_t)(BTL_BENCH_X(c) + BTL_BENCH_W / 2);
  y = (int16_t)(BTL_BENCH_Y(c) + BTL_BENCH_H / 2);
}
#define TRAIN_X 73
#define TRAIN_Y 96
#define TRAIN_W 320
#define TRAIN_H 316   // 96..412: four rows, the last one FUN
#define TRAIN_ROW_H 56
#define TRAIN_ROW_GAP 8
#define TRAIN_ROWS 4
#define TRAIN_ROW_Y(i) (TRAIN_Y + 54 + (i) * (TRAIN_ROW_H + TRAIN_ROW_GAP))

// the 9 species with their own sprite in flash (fallback without SD): dex -> index
int flashIdxForDex(int16_t dex) {
  static const int8_t IDX[10] = { -1, 3, 4, 5, 0, 1, 2, 6, 7, 8 };
  return (dex >= 1 && dex <= 9) ? IDX[dex] : -1;
}

#define CX 233  // centre of the round screen
#define CY 233
// How far the watch's window (see window206.h) cuts into each side. Things that hug the
// round screen's rim are pulled in by this much so they stay on the glass; 0 on the ball.
#ifdef TP_WATCH_LAYOUT
#define EDGE_SHIFT 28
#else
#define EDGE_SHIFT 0
#endif

// The page background: the round face of the ball, or the whole glass on the watch.
static inline void fillPageBg(uint16_t c) {
#ifdef TP_WATCH_LAYOUT
  gfx->fillScreen(c);
#else
  gfx->fillCircle(CX, CY, 231, c);
#endif
}
#define PET_CY 202  // vertical centre of the sprite

static const uint16_t INK_K = 0x18C4;  // spriteColor('k')

// icon buttons following the lower arc of the round screen
// (the outer ones sit higher so they stay inside the circle)
struct Btn {
  int16_t cx, cy;
  const char *const *icon;
};
// Five across the arc: spacing tightened 62 -> 54 so the outer pair stays far
// enough in to keep its old y. Lifting them instead would have run the row into
// the ENE/HYG bars, which end at y=361 -- the buttons are 52 tall, so any centre
// above 387 overlaps them.
// Four, not five. The ball had its own icon here until it became DEFENCE's
// trainer and moved into the training menu -- at which point tapping it just
// opened the same menu the dumbbell does, two icons for one destination.
// They sit on the panel's curve: y = 406 - dx^2/729.
// What the creature is eating, remembered from the food picker so the animation
// can draw it (0 apple, 1 blueberry, 2 pear, 3 candy). Not saved.
static uint8_t eatItem = 0;

#define BTN_COUNT 5
// Referred to by NAME, never by literal index. Removing the ball icon shifted
// every index by one and drawButtons() still had `i != 2` meaning LIGHT -- which
// silently made the BATH button the one that wakes the pet.
#define BTN_FOOD  0
#define BTN_LIGHT 1
#define BTN_BATH  2
#define BTN_PLAY  3   // joy: every game, by category (training, fun, the arcade). It replaced the separate train button
#define BTN_MAP   4   // phase 28: the map left its floating spot on the right for the row
// Five round buttons 62 px apart on a shallow curve, all but the map ringed by a gauge. There is no panel behind
// them any more: the scenery runs to the bottom edge. The ring of the outer ones still lies inside the round panel
// (centre distance 192 + ring 27 < 229). Left to right: food, light, bath, joy, map.
Btn buttons[BTN_COUNT] = {
  { 109, 380, SPR_ICON_FOOD },    // eat
  { 171, 402, SPR_ICON_LIGHT },   // light
  { 233, 410, SPR_ICON_CLEAN },   // bath
  { 295, 402, SPR_ICON_PLAY },    // joy: the games
  { 357, 380, SPR_PLACE_MAP },    // the map: places to go
};
#define BTN_HALF 22  // the round tile is 20 px in radius; the gauge ring sits just outside it
#define BTN_HIT 31   // touch radius: half the spacing, so neighbours never share a tap

// egg cracks ('k' pixels over the sprite)
static const uint8_t CRACK1[][2] = { {15,8},{16,9},{15,10} };
static const uint8_t CRACK2[][2] = { {11,13},{12,14},{11,15},{20,12},{19,13},{20,14} };
// night mode stars: positions are rolled once per boot (see drawStars)
#define STAR_COUNT 40

bool wasPressed = false;
// starter choice (first game): Bulbasaur / Charmander / Squirtle, 3 rows
// The first-boot starter list is the FRONT of each region's starter array in
// dex.h -- not a copy of it. That array is also the pool a region's first egg
// is drawn from (pet.cpp rollInRegion), where Kanto's five deliberately include
// Pikachu and Eevee; the choice screen shows the canonical three and leaves the
// rest to the egg. starter_test pins the first three of every region, so
// reordering that array cannot silently change the first screen anyone sees.
#define STARTER_SHOWN 3
int16_t starterOf(uint8_t region, uint8_t i) {
  const RegionInfo &rg = REGIONS[region % REGION_COUNT];
  if (i >= rg.starterCount) i = 0;
  return rg.starters[i];
}
uint8_t starterCountShown(uint8_t region) {
  uint8_t n = REGIONS[region % REGION_COUNT].starterCount;
  return n < STARTER_SHOWN ? n : STARTER_SHOWN;
}

// First boot runs region -> starter. This is NOT persisted: a reset between the
// two lands back on the region, which is the harmless direction to fail in --
// nothing has been chosen yet, and pet.setRegion() is idempotent.
static bool starterRegionDone = false;
#define STARTER_ROW_Y 110
#define STARTER_ROW_H 70
#define STARTER_ROW_GAP 8
// evolution CTA button (centred, half the screen)
// farewell CTA button (wider: carries the name + phrase)
#define FAR_BTN_W 408
#define FAR_BTN_H 58
#define FAR_BTN_X (CX - FAR_BTN_W / 2)
#define FAR_BTN_Y 176
// the CST9217 signals touch data on the INT pin; we use it to avoid
// reading the I2C bus while the chip is asleep (that read hung for ~1s)
volatile bool gTouchIrq = false;
void IRAM_ATTR touchIsr() { gTouchIrq = true; tpTouchNotifyIsr(); }
uint32_t lastRender = 0;
// AMOLED protection: dimmed on inactivity
uint32_t lastInteract = 0;
uint32_t lastTouchAt = 0;    // a real touch, unlike lastInteract, which events also move
bool gStandbyOn = false;     // the standby clock is showing (plugged in and untouched, see standby.h)
uint32_t gSleepWakes = 0;    // light-sleep cycles since boot (STATS)
bool tourOpen = false;       // the Stadium (Tournament) is open
// Milliseconds since a stamp, never negative. loop() reads the clock once at its top and a
// touch handled later in the same pass stamps lastInteract a few ms AFTER that, so
// "now - stamp" wrapped to ~49 days: the screen dipped to its idle dim for a frame (the
// blink after every tap) and a Pokemon just woken at night dozed straight off again.
static inline uint32_t msSince(uint32_t now, uint32_t stamp) {
  int32_t d = (int32_t)(now - stamp);
  return d < 0 ? 0 : (uint32_t)d;
}
uint32_t gClockJumps = 0;    // RTC reads thrown out as glitches (STATS)
uint8_t dimStage = 0;        // 0 despierto, 1 atenuado (90s), 2 casi apagado (5min)
bool swallowGesture = false; // el toque que despierta no acciona nada
bool sliderDrag = false;     // this touch began on the volume slider
uint32_t holdStart = 0;     // pulsacion larga sobre el bicho
uint32_t confirmUntil = 0;  // dialogo "soltar?" activo hasta este millis
#define EVO_ASK_RETRY_MS 1800000UL   // 30 min until it asks again after "keep"
uint32_t evoAskAt = 0;       // the earliest moment the evolve question may come up again
uint8_t choiceKind = 0;     // dialogo de decision: 0 ninguno, 1 evolucion, 2 despedida
uint32_t choiceUntil = 0;   // se cierra solo a este millis
int16_t tX0, tY0, tXl, tYl; // gesto en curso (inicio y ultima posicion)
uint32_t tStart = 0;
bool holdFired = false;

// Boot splash: the title in the ABOUT page's logo colours, shown while the rest
// of setup() runs. Skipped after a crash restart -- the player is already inside
// a game and wants it back, not a title card.
#define SPLASH_MS 2000   // closes itself after this long
// The wordmark bitmap, pre-rendered by tools/gen_logo.py (2 bpp index image),
// centred on cy. Shared by the ABOUT page and the boot splash so they match.
void drawLogo(int cy) {
  const uint16_t pal[4] = {0, 0xFE40, 0x3A79, 0x10A8};   // clear, yellow, blue, navy
  const int x0 = CX - LOGO_W / 2, y0 = cy - LOGO_H / 2;
  for (int y = 0; y < LOGO_H; y++)
    for (int x = 0; x < LOGO_W; x++) {
      int i = y * LOGO_W + x;
      uint8_t v = (LOGO_BITS[i >> 2] >> ((i & 3) * 2)) & 3;
      if (v) gfx->fillRect(x0 + x, y0 + y, 1, 1, pal[v]);
    }
}

// Takes the dedication from untrusted text (the serial line, or the saved copy): printable ASCII only, the
// name without '|', both cut to their limits, trailing spaces dropped.
void dedSet(const char *name, const char *msg) {
  size_t j = 0;
  for (size_t i = 0; name && name[i] && j < sizeof(gDedName) - 1; i++) {
    const uint8_t c = (uint8_t)name[i];
    if (c >= 0x20 && c < 0x7F && c != '|') gDedName[j++] = (char)c;
  }
  while (j && gDedName[j - 1] == ' ') j--;
  gDedName[j] = 0;
  j = 0;
  for (size_t i = 0; msg && msg[i] && j < sizeof(gDedMsg) - 1; i++) {
    const uint8_t c = (uint8_t)msg[i];
    if (c >= 0x20 && c < 0x7F) gDedMsg[j++] = (char)c;
  }
  while (j && (gDedMsg[j - 1] == ' ' || gDedMsg[j - 1] == '|')) j--;
  gDedMsg[j] = 0;
}

void saveDedication() {
  Preferences bp;
  bp.begin("tamapoke", false);
  bp.putString("ddn", gDedName);
  bp.putString("ddm", gDedMsg);
  bp.end();
}

// The title card. With a dedication the name sits above the logo and the message (up to three lines) below
// the credit; without one it is the plain logo.
void drawSplash() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  const bool hasName = gDedName[0] != 0;
  const int cy = hasName ? CY - 24 : CY;
  drawLogo(cy);
  if (hasName) uiTextFit(UIF_BIG, CX, cy - LOGO_H / 2 - 28, gDedName, UI_INK, 1, 300);
  const int cr = cy + LOGO_H / 2 + 26;
  uiText(UIF_SMALL, CX, cr, "by Salchi", UI_INK, 1);   // the credit, one size up so it does not look thin
  if (gDedMsg[0]) {
    char buf[sizeof(gDedMsg)];
    snprintf(buf, sizeof(buf), "%s", gDedMsg);
    int row = 0;
    for (char *p = buf; p && row < 3;) {
      char *bar = strchr(p, '|');
      if (bar) *bar = 0;
      if (*p) uiTextFit(UIF_SMALL, CX, cr + 38 + row * 26, p, UI_INK, 1, 280);
      row++;
      p = bar ? bar + 1 : nullptr;
    }
  }
  gfx->flush();
}

// At night the ball makes no sound by itself. Going by the sound's cause would mean
// sorting 270 calls and missing some, so this goes by the touch: for a minute after
// one, everything sounds; otherwise nothing does. Music is never held back.
#define SOUND_TOUCH_MS 60000UL
bool soundQuietNow(uint32_t now) {
  if (msSince(now, lastTouchAt) <= SOUND_TOUCH_MS) return false;
  if (pet.quietHours()) return true;
  if (!gIdleQuiet) return false;
  // By day with "quiet when idle" on: a game or a battle is in use without a touch (the tilt games), the rest is not.
  // A menu left open or a move waiting to be learnt must not let the warnings through.
  const uint8_t s = uiCurrentScreen();
  return s != SCR_GAME && s != SCR_BATTLE && s != SCR_WIN && s != SCR_PICK && s != SCR_LAN;
}

// ---------- surviving a power cut (phase 39) ----------

uint32_t copySeq = 0;      // the newest safety copy on the card
uint8_t copySlot = 0;      // which file the next one goes to
uint32_t copyDoneAt = 0;   // millis of the last copy, 0 for none this run
uint32_t copySerial = 0;   // the save that copy holds
uint16_t copyMs = 0;       // how long it took, shown in STATS

// Reads both copies and works out where the next one goes. With cut set it also
// restores the newest, which is why this runs before the pet is loaded.
void copiesAtBoot(bool cut) {
  uint8_t *a = (uint8_t *)malloc(SAVE_COPY_CAP), *b = (uint8_t *)malloc(SAVE_COPY_CAP);
  if (!a || !b) { free(a); free(b); if (cut) saveCutClear(); return; }
  size_t an = sdCopyRead(0, a, SAVE_COPY_CAP), bn = sdCopyRead(1, b, SAVE_COPY_CAP);
  if (cut) {
    bool back = saveCopyRestore(a, an, b, bn);
    Serial.println(back ? "SAVE was cut off: restored the safety copy" : "SAVE was cut off: no usable safety copy, keeping it");
    if (!back) saveCutClear();
  }
  uint32_t seq = 0;
  int8_t newest = saveCopyNewest(a, an, b, bn, &seq);
  if (newest >= 0) { copySeq = seq; copySlot = newest ? 0 : 1; }
  free(a);
  free(b);
}

// A copy goes to the card at most every 2 minutes, when something was saved, and
// never in a game or a menu, where the pause could show.
void copyTick(uint32_t now) {
  static uint8_t *buf = nullptr;
  if (!sdReady || pet.saveSerial() == copySerial) return;
  if (copyDoneAt && now - copyDoneAt < SAVE_COPY_EVERY_MS) return;
  if (!screenOff && uiCurrentScreen() != SCR_MAIN) return;
  copyDoneAt = now ? now : 1;
  copySerial = pet.saveSerial();
  if (!buf) buf = (uint8_t *)malloc(SAVE_COPY_CAP);   // too big for internal RAM: lands in PSRAM
  if (!buf) return;
  size_t n = saveCopyPack(buf, SAVE_COPY_CAP, copySeq + 1);
  if (!n || !sdCopyWrite(copySlot, buf, n)) return;
  copySeq++;
  copySlot ^= 1;
  copyMs = (uint16_t)(millis() - now);
}

// The save area is small and a full one loses data. A console warning only: a
// child can't act on it, but the next STATS shows it long before it matters.
void nvsWarn() {
  uint16_t used = 0, total = 0;
  if (nvsUsage(&used, &total) && total && used * 100UL / total >= 85)
    Serial.printf("WARNING save area %u/%u entries\n", used, total);
}

void setup() {
#ifdef TP_BOARD_146
  boardHoldPower();   // FIRST: on battery the board turns off when PWR is let go otherwise
#endif
  Serial.setRxBufferSize(8192);  // the SD transfer arrives in 2 KB blocks
  Serial.begin(115200);
  // CRITICAL: without this, Serial.print BLOCKS the game when no serial
  // monitor is open on the host (the USB CDC TX buffer fills up
  // and nobody drains it) -> with timeout 0 the messages are dropped
  Serial.setTxTimeoutMs(0);
  Serial.printf("TamaPoke fw v%s\n", FW_VERSION);
  bootReport();   // why the last run ended, and what it was doing
  loadLang();  // saved language (ES by default)
  Wire.begin(IIC_SDA, IIC_SCL);
  // CST9217 (touch), AXP2101 (PMU) and PCF85063 (RTC) share this I2C bus.
  // Safety net for PMU/RTC (SensorLib does NOT honour this timeout on the
  // touch chip; the hang of the sleeping touch chip is solved by gating on INT, see
  // handleTouch).
  Wire.setTimeOut(50);

  // CRITICAL: power up the panel supply (BLDO1=OLED VDD 3.3V) BEFORE
  // initialising the display. If the PMU was reset (total drain), this rail
  // stays OFF and the screen looks black even though the rest of the board works.
  pmuEnablePanel();

  // QSPI a 80MHz (por defecto 40): el flush del framebuffer es el cuello de
  // botella del fps (~56ms a 40MHz). Si el panel mostrara basura, bajar a 40M.
#ifdef TP_BOARD_146
  if (!gfx->begin(40000000)) Serial.println("gfx->begin() failed");   // Waveshare's own rate for the SPD2010
#else
  if (!gfx->begin(80000000)) Serial.println("gfx->begin() fallo");
#endif
  {
    Preferences bp;
    bp.begin("tamapoke", true);
    gBright = bp.getUChar("bri", 7);
    gClock24 = bp.getUChar("h24", 0) ? 1 : 0;
    gTempF = bp.getUChar("tmf", 0) ? 1 : 0;
    gTapWake = bp.getUChar("twk", 1) ? 1 : 0;
    gIdleQuiet = bp.getUChar("iqt", 1) ? 1 : 0;
    gScreenOffSaver = bp.getUChar("sos", 1) ? 1 : 0;
    gScreenTimeout = bp.getUChar("sto", gScreenTimeout); if (gScreenTimeout >= STO_COUNT) gScreenTimeout = 0;
    gStandbyClock = bp.getUChar("sbc", gStandbyClock) ? 1 : 0;
    gDesk = bp.getUChar("dsk", 1) != 0; pet.deskMode = gDesk;
    gClassCode = bp.getUShort("cls", 0); if (gClassCode > 10000) gClassCode = 0; gClassMode = gClassCode != 0;
    gTurn = turnValid(bp.getUChar("trn", 0), GLASS_W, GLASS_H);
    gChargeSet = bp.getUChar("chg", 0); if (gChargeSet > CHARGE_MAX_MA / CHARGE_STEP_MA) gChargeSet = 0;
    { char dn[24] = "", dm[64] = ""; bp.getString("ddn", dn, sizeof(dn)); bp.getString("ddm", dm, sizeof(dm)); dedSet(dn, dm); }
    gSaverMode = bp.getUChar("bsm", BSM_AUTO); if (gSaverMode > BSM_ALWAYS) gSaverMode = BSM_AUTO;
    bp.end();
    if (gBright < 1 || gBright > 10) gBright = 7;
  }
  panel->setBrightness(gBright * 255 / 10);

  const int bootReason = (int)esp_reset_reason();
  const bool crashed = (bootReason == ESP_RST_PANIC || bootReason == ESP_RST_INT_WDT ||
                        bootReason == ESP_RST_TASK_WDT || bootReason == ESP_RST_WDT ||
                        bootReason == ESP_RST_BROWNOUT);
  const uint32_t splashAt = millis();
  if (!crashed) drawSplash();

  bool touchOk = touch.start();
  // active-low INT: fires when there is data. Gates the I2C reads (see loop)
  pinMode(TP_INT, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(TP_INT), touchIsr, FALLING);

  // Before anything loads or saves: a save cut off last time is put right first.
  const bool saveCut = saveWasCut();
  if (saveCut) { sdBegin(); copiesAtBoot(true); }
  party.begin();
  pet.begin();
  sdBegin();
  if (!saveCut) copiesAtBoot(false);
  nvsWarn();
  albumMigrate();          // phase 33: the old photos become BMPs, once
  thumbs.load();

  // real clock: apply the time it was switched off
  rtcBegin();
  batBegin();
#if defined(TP_BOARD_206) || defined(TP_LAYOUT_206)
  if (crashed && gChargeSet) { gChargeSet = 0; saveScreenOffSaver(); }   // a crash or brownout: drop the high setting
  batSetChargeMa(chargeBootMa(gChargeSet, crashed));   // always set: the PMU keeps its last value through an erase
#endif
  pwrSetup();
  imuBegin();
  const uint32_t rtcNow = rtcEpoch();
  uint32_t e = Pet::bootEpoch(rtcNow, pet.savedEpoch());
  if (e != rtcNow) {               // blank or behind: carry on from the last saved time
    rtcSetEpoch(e);
    Serial.println("RTC lost the time: resuming from the save, no offline progression this time");
  }
  pet.syncClock(e);
  wifiBegin();     // the real time comes back from the internet a little later

  audioBegin();  // ES8311 + I2S + amplifier (plays a boot jingle)

  lastInteract = millis();

  // hold the splash for its full time even if setup() finished sooner
  if (!crashed) {
    uint32_t used = millis() - splashAt;
    const uint32_t hold = (gDedName[0] || gDedMsg[0]) ? 3000 : SPLASH_MS;   // a dedication gets a second more to read
    if (used < hold) delay(hold - used);
  }
}

// loads/unloads the SD sprite when the species changes
void ensureMon() {
  const bool megaNow = pet.megaActive();
  if (pet.speciesId == monFor && monShinyFor == pet.shiny && monMegaFor == megaNow && !sdDirty) return;
  sdDirty = false;
  // a Mega Evolution starting or ending: the blink shows the form it leaves, then the new one
  if (pet.speciesId == monFor && monMegaFor != megaNow && pet.evolving()) evoPmd.load(monFor, monShinyFor, monMegaFor);
  monFor = pet.speciesId;
  monShinyFor = pet.shiny;
  monMegaFor = megaNow;
  mon.unload();
  pmd.unload();
  beh.x = beh.targetX = 233;
  beh.mode = 0;
  beh.until = 0;
  if (pet.speciesId >= 1 && pet.speciesId <= DEX_COUNT) {
    if (megaNow) pmd.load(pet.speciesId, false, true);   // the Mega form
    if (!pmd.loaded) pmd.load(pet.speciesId, pet.shiny);          // primary: PMD
    if (!pmd.loaded) mon.load(pet.speciesId, pet.shiny);  // fallback: B/W
  }
}

void loop() {
  uint32_t now = millis();
  pet.update(now);

  // Steps are sampled on every pass, screen on or off: a board in a pocket is
  // the case this exists for. A render frame is ~100 ms, so samples arrive
  // unevenly; StepDetector takes the timestamp and does not care.
  static StepDetector stepper;
  static float acc[IMU_BATCH_MAX * 3];
  static uint32_t accMs[IMU_BATCH_MAX];
  uint8_t na = imuReadBatch(acc, accMs, IMU_BATCH_MAX);   // phase 36: every sample since the last pass
  if (na) {
    uint32_t got = 0;
    for (uint8_t i = 0; i < na; i++) {               // oldest first, each with the time it was read
      got += stepper.feed(acc[i * 3], acc[i * 3 + 1], acc[i * 3 + 2], accMs[i]);
      gMotion.feed(acc[i * 3], acc[i * 3 + 1], acc[i * 3 + 2], accMs[i]);   // a swing or a shake, beside the step count
    }
    if (got) {
      pet.addSteps(got);
      gWalkRun = (gLastStepMs && now - gLastStepMs < 1500) ? (uint8_t)min(250, (int)gWalkRun + (int)got) : (uint8_t)min(250, (int)got);
      gLastStepMs = now;
    }
    { float tx, ty; turnVec(turnValid(gTurn, GLASS_W, GLASS_H), -acc[(na - 1) * 3], acc[(na - 1) * 3 + 1], tx, ty); gAccX = -tx; gAccY = ty; }   // X grows to the left of the panel
    gAccZ = acc[(na - 1) * 3 + 2];
    gAccFresh = true;                                // the tilt games read the last sample
    if (gMotion.takeShake()) shakeToPlay(now);
  }

  // The link is pumped here rather than from the LAN screen, because it has to
  // keep running through the battle too: linkNowPoll() drains what the radio
  // parked on the WiFi task, and tick() is what resends a lost packet and gives
  // up on a peer that has gone quiet.
  if (lan.live()) {
    linkNowPoll();
    lan.tick(now);
  }
  wifiTick(now, lan.live() || linkNowUp());
  {
    uint32_t le;
    if (wifiTakeTime(&le)) {
      uint32_t cur = rtcEpoch();
      // without catch-up, like TIME: after a blank RTC the gap is months of nothing
      if (!cur || (cur > le ? cur - le : le - cur) > 60) { rtcSetEpoch(le); pet.setClock(le, true); }
    }
    static uint32_t nyToastDay = 0;
    uint32_t day = pet.lastSeenEpoch / 86400;
    if (weatherShown(now) == WX_SNOW_NY && day != nyToastDay) { nyToastDay = day; fpShowToast(S_NY_SNOW, UI_BAR_OK); }
  }

  // No evolve button: a Pokemon simply grows up when its time comes, on the main
  // screen with the screen on, so the player sees the change. canEvolveNow is
  // false while asleep, so it happens on waking.
  // With "Ask me" (Settings > Mode) it asks instead, and asks again after EVO_ASK_RETRY_MS if the answer was keep
  // or nobody answered, so a stray tap on "keep" cannot hold a creature back for good.
  if (pet.canEvolveNow() && !screenOff && !choiceKind && !confirmUntil && !gameOpen &&
      uiCurrentScreen() == SCR_MAIN && !pet.evolving()) {
    if (pet.evoAsk) {
      if (timeUp(now, evoAskAt)) { choiceKind = 4; choiceUntil = now + 20000; evoAskAt = now + EVO_ASK_RETRY_MS; sfxPlay(SFX_HEART); }
    } else {
      int16_t old = pet.speciesId; pet.evolve(); evoPmd.load(old, pet.shiny);
      audioCry(pet.speciesId);
    }
  }
  // gloomy warning when the creature is about to run away from neglect
  static bool wasRunReady = false;
  bool runReady = pet.canRunawayNow();
  if (runReady && !wasRunReady) sfxPlay(SFX_DENY);
  wasRunReady = runReady;

  handleTouch();
  handleSerial();
  ensureMon();
  audioSetQuiet(gClassMode || soundQuietNow(now));

  // A sprite pack can arrive long after the card was mounted: the web installer
  // streams it over PUT into the FIRMWARE THAT IS ALREADY RUNNING. gRegionArt was
  // computed once in sdBegin(), so without this the region a player just spent ten
  // minutes downloading stayed greyed out reading NEEDS PACK until they rebooted --
  // indistinguishable, from the player's side, from the download having failed.
  // Quietly, because the host is still parsing this serial stream.
  if (sdArtDirty) {
    sdArtDirty = false;
    sdScanRegionArt(false);
    gScenery.forgetFailures();
    gPainted.forget();          // a painted picture may have just arrived
  }

  // A farewell or release just finished: the creature is waiting for a slot.
  // With room it simply joins; with a full party the player is taken straight
  // to the party screen to choose who it replaces, or to let it go.
  // one a day: only when nothing is open, so nobody changes in the middle of a game or a battle
  if (!partyPick && (screenOff || uiCurrentScreen() == SCR_MAIN)) pet.dailyStep();
  if (pet.endedKind != CER_NONE && !partyPick) {
    // party first, then the box; only a full box makes it your choice. One-a-day goes straight to the box.
    const bool toBox = pet.endedToBox;
    pet.endedToBox = false;
    if ((!toBox && party.add(pet.endedMon)) || party.boxAdd(pet.endedMon)) {
      snprintf(partyBannerName, sizeof(partyBannerName), "%s",
               pet.endedMon.nick[0] ? pet.endedMon.nick : DEX_TBL[pet.endedMon.dex].name);
      partyBannerUntil = now + 3500;
      pet.endedKind = CER_NONE;
      sfxPlay(SFX_MEDAL);
    } else {
      partyPick = true;
      partyOpen = true;
      menuOpen = false;
    }
  }

  // short press of PWR: screen on/off
  static uint32_t lastPwr = 0;
  if (now - lastPwr > 250) {
    lastPwr = now;
    if (pwrShortPressed()) {
      screenOff = !screenOff;
      pet.setScreenOff(screenOff);   // asleep only if it is also night
      if (!screenOff) lastInteract = now;
    }
#ifdef TP_BOARD_146
    // No PMU to cut the power on a long press: the firmware does it, after saving.
    if (pwrOffRequested()) {
      Serial.println("PWR held: saving and powering off");
      pet.saveNow();
      delay(100);
      batPowerOff();
    }
#endif
  }

  // Battery nearly flat (smoothed voltage under 3.30 V for 30 s, not charging): save the pet and
  // power off cleanly instead of letting the PMU cut the power mid-save.
  if (batShouldShutdown()) {
    Serial.println("battery low: saving and powering off");
    pet.saveNow();
    delay(100);
    batPowerOff();
  }

  // Plugged in and left alone: the standby clock after 90 s, and after 10 min it sees to its own
  // needs. On battery neither happens.
  {
    const bool usb = usbPresent();
    const uint32_t idle = msSince(now, lastInteract);
    StandbyCtx sc = { usb, !screenOff, uiCurrentScreen() == SCR_MAIN || (gDesk && uiCurrentScreen() == SCR_LEARN),   // on a desk a move to learn waits
                      pet.ceremony || pet.evolving() || alarmRinging || pet.awaitingStarter() ||
                      pet.isEgg() || (pet.hasLearnOffer() && !gDesk),
                      idle };
    DeskCtx dc = { gDesk, usb, !screenOff, uiCurrentScreen() == SCR_MAIN || uiCurrentScreen() == SCR_LEARN,
                   pet.ceremony || pet.evolving() || alarmRinging || pet.awaitingStarter(), sceneHour(), idle };
    gStandbyOn = gStandbyClock && standbyDue(sc);     // the clock first, on a desk too: the pet stays in view if it is switched off
    gDeskOn = !gStandbyOn && deskDue(dc);
    if (gDeskOn) { int sx, sy; standbyShift(pet.lastSeenEpoch / 60, sx, sy); gShiftX = (int8_t)sx; gShiftY = (int8_t)sy; }   // nothing stays lit in one place
    else gShiftX = gShiftY = 0;
    pet.setPlugged(selfCareDue(usb, idle));

    // On battery and untouched the screen goes off by itself, like a short PWR press (the steps
    // keep counting, and the 80 MHz / light sleep saver follows). Games, alarms, music, ceremonies,
    // Wi-Fi and link games keep it on.
    const bool busy = gameOpen || alarmRinging || audioMusicNow() != MUS_NONE || pet.ceremony ||
                      pet.evolving() || wifiBusy() || lan.live() || linkNowUp();
    const ScreenTimeoutCtx tc = { usb, screenOff, busy, idle, gScreenTimeout, gPowerLevel };
    if (screenTimeoutDue(tc)) {
      screenOff = true;
      pet.setScreenOff(true);
    }
  }

  powerTick(now);
  updateBrightness(now);

  // a holiday gift, handed over once on the day
  static uint32_t lastGiftCheck = 0;
  if (now - lastGiftCheck > 20000 && uiCurrentScreen() == SCR_MAIN && !screenOff) {
    lastGiftCheck = now;
    checkHolidayGift();
    if (pet.claimBirthday()) { photoPending = true; sfxPlay(SFX_VICTORY); fpShowToast(pet.birthdayMonths() % 12 == 0 ? S_ANNIVERSARY : S_HAPPY_BIRTHDAY, UI_BAR_OK); }
    else if (uint8_t ev = pet.claimFestivalTreat()) {
      sfxPlay(SFX_MEDAL);
      fpShowToast(ev == EVENT_HALLOWEEN ? S_HALLOWEEN_TREAT : ev == EVENT_WINTER ? S_WINTER_TREAT : S_FESTIVAL_TREAT, UI_BAR_OK);
    }
  }
  if (pet.wishGrantedFlash) { pet.wishGrantedFlash = false; sfxPlay(SFX_MEDAL); fpShowToast(S_WISH_DONE, UI_BAR_OK); }
  if (pet.jobDoneFlash) { pet.jobDoneFlash = false; sfxPlay(SFX_MEDAL); fpShowToast(S_JOB_DONE, UI_BAR_OK); }
  if (pet.questDoneFlash) { pet.questDoneFlash = false; photoPending = true; sfxPlay(SFX_VICTORY); fpShowToast(S_QUEST_DONE, UI_BAR_OK); }
  if (pet.walkPrizeGain && !screenOff && uiCurrentScreen() == SCR_MAIN) {   // waits to be seen
    sfxPlay(SFX_MEDAL);
    fpShowToast(S_WALK_PRIZE_FMT, UI_BAR_OK);
    snprintf(fpToastText, sizeof(fpToastText), T(S_WALK_PRIZE_FMT), walkRankName(pet.walkRank()), (unsigned)pet.walkPrizeGain);
    pet.walkPrizeGain = 0;
  }
  pet.claimStepGoals();   // one held back by an egg or a ceremony pays once it is over
  if (pet.stepGoalNew && !screenOff && uiCurrentScreen() == SCR_MAIN && !timeOn(now, fpToastUntil)) {
    static const StrId GOAL_TOAST[STEP_GOALS] = { S_GOAL_SNACK, S_GOAL_WALK, S_GOAL_STRONG };
    for (uint8_t i = 0; i < STEP_GOALS; i++) {   // one at a time, smallest first
      if (!(pet.stepGoalNew & (1 << i))) continue;
      pet.stepGoalNew &= ~(1 << i);
      sfxPlay(i == STEP_GOALS - 1 ? SFX_MEDAL : SFX_HEART);
      fpShowToast(GOAL_TOAST[i], UI_BAR_OK);
      break;
    }
  }
  if (pet.tripBackFlash && !screenOff && uiCurrentScreen() == SCR_MAIN) { pet.tripBackFlash = false; sfxPlay(SFX_MEDAL); }
  if (pet.wildEarned && !pet.stepGoalNew && !screenOff && uiCurrentScreen() == SCR_MAIN && !timeOn(now, fpToastUntil)) {
    pet.wildEarned = false;
    sfxPlay(SFX_HEART);
    fpShowToast(S_WILD_EARNED, UI_BAR_OK);
  }
  if (pet.findNew && !pet.stepGoalNew && !pet.wildEarned && !screenOff && uiCurrentScreen() == SCR_MAIN && !timeOn(now, fpToastUntil)) {
    pet.findNew = 0;                          // several found at once: the last one is told
    sfxPlay(SFX_HEART);
    walkFindToast();
  }
  if (pet.needBeepDue(now)) sfxPlay(SFX_NEED);
  // a trophy reached is announced on the main screen; homework ends on time
  static uint32_t lastTrophyCheck = 0;
  if (now - lastTrophyCheck > 5000 && uiCurrentScreen() == SCR_MAIN && !screenOff) {
    lastTrophyCheck = now;
    checkTrophyToast();
    gymReadyToast();
  }
  studyTick();
  alarmTick();
  placeMusicTick();
  {                                         // an evolution: a photo of the new look
    static int16_t seenSpecies = -1;
    if (!pet.isEgg() && seenSpecies >= 0 && pet.speciesId != seenSpecies && !pet.evolving()) { if (!gSwapNoPhoto) photoPending = true; gSwapNoPhoto = false; }
    if (!pet.evolving()) { seenSpecies = pet.isEgg() ? -1 : pet.speciesId; gSwapNoPhoto = false; }
  }

  // Fun Pack: nobody has touched it for a while in the evening and the screen
  // is still on -- it nods off with the light on (Pet::dozeOff checks the hour)
  if (!screenOff && !pet.sleeping && uiCurrentScreen() == SCR_MAIN &&
      msSince(now, lastInteract) > DOZE_IDLE_MS)
    pet.dozeOff();

  // flush the periodic autosave ONLY with the screen dimmed/off or
  // asleep: the NVS write freezes both cores for ~1s (flash cache off),
  // and there is no animation to cut or finger waiting for a response here. With 90s
  // of inactivity the screen already dims, so it flushes right away; active
  // use persists anyway through the saves of each action (eat/play/...).
  if (pet.savePending() && (screenOff || dimStage >= 1 || pet.sleeping)) {
    pet.flushSave();
  }
  copyTick(now);

  // records the real time every 30 s (persisted on every game save). A read that
  // does not match where the clock should be by now (one bad I2C read made
  // "today" jump and restart the step count) is read again; a jump is believed
  // only when two reads in a row agree. Real changes -- a Wi-Fi sync, TIME --
  // set lastSeenEpoch themselves.
  static uint32_t lastClock = 0;
  if (now - lastClock > 30000) {
    uint32_t elapsed = (now - lastClock) / 1000;
    lastClock = now;
    uint32_t e = rtcEpoch();
    if (e) {
      uint32_t want = pet.lastSeenEpoch ? pet.lastSeenEpoch + elapsed : e;
      uint32_t off = e > want ? e - want : want - e;
      if (off > 120) {
        uint32_t e2 = rtcEpoch();
        uint32_t agree = e2 > e ? e2 - e : e - e2;
        if (!e2 || agree > 5) { gClockJumps++; e = 0; }   // two reads that disagree: neither is believed
      }
      if (e) pet.lastSeenEpoch = e;
    }
  }

  // health heartbeat every 5 min (for the soak test; discarded when no monitor)
  static uint32_t lastHealth = 0;
  if (now - lastHealth > 300000) {
    lastHealth = now;
    Serial.printf("HEALTH up=%lus heap=%u min=%u\n", (unsigned long)(now / 1000),
                  ESP.getFreeHeap(), ESP.getMinFreeHeap());
    nvsWarn();
  }

  // Nothing is drawn with the screen off: redrawing a dark panel was most of the
  // CPU time. lastRender stands still, so the first pass after waking draws at
  // once, and whatever finishes on a frame (a bath, the broom) finishes then.
  // 85 ms in game/bag: safe margin so the redraw does not step on the DMA
  // send of the previous frame (at 40-65 ms it overlapped and caused black flashes; with
  // large sprites drawing takes longer, so a cushion is left)
  static uint32_t lastTimerSweep = 0;
  if (now - lastTimerSweep >= 60000) { lastTimerSweep = now; sweepOldTimers(now); }
  uint32_t renderGap = (gameOpen || sackOpen || spdOpen || fpOpen || scrubOpen || placeScene) ? 85 : 100;
  // Nobody is watching a clock or a dimmed pet screen: draw it at 2-3 frames a second, not 10.
  if (gStandbyOn) renderGap = 500;
  else if (dimStage >= 1 && !gDeskOn && uiCurrentScreen() == SCR_MAIN) renderGap = 300;
  renderGap = powerRenderGap(gPowerLevel, renderGap);
  if (!screenOff && now - lastRender >= renderGap) {
    lastRender = now;
    render();
    // The gap counts from the START of a frame, so a slow frame (the big sprite while
    // scrubbing) left almost none before the next one began painting over the buffer
    // the previous flush was still sending: the screen flickered. Keep 55 ms clear.
    uint32_t end = millis();
    // A turned picture takes about 25 ms more to send, but it leaves from its own strip and is all out when
    // flush() returns, so it needs less of that pause: the pace stays the same.
    const uint32_t clear = turnValid(gTurn, GLASS_W, GLASS_H) ? 30 : 55;
    if (end - now > renderGap - clear) lastRender = end - (renderGap - clear);
  }
  // Screen-off power saver. With the screen dark nothing needs the loop at 1 kHz: the
  // accelerometer task keeps its own 10 ms poll and its 128-sample queue (~2 s), so the
  // loop can sleep 40 ms a pass and the chip can run at 80 MHz, and steps still count
  // the same. Back to full speed the moment the screen is on, or a link game is live.
  static uint8_t cpuMhz = 0;
  const bool onBattery = !usbPresent();
  const bool saver = screenOff && gScreenOffSaver && !lan.live() && !linkNowUp();
  // On battery with the screen off the sensor stores the step samples itself (its FIFO), so the poll
  // task rests and the chip can sleep; if that cannot be set up it stays on the poll task.
  if (saver && onBattery) { if (!imuFifoActive()) imuFifoEnter(); }
  else if (imuFifoActive()) imuFifoExit();
  const uint8_t wantMhz = saver ? 80 : (screenOff ? 240 : powerCpuMhz(gPowerLevel, dimStage));
  if (wantMhz != cpuMhz) { setCpuFrequencyMhz(wantMhz); cpuMhz = wantMhz; }
  const SleepCtx sc = { screenOff, gScreenOffSaver != 0, onBattery, imuFifoActive(),
                        wifiBusy(), lan.live() || linkNowUp(), audioMusicNow() != MUS_NONE, alarmRinging };
  if (lightSleepAllowed(sc) && !(gTapWake && digitalRead(TP_INT) == LOW)) {
    // Light sleep: wakes by the timer (the step samples wait in the sensor, PWR is polled) or, with
    // tap-to-wake on, by the touch line. Never on USB (see lightSleepAllowed), so the serial port
    // and the installer are untouched.
    esp_sleep_enable_timer_wakeup((uint64_t)LIGHT_SLEEP_MS * 1000);
    if (gTapWake) {
      gpio_wakeup_enable((gpio_num_t)TP_INT, GPIO_INTR_LOW_LEVEL);
      esp_sleep_enable_gpio_wakeup();
    }
#ifdef TP_BOARD_146
    // PWR is a plain button here, read by a timer that does not run in light sleep: wake for it.
    gpio_wakeup_enable((gpio_num_t)PWR_KEY, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
#endif
    esp_light_sleep_start();
#ifdef TP_BOARD_146
    gpio_wakeup_disable((gpio_num_t)PWR_KEY);
#endif
    if (gTapWake) {
      gpio_wakeup_disable((gpio_num_t)TP_INT);
      gpio_set_intr_type((gpio_num_t)TP_INT, GPIO_INTR_NEGEDGE);   // back to the edge interrupt
      if (digitalRead(TP_INT) == LOW) gTouchIrq = true;            // a touch that already pulled the line
    }
    gSleepWakes++;
    return;
  }
  delay(saver ? 40 : (screenOff ? 1 : powerLoopDelayMs(gPowerLevel, dimStage)));   // the other tasks get a turn on every pass
}

// The battery saver level (checked every 5 s) and the power log (a sample every two minutes while on battery).
static uint8_t powerState() {
  if (screenOff) return PST_OFF;
  if (gStandbyOn) return PST_STANDBY;
  return dimStage >= 1 ? PST_DIM : PST_AWAKE;
}
void powerTick(uint32_t now) {
  static uint32_t lastCheck = 0, lastLog = 0;
  if (lastCheck && now - lastCheck < 5000) return;
  lastCheck = now;
  const int pct = batPercent();
  const bool usb = usbPresent();
  const uint8_t lv = powerLevel(pct, usb, gSaverMode, gPowerLevel);
  if (lv != gPowerLevel) { gPowerLevel = lv; Serial.printf("POWER level=%u pct=%d usb=%d\n", (unsigned)lv, pct, usb); }
  if (!usb && pct >= 0 && (!lastLog || now - lastLog >= POWERLOG_EVERY_S * 1000UL)) {
    lastLog = now;
    gPowerLog.add(now / 1000, (uint16_t)batSmoothMv(), (uint8_t)pct, powerState());
  }
}

// brightness according to sleep + inactivity (AMOLED protection)
void updateBrightness(uint32_t now) {
  // visible events wake the screen by themselves
  if (pet.evolving() || pet.ceremony || pet.eating() || pet.showHeart()) {
    lastInteract = now;
  }
  uint32_t idle = msSince(now, lastInteract);
  dimStage = (idle > powerDimMs(gPowerLevel, 2)) ? 2 : (idle > powerDimMs(gPowerLevel, 1)) ? 1 : 0;
  // the player's level (1..10) sets the awake brightness; the sleep and idle
  // dim levels below it only ever go DOWN from it, never above
  uint8_t base = (uint8_t)(gBright * 255 / 10);
#ifdef TP_BOARD_206
  // With the screen off the panel is really switched off (not just dimmed to 0) and the touch task looks at
  // its line less often: together they roughly halve the watch's drain with the screen off.
  static bool panelOff = false;
  static bool brightDirty = false;
  if (screenOff != panelOff) {
    panelOff = screenOff;
    if (panelOff) { panel->setBrightness(0); panel->displayOff(); }
    else { panel->displayOn(); brightDirty = true; }   // the brightness is written again below
  }
  gTpTouchWaitMs = screenOff ? 200 : 40;
#endif
  uint8_t target = pet.sleeping ? 25 : base;
  if (dimStage == 1) target = pet.sleeping ? 10 : (base < 60 ? base : 60);
  else if (dimStage == 2) target = gStandbyOn ? (base < 60 ? base : 60) : 8;   // the clock stays readable
  if (gDeskOn) target = pet.sleeping ? 25 : (base < DESK_BRIGHT_MAX ? base : DESK_BRIGHT_MAX);   // kinder to a panel lit all day
  target = powerBrightCap(gPowerLevel, target);
  if (screenOff) target = 0;
  static uint8_t current = 255;
#ifdef TP_BOARD_206
  if (panelOff) return;   // nothing to set while the panel is switched off
  if (brightDirty) { brightDirty = false; current = (uint8_t)(target + 1); }   // force the write
#endif
  if (target != current) {
    current = target;
    panel->setBrightness(target);
  }
}

// ---------- serial console (SD provisioning + debugging) ----------

// The values are what dex.h stores in `DexEntry::biome` (see TYPE_BIOME in
// tools/gen_dex.py): append new ones, never reorder.
enum Biome : uint8_t {
  BIOME_MEADOW, BIOME_BEACH, BIOME_FOREST, BIOME_VOLCANO, BIOME_MOUNTAIN, BIOME_SNOW, BIOME_GRAVEYARD,
  BIOME_COUNT
};

// Debug override set by the BIOME console command; -1 = follow the species.
// Not saved, so a reboot clears it.
static int8_t gBiomeOverride = -1;

void handleSerial() {
  if (!Serial.available()) return;
  String line = Serial.readStringUntil('\n');
  line.trim();
  if (line.length() == 0) return;
  if (sdSerialCommand(line)) return;

  if (line == "HATCH") {
    pet.eggTap(); pet.eggTap(); pet.eggTap();
    Serial.println("DONE");
  } else if (line.startsWith("SPEC ")) {
    int n = line.substring(5).toInt();
    if (n >= 1 && n <= DEX_COUNT) {
      pet.prevSpeciesId = pet.speciesId;
      pet.speciesId = n;
      Serial.printf("species #%d %s\n", n, DEX_TBL[n].name);
    }
    Serial.println("DONE");
  } else if (line.startsWith("BIOME ")) {
    int n = line.substring(6).toInt();
    if (n >= 0 && n < BIOME_COUNT) {
      gBiomeOverride = (int8_t)n;
      Serial.printf("biome %d\n", n);
    }
    Serial.println("DONE");
  } else if (line.startsWith("LVL ")) {
    // level() is 1 + age/rate, so the age for level N is (N-1) rates -- this
    // used to set N and hand back N+1, which is a poor thing for a command
    // named LVL to do when it is what every balance check is anchored on.
    long want = line.substring(4).toInt();
    if (want < 1) want = 1;
    if (want > MAX_LEVEL) want = MAX_LEVEL;
    pet.ageMinutes = (uint32_t)(want - 1) * MINUTES_PER_LEVEL;
    pet.saveNow();
    Serial.printf("lvl=%u\n", pet.level());
  } else if (line == "IMULOG" || line == "IMUFIFO") {
    // IMULOG: 4 s of what the accelerometer delivers -- samples per pass, the
    // magnitude's spread, and how many steps a fresh detector would count.
    // Leave the ball still for a phantom-step check, or walk with it.
    static float buf[IMU_BATCH_MAX * 3];
    static uint32_t bms[IMU_BATCH_MAX];
    // IMUFIFO: the same, with the sensor's own FIFO as the source (what the screen-off saver uses on
    // battery): the poll task rests for these 4 s, so a walk now is counted here, not in the game.
    const bool viaFifo = (line == "IMUFIFO") && imuFifoEnter();
    StepDetector sd;
    uint32_t t0 = millis(), passes = 0, n = 0, steps = 0, maxBatch = 0, drop0 = imuDroppedCount();
    float mn = 99.0f, mx = 0.0f, sum = 0.0f, sum2 = 0.0f;
    Serial.printf("imu fifo=%d via_sensor_fifo=%d\n", imuFifoOn(), viaFifo);
    while (millis() - t0 < 4000) {
      uint8_t k = imuReadBatch(buf, bms, IMU_BATCH_MAX);
      passes++;
      if (k > maxBatch) maxBatch = k;
      if (passes <= 16 && k) {   // the first batches one by one: a start-up transient shows here
        float bm = 0, bl = 99, bh = 0;
        for (uint8_t i = 0; i < k; i++) { float m = sqrtf(buf[i*3]*buf[i*3] + buf[i*3+1]*buf[i*3+1] + buf[i*3+2]*buf[i*3+2]); bm += m; if (m < bl) bl = m; if (m > bh) bh = m; }
        Serial.printf("b%lu k=%u t=%lu |a| mean=%.3f min=%.3f max=%.3f last=%.3f %.3f %.3f\n", (unsigned long)passes, k, (unsigned long)(bms[k-1] - t0), bm / k, bl, bh, buf[(k-1)*3], buf[(k-1)*3+1], buf[(k-1)*3+2]);
      }
      for (uint8_t i = 0; i < k; i++) {
        float x = buf[i * 3], y = buf[i * 3 + 1], z = buf[i * 3 + 2];
        float m = sqrtf(x * x + y * y + z * z);
        if (m < mn) mn = m;
        if (m > mx) mx = m;
        sum += m; sum2 += m * m;
        if (n < 6) Serial.printf("s%lu %.3f %.3f %.3f |%.3f|\n", (unsigned long)n, x, y, z, m);
        steps += sd.feed(x, y, z, bms[i]);
        n++;
      }
      delay(100);
    }
    float mean = n ? sum / n : 0, sd2 = n ? sum2 / n - mean * mean : 0;
    if (viaFifo) imuFifoExit();
    Serial.printf("passes=%lu samples=%lu per_s=%.1f maxbatch=%lu dropped=%lu mag mean=%.4f sd=%.4f min=%.3f max=%.3f steps=%lu\n",
                  (unsigned long)passes, (unsigned long)n, n / 4.0f, (unsigned long)maxBatch, (unsigned long)(imuDroppedCount() - drop0),
                  mean, sd2 > 0 ? sqrtf(sd2) : 0.0f, mn, mx, (unsigned long)steps);
    Serial.println("DONE");
  } else if (line.startsWith("STEPS ")) {
    // STEPS <n>: sets today's step count, to see the plate without a walk
    long want = line.substring(6).toInt();
    if (want < 0) want = 0;
    if (want > STEP_MAX) want = STEP_MAX;
    pet.setStepsToday((uint32_t)want);
    pet.saveNow();
    Serial.printf("steps=%lu\n", (unsigned long)pet.stepsToday());
  } else if (line.startsWith("ENE ")) {
    // ENE <0-100>: sets energy, e.g. to clear the >= 40 evolution gate
    long want = line.substring(4).toInt();
    if (want < 0) want = 0;
    if (want > 100) want = 100;
    pet.energy = (uint8_t)want;
    pet.saveNow();
    Serial.printf("ene=%u\n", pet.energy);
  } else if (line == "FIND") {
    // FIND: the walk finds something now, as if 500 more steps were walked (not
    // counted against the day's ten), to check the item and its announcement.
    pet.walkFind((uint8_t)random(100), (uint8_t)random(256));
    pet.saveNow();
    Serial.printf("found kind=%u what=%u\n", pet.findKind, pet.findWhat);
  } else if (line == "POOP" || line.startsWith("POOP ")) {
    // POOP [n]: leaves n piles on the screen (default 1, max 3), for checking
    // how they draw. Same family as MISS / IV / TR.
    long n = line.length() > 5 ? line.substring(5).toInt() : 1;
    if (n < 0) n = 0;
    if (n > 3) n = 3;
    pet.poops = (uint8_t)n;
    pet.saveNow();
    Serial.printf("poops=%u\n", pet.poops);
  } else if (line.startsWith("MISS ")) {
    // MISS <n>: sets the care mistakes -- the miss= on STATS.
    // Each one pushes every evolution threshold up a level, so a creature that
    // was neglected early evolves late; MISS 0 forgives that. Its sibling
    // commands are IV, TR and LVL.
    long m = line.substring(5).toInt();
    if (m < 0) m = 0;
    if (m > 255) m = 255;
    pet.careMistakes = (uint8_t)m;
    pet.saveNow();
    Serial.printf("miss=%u\n", pet.careMistakes);
  } else if (line.startsWith("TR ")) {
    // TR <atk> <def> <spe>: sets the TRAINING (this game's EVs), for testing a
    // fully-raised creature without playing the minigames for an hour. Each is
    // clamped to trMaxFor(iv), the same IV-bound ceiling the games enforce, so
    // this cannot produce a creature the player could not have raised.
    int v[3] = { 0, 0, 0 };
    int n = sscanf(line.c_str() + 3, "%d %d %d", &v[0], &v[1], &v[2]);
    if (n >= 1) {
      int a = v[0], d = (n >= 2) ? v[1] : v[0], e = (n >= 3) ? v[2] : v[0];
      pet.trAtk = (uint8_t)(a < 0 ? 0 : (a > pet.trMaxAtk() ? pet.trMaxAtk() : a));
      pet.trDef = (uint8_t)(d < 0 ? 0 : (d > pet.trMaxDef() ? pet.trMaxDef() : d));
      pet.trSpe = (uint8_t)(e < 0 ? 0 : (e > pet.trMaxSpe() ? pet.trMaxSpe() : e));
      pet.saveNow();
    }
    Serial.printf("tr=%u/%u/%u max=%u/%u/%u\n", pet.trAtk, pet.trDef, pet.trSpe,
                  pet.trMaxAtk(), pet.trMaxDef(), pet.trMaxSpe());
  } else if (line.startsWith("IV ")) {
    // IV <atk> <def> <spe> <hp>: sets the individual values (testing).
    // "IV 31 31 31 31" shows the ceiling; "IV 8 8 8 8" the floor.
    int v[4] = { 16, 16, 16, 16 };
    int n = sscanf(line.c_str() + 3, "%d %d %d %d", &v[0], &v[1], &v[2], &v[3]);
    if (n >= 1) {
      for (int i = 0; i < 4; i++) v[i] = v[i] < 0 ? 0 : (v[i] > 31 ? 31 : v[i]);
      pet.ivAtk = v[0];
      pet.ivDef = (n >= 2) ? v[1] : v[0];
      pet.ivSpe = (n >= 3) ? v[2] : v[0];
      pet.ivHp = (n >= 4) ? v[3] : v[0];
      if (pet.trAtk > pet.trMaxAtk()) pet.trAtk = pet.trMaxAtk();
      if (pet.trDef > pet.trMaxDef()) pet.trDef = pet.trMaxDef();
      if (pet.trSpe > pet.trMaxSpe()) pet.trSpe = pet.trMaxSpe();
    }
    pet.saveNow();   // IV used to change RAM only and never write
    Serial.printf("iv=%u/%u/%u/%u max=%u/%u/%u\n", pet.ivAtk, pet.ivDef,
                  pet.ivSpe, pet.ivHp, pet.trMaxAtk(), pet.trMaxDef(), pet.trMaxSpe());
    Serial.println("DONE");
  } else if (line.startsWith("TIME ")) {
    uint32_t e = (uint32_t)line.substring(5).toInt();
    rtcSetEpoch(e);
    pet.setClock(e);
    Serial.printf("rtc=%u\n", rtcEpoch());
    Serial.println("DONE");
  } else if (line.startsWith("WIFI ")) {     // WIFI <ssid><TAB><password>
    String rest = line.substring(5);
    int tab = rest.indexOf('\t');
    String ssid = tab >= 0 ? rest.substring(0, tab) : rest;
    String pass = tab >= 0 ? rest.substring(tab + 1) : String("");
    if (ssid.length() == 0 || ssid.length() > 32 || pass.length() > 64) Serial.println("ERR");
    else { wifiSetNetwork(ssid.c_str(), pass.c_str()); Serial.printf("wifi=%s\n", wifiNetwork()); Serial.println("DONE"); }
  } else if (line == "WIFIOFF") {
    wifiForget();
    Serial.println("DONE");
  } else if (line.startsWith("NYSNOW ")) {   // NYSNOW 1 / 0
    wifiSetNySnow(line.substring(7).toInt() != 0);
    Serial.println("DONE");
  } else if (line == "WIFISCAN") {
    if (lan.live() || linkNowUp()) Serial.println("scan: the battle link has the radio");
    else wifiScanPrint();
    Serial.println("DONE");
  } else if (line == "WIFISYNC") {
    wifiSyncNow();
    Serial.println("DONE");
  } else if (line.startsWith("TZ ")) {        // minutes east of UTC
    wifiSetTz((int16_t)line.substring(3).toInt());
    Serial.println("DONE");
  } else if (line.startsWith("GEO ")) {       // GEO <lat> <lon>
    String rest = line.substring(4);
    int sp = rest.indexOf(' ');
    if (sp < 0) Serial.println("ERR");
    else { wifiSetPlace((float)atof(rest.substring(0, sp).c_str()), (float)atof(rest.substring(sp + 1).c_str())); Serial.println("DONE"); }
  } else if (line.startsWith("RTCSET ")) {  // RTC only (simulate power-offs in tests)
    rtcSetEpoch((uint32_t)line.substring(7).toInt());
    Serial.printf("rtc=%u\n", rtcEpoch());
    Serial.println("DONE");
  } else if (line == "TIME") {
    Serial.printf("rtc=%u\n", rtcEpoch());
    Serial.println("DONE");
  } else if (line == "GAL") {
    galleryOpen = !galleryOpen;
    galleryDetail = 0;
    galleryDirty = true;
    if (!galleryOpen) galleryPmd.unload();
    Serial.println("DONE");
  } else if (line == "EGGS") {
    // simulates 20 egg rolls (does not change the game state)
    for (int i = 0; i < 20; i++) {
      int16_t d = pet.pickEggSpecies();
      Serial.printf("%d:%s(r%u) ", d, DEX_TBL[d].name, DEX_TBL[d].rarity);
    }
    Serial.println();
    Serial.println("DONE");
  } else if (line.startsWith("EGG ")) {
    // EGG <dex> [shiny]: hatch a chosen species right now. The legendary and
    // shiny IV guarantees only apply at hatch time, so this is the only way to
    // exercise them on hardware (SHINY below just toggles the flag afterwards).
    int dex = 0, sh = 0;
    int n = sscanf(line.c_str() + 4, "%d %d", &dex, &sh);
    if (n >= 1 && dex >= 1 && dex <= DEX_COUNT) {
      pet.dbgHatchAs(dex, sh != 0);
      Serial.printf("%s%s iv=%u/%u/%u/%u\n", DEX_TBL[dex].name,
                    pet.shiny ? " *SHINY*" : "", pet.ivAtk, pet.ivDef,
                    pet.ivSpe, pet.ivHp);
    }
    Serial.println("DONE");
  } else if (line.startsWith("BATTLE")) {
    // BATTLE <dex> [level] -- the only way in until the trainer roster exists
    int dex = 0, lvl = 0;
    int n = sscanf(line.c_str() + 6, "%d %d", &dex, &lvl);
    if (n >= 1 && dex >= 1 && dex <= DEX_COUNT) {
      startBattle(dex, lvl > 0 ? (uint8_t)lvl : pet.level());
      Serial.printf("battle vs %s Lv.%u\n", DEX_TBL[dex].name, btlFoe.level);
    } else {
      Serial.println("usage: BATTLE <dex> [level]");
    }
    Serial.println("DONE");
  } else if (line == "SHINY") {  // toggles shiny on the current one (testing)
    pet.shiny = !pet.shiny;
    Serial.printf("shiny=%d\n", pet.shiny);
    Serial.println("DONE");
  } else if (line.startsWith("NICK ")) {
    pet.rename(line.substring(5).c_str());
    Serial.printf("nick=%s\n", pet.nick);
    Serial.println("DONE");
  } else if (line == "CAREDAY") {  // simulates a new cared-for day (testing)
    pet.setClock(pet.lastSeenEpoch + 86400);
    pet.caress();
    Serial.printf("streak=%u bond=%u medals=0x%X\n", pet.streak, pet.bond, pet.medals);
    Serial.println("DONE");
  } else if (line == "BYE") {
    pet.startFarewell();
    Serial.println("DONE");
  } else if (line == "RUN") {
    pet.startRunaway();
    Serial.println("DONE");
  } else if (line == "BEEP") {
    sfxPlay(SFX_HATCH);  // audio test
    Serial.println("DONE");
  } else if (line == "ABANDON") {
    pet.dbgRunawayReady();  // forces the "ready to run away" state (button test)
    Serial.println("DONE");
  } else if (line == "EXPORT") {
    // Prints the whole save as a block of IMPORT commands. Pasting that block
    // back is the restore -- there is no separate format to get wrong, and no
    // single 2000-character line for a terminal to mangle.
    uint8_t *buf = (uint8_t *)malloc(SAVE_MAX_BYTES);   // a full box is near 50 KB
    size_t n = buf ? saveExport(buf, SAVE_MAX_BYTES) : 0;
    if (!n) { free(buf); Serial.println("EXPORT FAIL"); return; }
    Serial.printf("# TamaPoke save, %u bytes. Paste this whole block back.\n",
                  (unsigned)n);
    for (size_t i = 0; i < n; i += 48) {
      Serial.print("IMPORT ");
      for (size_t j = i; j < i + 48 && j < n; j++) Serial.printf("%02X", buf[j]);
      Serial.println();
    }
    Serial.println("IMPORT");        // the empty one commits
    free(buf);
  } else if (line.startsWith("IMPORT")) {
    // IMPORT <hex>   append a chunk
    // IMPORT         commit what has been appended
    static uint8_t *in = nullptr;
    static size_t inN = 0;
    if (!in) in = (uint8_t *)malloc(SAVE_MAX_BYTES);
    if (!in) { Serial.println("IMPORT NOMEM"); return; }
    String hex = line.substring(6);
    hex.trim();
    if (hex.length()) {
      if (hex.length() & 1) { Serial.println("IMPORT ODD"); inN = 0; return; }
      for (size_t i = 0; i + 1 < (size_t)hex.length(); i += 2) {
        if (inN >= SAVE_MAX_BYTES) { Serial.println("IMPORT FULL"); inN = 0; return; }
        auto nyb = [](char c) -> int {
          if (c >= '0' && c <= '9') return c - '0';
          if (c >= 'A' && c <= 'F') return c - 'A' + 10;
          if (c >= 'a' && c <= 'f') return c - 'a' + 10;
          return -1;
        };
        const char *hs = hex.c_str();
        int hi = nyb(hs[i]), lo = nyb(hs[i + 1]);
        if (hi < 0 || lo < 0) { Serial.println("IMPORT BAD"); inN = 0; return; }
        in[inN++] = (uint8_t)((hi << 4) | lo);
      }
      return;                        // silent while collecting
    }
    if (!inN) { Serial.println("IMPORT EMPTY"); return; }
    // NVS keeps one page (126 entries) back for tidying up: that part is not room.
    bool full = false;
    uint16_t used = 0, total = 0;
    int32_t room = nvsUsage(&used, &total) && total ? (int32_t)total - used - 126 : -1;
    bool ok = saveImport(in, inN, &full, room);
    Serial.println(ok ? "IMPORT OK" : full ? "IMPORT NOSPACE" : "IMPORT REJECTED");
    inN = 0;
    if (ok) { Serial.println("DONE"); delay(100); ESP.restart(); }
  } else if (line == "DEDIC" || line == "DEDICOFF" || line.startsWith("DEDIC ")) {
    // DEDIC <name><TAB><line1>|<line2>|<line3>   the dedication on the boot screen; bare DEDIC / DEDICOFF clears it
    String arg = line.startsWith("DEDIC ") ? line.substring(6) : String("");
    const int tab = arg.indexOf('\t');
    String nm = tab < 0 ? arg : arg.substring(0, tab);
    String ms = tab < 0 ? String("") : arg.substring(tab + 1);
    dedSet(nm.c_str(), ms.c_str());
    saveDedication();
    Serial.printf("DEDIC %s\t%s\n", gDedName, gDedMsg);
    Serial.println("DONE");
  } else if (line == "NAME" || line.startsWith("NAME ")) {
    // NAME <owner>   owner shown above TamaPoke on ABOUT; bare NAME clears it
    String arg = line.substring(4);
    arg.trim();
    pet.setOwnerName(arg.c_str());
    Serial.print("OWNER ");
    Serial.println(pet.ownerName);
    Serial.println("DONE");
  } else if (line == "CUTTEST") {
    // Acts as if the power went mid-save: raises the flag and restarts. The next
    // boot should restore the newest safety copy; STATS then shows recovered=.
    {
      Preferences cp;
      cp.begin("tamapoke", false);
      cp.putBool(SAVE_CUT_KEY, true);
      cp.end();
    }
    Serial.println("DONE");
    delay(100);
    ESP.restart();
  } else if (line == "WIPE") {
    pet.factoryReset();     // wipes NVS and reboots -> new game (starter choice)
    boxStoreClear();        // the box is a file, not part of NVS
    sdCopyClear();          // or a cut in the new game could bring the old pet back
    Serial.println("DONE");
    delay(100);
    ESP.restart();
  } else if (line.startsWith("PARTY")) {
    // PARTY          list the party
    // PARTY <dex>    bank a level-50 specimen (fills slots up for testing)
    // PARTY CLEAR    empty it
    String arg = line.substring(5);
    arg.trim();
    if (arg == "CLEAR") {
      for (int i = 0; i < PARTY_SLOTS; i++) party.releaseAt(i);
    } else if (arg.length()) {
      int d = arg.toInt();
      if (d >= 1 && d <= DEX_COUNT) {
        PartyMon m;
        m.dex = d;
        m.level = 50;
        m.ivAtk = m.ivDef = m.ivSpe = m.ivHp = 20;
        m.trAtk = m.trDef = m.trSpe = 50;
        Serial.println(party.add(m) ? "added" : "party full");
      }
    }
    Serial.printf("party %u/%u:", party.count(), PARTY_SLOTS);
    for (int i = 0; i < PARTY_SLOTS; i++) {
      const PartyMon &m = party.slots[i];
      if (m.empty()) Serial.print(" -");
      else Serial.printf(" %s%s(lv%u)", DEX_TBL[m.dex].name, m.shiny ? "*" : "", m.level);
    }
    Serial.println();
    Serial.println("DONE");
  } else if (line == "REG") {
    Serial.printf("pokedex %u/%u:", pet.registeredCount(), DEX_COUNT);
    for (int i = 1; i <= DEX_COUNT; i++)
      if (pet.isRegistered(i)) Serial.printf(" %d", i);
    Serial.println();
    Serial.println("DONE");
  } else if (line.startsWith("TURN ")) {   // TURN 0|90|180|270: which way up the picture is
    gTurn = turnValid((uint8_t)(line.substring(5).toInt() / 90), GLASS_W, GLASS_H);
    saveScreenOffSaver();
    Serial.println("DONE");
  } else if (line == "CLASS OFF") {     // a forgotten code: the web installer's button sends this
    classSet(0);
    Serial.println("DONE");
  } else if (line == "HEALTH") {
    Serial.printf("up=%lus heap=%u min=%u sd=%d mon=%d\n",
                  (unsigned long)(millis() / 1000), ESP.getFreeHeap(),
                  ESP.getMinFreeHeap(), sdReady, pmd.loaded || mon.loaded);
    // PSRAM is where the sprites and the framebuffer live, so a memory problem
    // shows up here long before it shows up in the heap figure above.
    Serial.printf("charge=%dmA set=%u\n", batChargeMa(), (unsigned)gChargeSet);
    Serial.printf("desk=%d/%d turn=%u class=%d\n", gDesk, gDeskOn, (unsigned)gTurn * 90, gClassMode);
    Serial.printf("psram=%u screen=%s btlspr=%d/%d\n", (unsigned)ESP.getFreePsram(),
                  SCREEN_NAME[uiCurrentScreen() % SCR_COUNT],
                  btlPmd[0].loaded ? 1 : 0, btlPmd[1].loaded ? 1 : 0);
    Serial.println("DONE");
  } else if (line == "POWER") {
    // the power log: per state, the minutes on battery and the percent lost an hour, then the estimate
    static const char *const NM[PST_COUNT] = { "awake", "dim", "off", "standby" };
    PowerRate r[PST_COUNT]; powerRates(gPowerLog, r);
    Serial.printf("POWER level=%u mode=%u pct=%d mv=%d usb=%d cpu=%uMHz samples=%u wakes=%lu\n", (unsigned)gPowerLevel, (unsigned)gSaverMode,
                  batPercent(), batSmoothMv(), usbPresent(), (unsigned)getCpuFrequencyMhz(), (unsigned)gPowerLog.count, (unsigned long)gSleepWakes);
    for (int i = 0; i < PST_COUNT; i++) {
      uint32_t th = powerTenthsPerHour(r[i]);
      Serial.printf("POWER %s min=%lu drop=%lu.%lu%% rate=%lu.%lu%%/h\n", NM[i], (unsigned long)r[i].minutes, (unsigned long)(r[i].dropTenths / 10),
                    (unsigned long)(r[i].dropTenths % 10), (unsigned long)(th / 10), (unsigned long)(th % 10));
    }
    Serial.printf("POWER hours_left=%d\n", powerHoursLeft(r, batPercent()));
    Serial.println("DONE");
  } else if (line == "BATLOG") {
    // one row a minute, oldest first: minutes ago, raw mV, slow mV, state (0 battery, 1 charging, 2 done, 3 USB idle),
    // USB, the PMU's own gauge % (never shown), the % shown
    const int n = batLogCount();
    Serial.println("BATLOG min_ago,mv,slow_mv,state,usb,pmu_gauge,shown");
    for (int i = 0; i < n; i++) {
      uint16_t mv, sl; uint8_t chg, usb, g, sh;
      if (batLogGet(i, &mv, &sl, &chg, &usb, &g, &sh))
        Serial.printf("BATLOG %d,%u,%u,%u,%u,%d,%d\n", n - 1 - i, mv, sl, chg, usb, g == 255 ? -1 : g, sh == 255 ? -1 : sh);
    }
    Serial.println("DONE");
  } else if (line == "STATS") {
    Serial.printf("spec=%d lv=%u food=%u joy=%u ene=%u hyg=%u miss=%u sd=%d mon=%d bat=%d usb=%d rtc=%u\n",
                  pet.speciesId, pet.level(), pet.fullness, pet.joy, pet.energy,
                  pet.hygiene, pet.careMistakes, sdReady, mon.loaded,
                  batPercent(), usbPresent(), rtcEpoch());
    {
      uint16_t nvUsed = 0, nvTotal = 0;
      nvsUsage(&nvUsed, &nvTotal);
      Serial.printf("nvs=%u/%u recovered=%u copy=%lu slot=%u copyms=%u\n", nvUsed, nvTotal,
                    saveRecoveredCount(), (unsigned long)copySeq, copySlot, copyMs);
    }
    Serial.printf("weight=%u atk=%u def=%u spe=%u vit=%u berry=%d\n",
                  pet.weight, pet.atkStat(), pet.defStat(), pet.speStat(),
                  pet.vitStat(), pet.berryKnown);
    Serial.printf("iv=%u/%u/%u/%u tr=%u/%u/%u max=%u/%u/%u\n",
                  pet.ivAtk, pet.ivDef, pet.ivSpe, pet.ivHp,
                  pet.trAtk, pet.trDef, pet.trSpe,
                  pet.trMaxAtk(), pet.trMaxDef(), pet.trMaxSpe());
    Serial.printf("shiny=%d streak=%u/%u bond=%u medals=0x%X(%u) nick=%s\n",
                  pet.shiny, pet.streak, pet.bestStreak, pet.bond, pet.medals,
                  pet.totalMedals, pet.nick);
    Serial.printf("wifi=%s state=%u synced=%lu weather=%u/%d ny=%u nysnow=%d\n", wifiNetwork(), wifiState(), (unsigned long)wifiLastSync(),
                  weatherShown(millis()), weatherLast().tempC, weatherLast().nyKind, weatherNySnow());
    Serial.printf("wxraw code=%d precip=%u.%u mm cloud=%u%%\n", weatherLast().rawCode, weatherLast().precip10 / 10, weatherLast().precip10 % 10, weatherLast().cloud);
    { char dg[96]; wifiDiag(dg, sizeof(dg)); Serial.printf("wifidiag %s\n", dg); }
    Serial.printf("tickets=%u today=%u golds=%u\n", pet.tickets, pet.ticketsToday, pet.goldBadges());
    Serial.printf("imu fifo=%d dropped=%lu clockjumps=%lu\n", imuFifoOn(), (unsigned long)imuDroppedCount(), (unsigned long)gClockJumps);
    Serial.printf("sleep fifo=%d fails=%lu samples=%lu wakes=%lu up=%lus saver=%u\n", imuFifoActive(), (unsigned long)imuFifoFailCount(),
                  (unsigned long)imuFifoSampleCount(), (unsigned long)gSleepWakes, (unsigned long)(millis() / 1000), gScreenOffSaver);
    Serial.printf("steps=%lu hist=%u,%u,%u,%u,%u,%u,%u total=%lu adv=%u/%u goals=%u rank=%u\n", (unsigned long)pet.stepsToday(), pet.stepsDaysAgo(0), pet.stepsDaysAgo(1), pet.stepsDaysAgo(2), pet.stepsDaysAgo(3), pet.stepsDaysAgo(4), pet.stepsDaysAgo(5), pet.stepsDaysAgo(6), (unsigned long)pet.stepTotal, (unsigned)pet.advSteps, (unsigned)Pet::advNeed(pet.advStop), (unsigned)pet.stepGoalsDone, (unsigned)pet.walkRank());
    Serial.printf("wild=%u balls=%u/%u/%u/%u potions=%u/%u/%u bank=%u\n", pet.wildCount(), pet.wildBalls[0], pet.wildBalls[1], pet.wildBalls[2], pet.wildBalls[3], pet.potions[0], pet.potions[1], pet.potions[2], pet.wildStepBank);
    Serial.printf("walk: gymP=%u grassP=%u week=%d finds=%u/%u bank=%u\n", pet.gymPreset, pet.grassPreset, pet.gymWeekOn, pet.findsToday, FINDS_PER_DAY, pet.findStepBank);
    Serial.printf("trip left=%u away=%d tale=%u\n", pet.tripsLeft(), pet.onTrip(), pet.tripTale);
    Serial.printf("hp live=%u party=%u/%u/%u/%u/%u/%u\n", pet.hpPct, party.hpPct[0], party.hpPct[1], party.hpPct[2], party.hpPct[3], party.hpPct[4], party.hpPct[5]);
    { int8_t gi = pet.gymChallengeIdx(); Serial.printf("gym=%u/%u next=%d region=%u ready=%d\n", pet.gymSteps, gi >= 0 ? pet.gymStepsNeed((uint8_t)gi) : 0, gi, pet.gymChallengeRegion(), pet.gymChallengeReady()); }
    Serial.printf("nursery=%d+%d since=%lu egg=%d bred=%d\n", pet.nursery.aDex, pet.nursery.bDex,
                  (unsigned long)pet.nursery.since, pet.nursery.eggDex, pet.eggBred);
    Serial.println("DONE");
  }
}

// ---------- touch input ----------

bool inPetZone(int16_t x, int16_t y) {
  return x > (int)beh.x - PET_ZONE_HALF && x < (int)beh.x + PET_ZONE_HALF && y > 95 && y < PET_ZONE_BOTTOM;   // it follows the creature
}

// the touch resolves on finger LIFT to tell a tap from a swipe
void handleTouch() {
  static uint32_t lastPoll = 0;
  if (millis() - lastPoll < 20) return;  // 50 Hz is plenty for a finger
  lastPoll = millis();
  // we only touch the bus if the chip signalled via INT or if the finger is still down (we
  // have to detect the lift). Reading the sleeping CST9217 hung for ~1s and
  // froze the whole loop; SensorLib does not honour the Wire timeout.
  if (!gTouchIrq && !wasPressed && !tpTouchPending()) return;
  gTouchIrq = false;
  int16_t x, y;
  i2cLock();                                   // shared with the IMU task
  bool pressed = touch.getPoint(&x, &y, 1) > 0;
  i2cUnlock();
  if (pressed) { int cx, cy; turnPoint(turnValid(gTurn, GLASS_W, GLASS_H), LCD_WIDTH, LCD_HEIGHT, x, y, cx, cy); x = (int16_t)cx; y = (int16_t)cy; }
#ifdef TP_BOARD_206
  if (pressed) y = (int16_t)winDesignY(y, LCD_HEIGHT, uiCurrentScreen() == SCR_MAIN);   // bands and the shifted main-screen groups
#endif

  // screen off and tap-to-wake switched off: a touch (a pocket) does nothing, only PWR wakes it
  if (screenOff && !gTapWake) { wasPressed = false; return; }

  // punching bag: every touch counts instantly (rapid mashing)
  if (sackOpen) {
    if (pressed && !wasPressed) {
      lastInteract = millis();
      if (exitHit(x, y)) leaveSack();   // the X quits, keeping what was earned
      else if (y >= 72) sackTap();      // the rest of the top strip does nothing
    }
    wasPressed = pressed;
    return;
  }
  if (scrubOpen) {
    if (pressed) {
      lastInteract = millis();
      if (!wasPressed && exitHit(x, y)) scrubOpen = false;   // the X quits
      else scrubRub(x, y);
    }
    wasPressed = pressed;
    return;
  }
  if (fpOpen && funPackTapsOnPress(fpGame)) {
    if (pressed && !wasPressed) {
      lastInteract = millis();
      fpTap(x, y);
    }
    wasPressed = pressed;
    return;
  }

  if (pressed && !wasPressed) {  // gesture starts
    tX0 = tXl = x;
    tY0 = tYl = y;
    tStart = millis();
    holdFired = false;
    swallowGesture = (dimStage > 0) || screenOff || gStandbyOn || gDeskOn;  // si estaba a oscuras, solo despierta
    // ...except the moon of a sleeping pet: a dim screen there is only the night
    // dimming, and swallowing the touch made the first tap "do nothing" (the pet
    // stayed asleep and it looked stuck). The moon is the only live icon asleep.
    if (swallowGesture && !screenOff && !gStandbyOn && pet.sleeping) {
      int mcx = 0, mcy = 0;
      uiSleepButton(&mcx, &mcy);
      int mdx = x - mcx, mdy = y - mcy;
      if (mdx * mdx + mdy * mdy <= BTN_HIT * BTN_HIT) swallowGesture = false;
    }
    sliderDrag = !swallowGesture && clockSliderHit(x, y);
    if (sliderDrag) { swallowGesture = true; clockSliderSet(x); }
    if (screenOff) pet.setScreenOff(false);        // waking the screen wakes it
    screenOff = false;
    lastInteract = millis();
    lastTouchAt = lastInteract;
  } else if (pressed) {  // still pressed
    tXl = x;
    tYl = y;
    if (sliderDrag) clockSliderSet(x);
    // pulsacion larga sin moverse sobre el bicho -> dialogo de soltar
    //
    // Gated on the MAIN screen, not on a hand-maintained list of screens to
    // exclude. That list had gallery/card/keyboard/clock on it and nothing
    // else, so the hold still fired on the party, box, gym, battle, player and
    // menu screens -- every one of which draws something inside inPetZone.
    // On the party screen it was genuinely dangerous: the grid overlaps the
    // zone, so holding a party slot opened "release the live pet?", and that
    // dialog's YES box sits on top of party slot 4. Hold a slot, tap where you
    // think a creature is, lose the creature you are actually raising.
    // One question with one answer, so a new screen cannot be forgotten.
    if (!holdFired && !swallowGesture && uiCurrentScreen() == SCR_MAIN && millis() - tStart > 3000 &&
        abs(tXl - tX0) < 30 && abs(tYl - tY0) < 30 && inPetZone(tX0, tY0) &&
        !pet.isEgg() && !confirmUntil && !pet.ceremony) {
      if (gClassMode) fpShowToast(S_CLASS_LOCKED, UI_BAR_BAD);
      else confirmUntil = millis() + 10000;
      holdFired = true;
    }
  } else if (wasPressed) {  // finger lifts: resolve the gesture
    lastInteract = millis();
    if (sliderDrag) {                    // save once, not on every pixel of the drag
      sliderDrag = false;
      clockSliderEnd();
      sfxPlay(SFX_TAP);                  // hear the level you landed on
    }
    int dx = tXl - tX0, dy = tYl - tY0;
    uint32_t dt = millis() - tStart;
    if (fpOpen && fpGame == MINI_MERGE && !fpOverUntil) {   // Merge: a swipe slides the board, a tap is for the X
      if (!swallowGesture) {
        if (abs(dx) >= 30 || abs(dy) >= 30) mergeSwipe(abs(dx) > abs(dy) ? (dx > 0 ? 1 : 0) : (dy > 0 ? 3 : 2));
        else fpTap(tX0, tY0);
      }
      wasPressed = pressed;
      return;
    }
    if (!holdFired && !swallowGesture) {
      if (abs(dx) > 80 && abs(dy) < 70 && dt < 800) onSwipe(dx > 0 ? 1 : -1);
      else if (abs(dy) > 80 && abs(dx) < 70 && dt < 800) onSwipeV(dy > 0 ? 1 : -1);
      else if (dt < 1500 && abs(dx) < 40 && abs(dy) < 40) onTap(tX0, tY0);
    }
  }
  wasPressed = pressed;
}

// vertical swipe: opens/closes the creature card

void openClock();  // prototype

void onSwipeV(int dir) {
  if (pet.awaitingStarter()) return;  // blocked during the starter choice
  if (uiCurrentScreen() == SCR_DEXPICK || uiCurrentScreen() == SCR_GYMPICK)
    return;                 // on the chooser, vertical does nothing: pick a row
  if (menuOpen) { menuOpen = false; return; }   // any swipe closes the menu
  if (missionsOpen || walletOpen || hubOpen || shopOpen || bagOpen || hatAdjust || foodOpen || bathOpen || sleepOpen || mapOpen || placeScene || trophyOpen || choresOpen || piggyOpen || diaryOpen || mailOpen) {
    mailOpen = false;
    missionsOpen = walletOpen = hubOpen = shopOpen = bagOpen = hatAdjust = foodOpen = bathOpen = sleepOpen = mapOpen = trophyOpen = false;
    choresOpen = piggyOpen = diaryOpen = false;
    placeScene = 0;
    shopConfirm = -1;
    return;
  }
  if (battleOpen) return;   // no swiping out of a fight
  if (tourOpen) { tourLeaveIfIdle(); return; }   // swiping up leaves the Stadium between events
  if (pickOpen) { pickOpen = false; return; }
  if (lanOpen) { lanLeave(); lanOpen = false; return; }
  if (gymOpen) {
    // Same gesture as the Pokedex: vertical changes region, horizontal pages.
    gymRegion = (uint8_t)((gymRegion + (dir > 0 ? 1 : GYM_REGIONS - 1)) % GYM_REGIONS);
    gymPage = 0;
    sfxPlay(SFX_TAP);
    return;
  }
  if (playerOpen) { playerOpen = false; return; }
  if (trainOpen) { trainOpen = false; return; }
  if (arcadeView) { arcadeView = 0; fpMenuCat = 6; return; }   // back to the Arcade list (FP_CAT_ARCADE + 1, defined further down)
  if (fpMenuCat) { fpMenuCat = 0; trainOpen = true; return; }   // back to the categories
  if (movePickOpen) { movePickOpen = false; return; }
  if (boxOpen) { boxOpen = false; boxSel = 0; return; }   // vertical backs out
  if (partyOpen) {
    if (partyDetail) { partyDetail = 0; return; }
    if (partyPick) { partyPick = false; pet.endedKind = CER_NONE; }
    partyOpen = false;
    return;
  }
  // The X is the only way out of a game: a child's quick swipe must not end it.
  if (gameOpen || sackOpen || spdOpen || fpOpen) return;
  if (galleryOpen) {
    if (galleryDetail) { galleryDetail = 0; galleryPmd.unload(); galleryDirty = true; return; }
    galleryRegion = (uint8_t)((galleryRegion + (dir > 0 ? 1 : GAL_REGIONS - 1)) % GAL_REGIONS);
    galleryPage = 0;
    galleryDirty = true;
    sfxPlay(SFX_TAP);
    return;
  }
  if (kbOpen || pet.ceremony) return;
  if (clockOpen) { clockOpen = false; return; }
  if (cardOpen) {
    if (dir < 0) cardOpen = false;  // up closes the card
    return;
  }
  // Swipe down is the PLAYER card, up is the creature's. The clock lost this
  // gesture on purpose -- the menu's SETTINGS row already opens it, and the
  // player card is the thing you reach for far more often.
  if (dir > 0) {
    if (!confirmUntil && !feedMenuUntil) playerOpen = true;
  } else if (!pet.isEgg() && !confirmUntil && !feedMenuUntil) {
    cardOpen = true;                // swipe up: card
    cardPage = 0;
  }
}

// party screen: pick a slot (when a newcomer is waiting) or just leave
// A banked creature's sheet: its moves above all, since typing alone does not
// tell you whether that Lapras still has ICE BEAM -- and in hard mode that is
// what decides the fight.
// The detail sheet, shared by the party and the box so the two cannot drift.
// `fromBox` picks which action the LEFT button offers; the right one is always
// RELEASE, which is irreversible and therefore always asks first.

// The party sheet's POTION button, where "tap: back" was (a tap anywhere else still backs out).
// 44 px tall like every primary button; inside the round panel's chord at y 434.
#define PPOT_W 170
#define PPOT_H UI_TAP_MIN
#define PPOT_X (233 - PPOT_W / 2)
#define PPOT_Y 388
char gPotionMsg[48];
uint32_t gPotionMsgUntil = 0;
bool partyPotionHit(int16_t x, int16_t y) {
  return x >= PPOT_X - 4 && x <= PPOT_X + PPOT_W + 4 && y >= PPOT_Y - 4 && y <= PPOT_Y + PPOT_H + 4;
}
// A potion on team member `slot`: the weakest that heals it fully, else the strongest
// there is (wild.h potionPick). Says what happened in gPotionMsg either way.
bool partyUsePotion(uint8_t slot) {
  if (slot >= PARTY_SLOTS || party.slots[slot].empty()) return false;
  const PartyMon &m = party.slots[slot];
  const char *nm = m.nick[0] ? m.nick : DEX_TBL[m.dex].name;
  const uint16_t maxHp = party.vitOf(m);
  const uint8_t pct = party.hpPct[slot];
  gPotionMsgUntil = millis() + 2500;
  if (!pct) { snprintf(gPotionMsg, sizeof(gPotionMsg), "%s", T(S_POTION_FAINTED)); sfxPlay(SFX_DENY); return false; }
  if (pct >= 100) { snprintf(gPotionMsg, sizeof(gPotionMsg), T(S_POTION_FULL_FMT), nm); sfxPlay(SFX_DENY); return false; }
  const int8_t k = potionPick(pct, maxHp, pet.potions);
  if (k < 0) { snprintf(gPotionMsg, sizeof(gPotionMsg), "%s", T(S_POTION_NONE)); sfxPlay(SFX_DENY); return false; }
  const uint16_t before = hpFromPct(maxHp, pct);
  uint32_t hp = (uint32_t)before + POTION_HEAL[k];
  if (hp > maxHp) hp = maxHp;
  party.hpPct[slot] = pctFromHp((uint16_t)hp, maxHp);
  party.save();
  pet.usePotion((uint8_t)k);
  snprintf(gPotionMsg, sizeof(gPotionMsg), T(S_POTION_HEALED_FMT), nm, (unsigned)(hp - before));
  sfxPlay(SFX_HEART);
  return true;
}

void renderMonSheet(const PartyMon &m, bool fromBox) {
  const DexEntry &d = DEX_TBL[m.dex];
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  char head[36];
  snprintf(head, sizeof(head), "%s%s Lv.%u", m.shiny ? "*" : "",
           m.nick[0] ? m.nick : d.name, (unsigned)m.level);
  uiText(UIF_SMALL, CX, 54, head, d.accent, 1);
  char ty[24];
  if (d.type2 == T_NONE) snprintf(ty, sizeof(ty), "%s", typeName(d.type1));
  else snprintf(ty, sizeof(ty), "%s/%s", typeName(d.type1), typeName(d.type2));
  uiText(UIF_TINY, CX, 71, ty, UI_TRACK_TEXT, 1);

  for (int i = 0; i < MOVE_SLOTS; i++)
    drawMoveRow(78 + i * 52, m.moves[i], false, m.dex);

  char st[48];
  if (!fromBox && partyDetail && party.hpPct[partyDetail - 1] < 100)   // hurt: how much is left, out of how much
    snprintf(st, sizeof(st), "ATK %u  DEF %u  SPD %u  HP %u/%u",
             party.atkOf(m), party.defOf(m), party.speOf(m),
             hpFromPct(party.vitOf(m), party.hpPct[partyDetail - 1]), party.vitOf(m));
  else
    snprintf(st, sizeof(st), "ATK %u  DEF %u  SPD %u  HP %u",
             party.atkOf(m), party.defOf(m), party.speOf(m), party.vitOf(m));
  uiTextFit(UIF_SMALL, CX, 308, st, UI_INK, 1, 380);

  // Bringing one back is only offered while an egg is waiting. Otherwise it
  // would silently destroy whatever creature is currently alive, and a rule the
  // player cannot see is worse than a button they cannot press. A box creature
  // goes to the party instead, which is always allowed if there is room.
  // With a companion alive the same button SWAPS: the companion goes into this slot, still growing,
  // and this one comes out growing. With an egg waiting it brings it back, as before.
  bool swapMode = !fromBox && !pet.isEgg();
  bool leftOk = fromBox ? (party.firstFree() >= 0)
                        : swapMode ? true : (pet.isEgg() && !pet.awaitingStarter());   // SWAP always asks: TO THE BOX needs nothing
  const char *leftLbl = fromBox ? T(S_BOX_TAKE) : swapMode ? T(S_SWAP) : T(S_REVIVE);
  gfx->fillRoundRect(PDET_L_X, PDET_BTN_Y, PDET_L_W, PDET_BTN_H, 10,
                     leftOk ? UI_BAR_OK : UI_TRACK_TEXT);
  gfx->drawRoundRect(PDET_L_X, PDET_BTN_Y, PDET_L_W, PDET_BTN_H, 10, UI_INK);
  uiTextFit(UIF_SMALL, PDET_L_X + PDET_L_W / 2, PDET_BTN_Y + PDET_BTN_H / 2 + 7,
            leftLbl, leftOk ? UI_BG_DAY : 0x8410, 1, PDET_L_W - 8);

  gfx->fillRoundRect(PDET_R_X, PDET_BTN_Y, PDET_R_W, PDET_BTN_H, 10, gClassMode ? UI_TRACK_TEXT : UI_BAR_BAD);
  gfx->drawRoundRect(PDET_R_X, PDET_BTN_Y, PDET_R_W, PDET_BTN_H, 10, UI_INK);
  uiTextFit(UIF_SMALL, PDET_R_X + PDET_R_W / 2, PDET_BTN_Y + PDET_BTN_H / 2 + 7,
            T(S_RELEASE_BTN), UI_WHITE, 1, PDET_R_W - 8);

  // WHY the button is dead, ABOVE it and in a colour that can be read.
  //
  // This used to sit BELOW the buttons in UI_TRACK_TEXT -- pale beige on a pale
  // background, at the smallest text size, eight pixels above "tap: back". It
  // was reported as "every time I hit bring back it just buzzes": the refusal
  // was correct (reviving would destroy the creature you are raising) but the
  // reason was invisible, so the button read as broken rather than disabled.
  // Above the button there is clear space between it and the stat line, and
  // that is also where the eye is already travelling.
  if (!fromBox && timeOn(millis(), gPotionMsgUntil)) {    // what the potion just did, in the same place
    uiTextFit(UIF_TINY, CX, PDET_BTN_Y - 8, gPotionMsg, UI_BAR_OK, 1, 340);
  } else if (!leftOk) {
    const char *why = fromBox ? T(S_PARTY_FULL) : swapMode ? T(S_SWAP_BUSY) : T(S_REVIVE_EGG);
    uiTextFit(UIF_TINY, CX, PDET_BTN_Y - 8, why, UI_BAR_WARN, 1, 340);
  }
  if (fromBox) {
    uiText(UIF_SMALL, CX, 418, T(S_BACK), UI_TRACK_TEXT, 1);
  } else {                                               // POTION: live only when one would help
    const uint8_t pct = partyDetail ? party.hpPct[partyDetail - 1] : 100;
    const unsigned have = pet.potions[0] + pet.potions[1] + pet.potions[2];
    const bool live = pct > 0 && pct < 100 && have;
    gfx->fillRoundRect(PPOT_X, PPOT_Y, PPOT_W, PPOT_H, 11, live ? UI_BG_DAY : UI_TRACK_TEXT);
    gfx->drawRoundRect(PPOT_X, PPOT_Y, PPOT_W, PPOT_H, 11, live ? UI_INK : 0x8410);
    drawMap(SPR_POTIONS[0], 16, PPOT_X + 8, PPOT_Y + 6, 2, false);
    char lbl[24];
    snprintf(lbl, sizeof(lbl), T(S_USE_POTION_FMT), have);
    uiTextFit(UIF_SMALL, PPOT_X + 44 + (PPOT_W - 48) / 2, PPOT_Y + 28, lbl, live ? UI_INK : 0x8410, 1, PPOT_W - 52);
  }

  // Asked before it happens, because nothing gets this creature back: it is not
  // a farewell, it does not join anything, and there is no undo.
  if (swapChoice && !fromBox) {
    char q[40], o1[40];
    snprintf(q, sizeof(q), T(S_SWAP_ASK_FMT), m.nick[0] ? m.nick : d.name);
    snprintf(o1, sizeof(o1), T(S_SWAP_WITH_FMT), pet.nick[0] ? pet.nick : DEX_TBL[pet.speciesId].name);
    const bool can = pet.canSwap();          // asleep, busy or evolving: only the box
    drawConfirmPanel(q, can ? nullptr : T(S_SWAP_BUSY), nullptr, UI_BAR_WARN,
                     o1, can ? UI_BAR_OK : UI_TRACK_TEXT, can ? UI_WHITE : 0x8410,
                     T(S_SWAP_TO_BOX), UI_BG_DAY, UI_INK);
  }
  if (releaseConfirm) {
    char q[40];
    snprintf(q, sizeof(q), T(S_RELEASE_FMT), m.nick[0] ? m.nick : d.name);
    drawConfirmPanel(q, T(S_RELEASE_GONE), nullptr, UI_BAR_BAD,
                     T(S_YES), UI_BAR_BAD, UI_WHITE, T(S_NO), UI_TRACK_TEXT, UI_INK);
  }
  gfx->flush();
}

void renderPartyDetail() {
  // An empty slot means the creature was just let go. Fall through to the grid
  // rather than returning: a bare return draws nothing AND never flushes, which
  // leaves the previous frame frozen on the panel -- the exact failure
  // flush_test exists to catch, and invisible to any screenshot.
  if (party.slots[partyDetail - 1].empty()) {
    partyDetail = 0;
    releaseConfirm = false;
    renderParty();
    return;
  }
  renderMonSheet(party.slots[partyDetail - 1], false);
}

void renderBoxDetail() {
  if (party.box[boxDetail - 1].empty()) {
    boxDetail = 0;
    releaseConfirm = false;
    renderBox();
    return;
  }
  renderMonSheet(party.box[boxDetail - 1], true);
}

// The two buttons' hit areas, so a test can prove they do not overlap without
// copying the geometry -- a test that restates the numbers drifts from them.
// Every primary button's height, so a test can hold them all to UI_TAP_MIN
// instead of waiting for somebody to report the next one by hand.
void uiButtonHeights(int *out, int max, int *n) {
  const int h[] = { BOXBTN_H, PARTYCLOSE_H, LANBTN_H, BTL_CELL_H + BTL_HIT_PAD * 2 };
  int c = (int)(sizeof(h) / sizeof(h[0]));
  if (c > max) c = max;
  for (int i = 0; i < c; i++) out[i] = h[i];
  if (n) *n = c;
}

// The gym list's difficulty pill against its first leader row. Enlarging the
// pill to a real tap target once pushed it straight over that row -- the third
// overlap of this kind, after BOX/CLOSE and the battle grid against BACK.
// Which home icon is the only one live while the pet sleeps, and where it is.
// Exposed so a test can prove it is the LIGHT: removing an icon once shifted
// every index and quietly made the BATH button the wake-up button.
// Asleep, the LIGHT is the only live icon -- it is what wakes the pet. Both the
// draw path and the tap path ask THIS, so a greyed button can never still be
// tappable and the greying can never point at the wrong icon.
bool uiButtonDisabled(int i) { return pet.sleeping && i != BTN_LIGHT; }

int uiSleepButton(int *cx, int *cy) {
  if (cx) *cx = buttons[BTN_LIGHT].cx;
  if (cy) *cy = buttons[BTN_LIGHT].cy;
  return BTN_LIGHT;
}

int uiButtonCount() { return BTN_COUNT; }
int uiButtonHit() { return BTN_HIT; }   // the touch radius, so a test can prove neighbours never share a tap

void uiButtonAt(int i, int *cx, int *cy, int *half) {
  if (i < 0 || i >= BTN_COUNT) return;
  if (cx) *cx = buttons[i].cx;
  if (cy) *cy = buttons[i].cy;
  if (half) *half = BTN_HALF;
}

void gymHeaderRects(int *pillTop, int *pillBot, int *rowTop) {
  if (pillTop) *pillTop = GYMDIF_Y;
  if (pillBot) *pillBot = GYMDIF_Y + GYMDIF_H;
  if (rowTop) *rowTop = GYM_ROW_Y(0);
}

void partyButtonRects(int *boxTop, int *boxBot, int *closeTop, int *closeBot) {
  if (boxTop) *boxTop = BOXBTN_Y - BOXBTN_PAD;
  if (boxBot) *boxBot = BOXBTN_Y + BOXBTN_H + BOXBTN_PAD;
  if (closeTop) *closeTop = PARTYCLOSE_Y;
  if (closeBot) *closeBot = PARTYCLOSE_Y + PARTYCLOSE_H;
}

// Which of the detail sheet's two buttons a tap landed on. One answer for the
// party and the box, off the same PDET_* constants the sheet is DRAWN with, so
// the graphic and the hit area cannot drift apart.
bool monSheetBtn(int16_t x, int16_t y, bool left) {
  if (y < PDET_BTN_Y || y > PDET_BTN_Y + PDET_BTN_H) return false;
  int x0 = left ? PDET_L_X : PDET_R_X;
  int w = left ? PDET_L_W : PDET_R_W;
  return x >= x0 && x <= x0 + w;
}

// YES / NO on the release confirm. Returns true when the tap was consumed. The
// caller swallows everything else while it is up: a modal that leaks a miss
// through to what is drawn underneath is precisely how an irreversible action
// gets triggered by a fumbled tap, which is the shape CLAUDE.md section 4 keeps
// warning about.
bool monSheetConfirmTap(int16_t x, int16_t y, bool fromBox) {
  int c1t, c1b, c2t, c2b;
  uiConfirmRects(&c1t, &c1b, &c2t, &c2b);
  if (x < CONFIRM_BTN_X || x > CONFIRM_BTN_X + CONFIRM_BTN_W) return false;
  if (y >= c1t && y <= c1b) {            // YES -- and it does not come back
    if (fromBox) { party.boxReleaseAt(boxDetail - 1); boxDetail = 0; }
    else { party.releaseAt(partyDetail - 1); partyDetail = 0; }
    // A half-finished swap named a slot that may now be empty, so disarm both
    // sides rather than leaving one pointing at a creature that is gone.
    boxSwapFrom = 0;
    boxSel = 0;
    releaseConfirm = false;
    sfxPlay(SFX_BYE);
    return true;
  }
  if (y >= c2t && y <= c2b) {            // NO
    releaseConfirm = false;
    sfxPlay(SFX_TAP);
    return true;
  }
  return false;
}

// The SWAP chooser. WITH swaps with the creature at home (Pet::swapWith); TO THE
// BOX opens the box with this slot waiting, where an empty spot deposits it and a
// full one exchanges. A tap outside the panel cancels; inside it, off both buttons,
// nothing happens -- a near miss must not become the other choice.
void swapChoiceTap(int16_t x, int16_t y) {
  int c1t, c1b, c2t, c2b;
  uiConfirmRects(&c1t, &c1b, &c2t, &c2b);
  const bool onX = x >= CONFIRM_BTN_X && x <= CONFIRM_BTN_X + CONFIRM_BTN_W;
  if (onX && y >= c1t && y <= c1b) {                    // WITH <the one at home>
    if (!pet.canSwap()) { sfxPlay(SFX_DENY); return; }
    int16_t old = pet.speciesId; bool oldShiny = pet.shiny;
    if (!pet.swapWith(partyDetail - 1)) { sfxPlay(SFX_DENY); return; }
    gSwapNoPhoto = true;                              // a swap is not an evolution: no photo
    evoPmd.unload(); evoPmd.load(old, oldShiny);     // the blink shows the one that left
    swapChoice = false;
    partyDetail = 0; boxSwapFrom = 0; partyOpen = false;
    return;
  }
  if (onX && y >= c2t && y <= c2b) {                    // TO THE BOX
    boxSwapFrom = partyDetail;                         // the box's own "pick a spot" mode
    swapChoice = false;
    partyDetail = 0;
    boxOpen = true;
    boxPage = 0;
    boxDetail = 0;
    sfxPlay(SFX_TAP);
    return;
  }
  const bool inPanel = x >= CONFIRM_X && x <= CONFIRM_X + CONFIRM_W && y >= CONFIRM_Y && y <= CONFIRM_Y + CONFIRM_H;
  if (!inPanel) { swapChoice = false; sfxPlay(SFX_TAP); }   // outside: cancel, back to the sheet
}

void partyTap(int16_t x, int16_t y) {
  if (boxOpen) { boxTap(x, y); return; }
  // The SHEET IS CHECKED FIRST, and that is not cosmetic ordering. It covers the
  // whole screen, and its RELEASE button (x240..370, y336..384) lands inside the
  // BOX button's hit area (x138..328, y312..372) below -- so with BOX tested
  // first, tapping RELEASE opened the box instead. Nothing behind a full-screen
  // sheet may answer a tap.
  if (partyDetail) {
    // The confirm is modal: while it is up nothing else on the sheet responds,
    // or a miss on YES would fall through to the move rows underneath it.
    if (releaseConfirm) { monSheetConfirmTap(x, y, false); return; }
    if (swapChoice) { swapChoiceTap(x, y); return; }   // modal: the sheet behind it does not answer
    if (monSheetBtn(x, y, true) && !pet.isEgg()) {   // SWAP: ask where -- with the one at home, or the box
      swapChoice = true;
      sfxPlay(SFX_TAP);
      return;
    }
    if (monSheetBtn(x, y, true)) {           // BRING BACK
      if (!pet.isEgg() || pet.awaitingStarter()) { sfxPlay(SFX_DENY); return; }
      uint8_t keepHp = party.hpPct[partyDetail - 1];   // it comes back as hurt as it was banked
      pet.reviveFrom(party.slots[partyDetail - 1]);
      pet.hpPct = keepHp;
      pet.saveNow();
      party.releaseAt(partyDetail - 1);      // it is alive now, not banked
      partyDetail = 0;
      boxSwapFrom = 0;
      partyOpen = false;
      sfxPlay(SFX_HATCH);
      return;
    }
    if (partyPotionHit(x, y)) {              // POTION: heals this one, and stays on the sheet
      partyUsePotion(partyDetail - 1);
      return;
    }
    if (monSheetBtn(x, y, false)) {          // RELEASE -- ask first, always
      if (gClassMode) { fpShowToast(S_CLASS_LOCKED, UI_BAR_BAD); return; }
      releaseConfirm = true;
      sfxPlay(SFX_TAP);
      return;
    }
    for (int i = 0; i < MOVE_SLOTS; i++) {   // tap a move to change it
      int ry = 78 + i * 52;
      if (x < 70 || x > 396 || y < ry || y > ry + 50) continue;
      movePickParty = partyDetail;
      movePickSlot = i;
      movePickPage = 0;
      movePickOpen = true;
      sfxPlay(SFX_TAP);
      return;
    }
    partyDetail = 0;
    releaseConfirm = false;
    swapChoice = false;
    sfxPlay(SFX_TAP);
    return;
  }
  if (!partyPick && y >= BOXBTN_Y - BOXBTN_PAD && y <= BOXBTN_Y + BOXBTN_H + BOXBTN_PAD &&
      x >= BOXBTN_X - BOXBTN_PAD && x <= BOXBTN_X + BOXBTN_W + BOXBTN_PAD) {
    boxOpen = true;                  // open the box, nothing picked yet
    boxPage = 0;
    boxSwapFrom = 0;
    sfxPlay(SFX_TAP);
    return;
  }
  // exit button, and the top band, both always work
  if ((y >= 372 && y <= 416 && x >= 133 && x <= 333) || y < 34) {
    if (partyPick) {                 // declined the swap: the pet is let go
      partyPick = false;
      pet.endedKind = CER_NONE;
    }
    partyOpen = false;
    sfxPlay(SFX_TAP);
    return;
  }
  for (int i = 0; i < PARTY_SLOTS; i++) {
    int cx0 = PARTY_GRID_X + (i % 2) * (PARTY_CELL_W + 10);
    int cy0 = PARTY_GRID_Y + (i / 2) * (PARTY_CELL_H + 8);
    if (x < cx0 || x > cx0 + PARTY_CELL_W || y < cy0 || y > cy0 + PARTY_CELL_H) continue;
    if (boxSel) {                    // a box creature is waiting for a slot
      party.swapPartyBox(i, boxSel - 1);
      boxSel = 0;
      sfxPlay(SFX_MEDAL);
      return;
    }
    if (!partyPick) {
      if (boxSwapFrom == i + 1) {    // tapped again: take it to the box
        boxOpen = true;
        boxPage = 0;
        sfxPlay(SFX_TAP);
        return;
      }
      if (party.slots[i].empty()) { boxSwapFrom = i + 1; sfxPlay(SFX_TAP); return; }
      partyDetail = i + 1;
      swapChoice = false;
      // NOT armed for the box any more: that is SWAP -> TO THE BOX now. Armed while
      // an egg is at home only, where the sheet's left button is BRING BACK and
      // backing out then tapping the slot again is the one way into the box.
      boxSwapFrom = pet.isEgg() ? i + 1 : 0;
      sfxPlay(SFX_TAP);
      return;
    }
    party.replaceAt(i, pet.endedMon);
    snprintf(partyBannerName, sizeof(partyBannerName), "%s",
             pet.endedMon.nick[0] ? pet.endedMon.nick : DEX_TBL[pet.endedMon.dex].name);
    partyBannerUntil = millis() + 3500;
    pet.endedKind = CER_NONE;
    partyPick = false;
    partyOpen = false;
    sfxPlay(SFX_MEDAL);
    return;
  }
}

// swipe: dir +1 = to the right
void onSwipe(int dir) {
  // The region chooser pages, and it is checked before everything else because
  // it sits on TOP of the starter/gallery/gym screens -- each of which has its
  // own horizontal handler that would otherwise swallow the gesture. Paging a
  // screen by closing it is the bug this project shipped four times.
  if (rpickSwipe(dir)) return;
  if (pet.awaitingStarter()) return;  // blocked during the starter choice
  if (tourOpen) { tourSwipe(dir); return; }
  if (menuOpen) { menuOpen = false; return; }   // any swipe closes the menu
  if (shopSwipe(dir)) return;
  if (missionsOpen || walletOpen || hubOpen || shopOpen || bagOpen || hatAdjust || foodOpen || bathOpen || sleepOpen || mapOpen || placeScene || trophyOpen || choresOpen || piggyOpen || diaryOpen || mailOpen) {
    mailOpen = false;
    missionsOpen = walletOpen = hubOpen = shopOpen = bagOpen = hatAdjust = foodOpen = bathOpen = sleepOpen = mapOpen = trophyOpen = false;
    choresOpen = piggyOpen = diaryOpen = false;
    placeScene = 0;
    shopConfirm = -1;
    return;
  }
  if (battleOpen) return;   // no swiping out of a fight
  if (pickOpen) {   // horizontal pages the candidates, as everywhere else
    uint8_t pages = (pickCandidates() + PICK_PER_PAGE - 1) / PICK_PER_PAGE;
    if (!pages) pages = 1;
    int p = (int)pickPage + (dir > 0 ? -1 : 1);
    if (p < 0 || p >= pages) pickOpen = false;
    else pickPage = (uint8_t)p;
    return;
  }
  if (gymOpen) {   // horizontal pages the ladder; vertical backs out
    uint8_t pages = (TRAINER_COUNT + GYM_ROWS - 1) / GYM_ROWS;
    int p = (int)gymPage + (dir > 0 ? -1 : 1);
    if (p < 0 || p >= pages) { gymPick = true; rpickPage = 0; }  // back to the chooser
    else gymPage = (uint8_t)p;
    return;
  }
  if (playerOpen) {   // horizontal pages it, like the card and the gallery
    // circular, like the creature's card: the screen only closes by tapping
    int p = (int)playerPage + (dir > 0 ? -1 : 1);
    playerPage = (uint8_t)((p + PLAYER_PAGES) % PLAYER_PAGES);
    return;
  }
  if (trainOpen) { trainOpen = false; return; }
  if (arcadeView) { arcadeView = 0; fpMenuCat = 6; return; }   // back to the Arcade list (FP_CAT_ARCADE + 1, defined further down)
  if (fpMenuCat) { fpMenuCat = 0; trainOpen = true; return; }   // back to the categories
  if (movePickOpen) {   // the picker is paged; without this its later pages
    uint8_t all[64];    // were simply unreachable
    uint8_t n = learnableList(all, sizeof(all));
    uint8_t pages = n ? (n + MOVE_PICK_PER_PAGE - 1) / MOVE_PICK_PER_PAGE : 1;
    int p = (int)movePickPage + (dir > 0 ? -1 : 1);
    if (p < 0 || p >= pages) movePickOpen = false;
    else movePickPage = (uint8_t)p;
    return;
  }
  if (boxOpen) {   // horizontal pages the box, as every other paged screen
    uint8_t pages = BOX_PAGES;
    int p = (int)boxPage + (dir > 0 ? -1 : 1);
    if (p < 0 || p >= pages) { boxOpen = false; boxSel = 0; }
    else boxPage = (uint8_t)p;
    return;
  }
  if (partyOpen) {
    if (partyDetail) { partyDetail = 0; return; }
    if (partyPick) { partyPick = false; pet.endedKind = CER_NONE; }
    partyOpen = false;
    return;
  }
  if (gameOpen || spdOpen || fpOpen) return;   // the X is the only way out of a game
  if (kbOpen) return;
  if (clockOpen) {   // settings: horizontal pages, circular; OK/cancel close it
    if (gClassMode || classPad) return;
    int p = (int)settingsPage + (dir > 0 ? -1 : 1);
    settingsPage = (uint8_t)((p + SET_PAGES) % SET_PAGES);
    return;
  }
  if (cardOpen) {  // dentro de la ficha: cambiar entre las 4 paginas
    // circular: a left swipe past the last page lands on the first, a right
    // swipe before the first lands on the last
    int p = (int)cardPage + (dir > 0 ? -1 : 1);  // left advances
    cardPage = (uint8_t)((p + CARD_PAGES) % CARD_PAGES);
    return;
  }
  if (!galleryOpen) {
    // Swipe LEFT is the gym ladder, RIGHT is the party. The Pokedex lost this
    // gesture: it has a menu row, and gestures are worth more spent on screens
    // without one.
    if (!pet.ceremony && !confirmUntil) {
      if (dir < 0) { gymOpen = true; gymPick = true; gymPage = 0; rpickPage = 0; }
      else partyOpen = true;
    }
    return;
  }
  if (galleryDetail) {  // in detail view: back to the grid
    galleryDetail = 0;
    galleryPmd.unload();
    galleryDirty = true;
    return;
  }
  int np = galleryPage - dir;  // swiping left advances a page
  if (np < 0) {                // back past the first page = the region chooser
    galleryPick = true;
    rpickPage = 0;
    galleryPmd.unload();
    return;
  }
  if (np > GAL_PAGES - 1) np = GAL_PAGES - 1;
  if (np != galleryPage) {
    galleryPage = np;
    galleryDirty = true;
  }
}

void onTap(int16_t x, int16_t y) {
  if (alarmRinging) { alarmRinging = false; audioMusic(MUS_NONE); sfxPlay(SFX_TAP); return; }
  // mid-shower, a finger pops the bubbles
  if (bathUntil && !pet.awaitingStarter() && uiCurrentScreen() == SCR_MAIN && bathTap(x, y)) return;
  if (sweepUntil && uiCurrentScreen() == SCR_MAIN) return;   // the broom is busy
  if (uiCurrentScreen() == SCR_MAIN && pet.tripTale) { sfxPlay(SFX_TAP); pet.readTale(); return; }   // the story, read
  if (uiCurrentScreen() == SCR_MAIN && tripCallAsk) {
    tripCallAsk = false;
    if (x >= 118 && x <= 218 && y >= 252 && y <= 304) { sfxPlay(SFX_TAP); pet.callBackTrip(); }      // YES
    return;                                                 // NO, or anywhere else: it stays away
  }
  if (uiCurrentScreen() == SCR_MAIN && pet.onTrip() && abs(x - CX) <= TRIP_CALL_W / 2 && y >= TRIP_CALL_Y && y <= TRIP_CALL_Y + TRIP_CALL_H) {
    sfxPlay(SFX_TAP);
    tripCallAsk = true;
    return;
  }
  if (uiCurrentScreen() == SCR_MAIN && !pet.awaitingStarter() && !pet.ceremony) {
    if (gymButtonHit(x, y)) { sfxPlay(SFX_TAP); gymCardOpen = true; return; }   // phase 34: the next leader is waiting
    if (gymDialHit(x, y) || stepPlateHit(x, y)) { sfxPlay(SFX_TAP); stepsOpen = true; return; }   // phase 35: how far
    if (!confirmUntil && teamButtonHit(x, y)) { sfxPlay(SFX_TAP); partyOpen = true; return; }      // phase 38: the team
  }
  if (pet.awaitingStarter()) {  // first game: region, then starter
    if (!starterRegionDone) {
      int r = regionPickTap(x, y, RPICK_FOR_START);
      if (r >= 0) {
        pet.setRegion((uint8_t)r);   // the region picked here is where eggs come from too
        starterRegionDone = true;
        sfxPlay(SFX_TAP);
      }
      return;
    }
    for (int i = 0; i < starterCountShown(pet.region); i++) {
      int ry = STARTER_ROW_Y + i * (STARTER_ROW_H + STARTER_ROW_GAP);
      if (x >= 70 && x <= 396 && y >= ry && y <= ry + STARTER_ROW_H) {
        pet.chooseStarter(starterOf(pet.region, (uint8_t)i));
        sfxPlay(SFX_TAP);
        break;
      }
    }
    return;
  }
  if (battleOpen) {
    battleTap(x, y);
    return;
  }
  if (playerOpen) {
    if (playerPage == 0 && y >= 32 && y < 68) {   // the name: rename yourself
      openKeyboardFor(KB_TRAINER);
      sfxPlay(SFX_TAP);
      return;
    }
    // the avatar is the only other live target; everything else backs out
    if (playerPage == 0 && x > CX - 40 && x < CX + 40 && y > 70 && y < 146) {
      pet.avatar = (uint8_t)((pet.avatar + 1) % AVATAR_COUNT);
      pet.flushSave();
      audioCry((int16_t)(1000 + pet.avatar));   // each trainer has its own jingle (cries.h)
      return;
    }
    playerOpen = false;
    return;
  }
  if (pickOpen) {
    pickTap(x, y);
    return;
  }
  if (lanOpen) {
    lanTap(x, y);
    return;
  }
  if (gymOpen && gymPick) {
    int r = regionPickTap(x, y, RPICK_FOR_GYMS);
    if (r >= 0) {
      gymRegion = (uint8_t)r;
      gymPage = 0;
      gymPick = false;
      sfxPlay(SFX_TAP);
      return;
    }
    if (y >= LANBTN_Y && y <= LANBTN_Y + LANBTN_H &&
        x >= LANBTN_X && x <= LANBTN_X + LANBTN_W) {   // LAN battle
      gymOpen = false; gymPick = false;
      lan.state = LINK_OFF;
      lanOpen = true;
      sfxPlay(SFX_TAP);
      return;
    }
    if (y > 380) { gymOpen = false; gymPick = false; }
    return;
  }
  if (gymOpen) {
    if (y >= GYMDIF_Y && y <= GYMDIF_Y + GYMDIF_H) {   // the difficulty pill
      gymHard = !gymHard;
      sfxPlay(SFX_TAP);
      return;
    }
    for (int i = 0; i < GYM_ROWS; i++) {
      uint8_t idx = gymPage * GYM_ROWS + i;
      if (idx >= TRAINER_COUNT) break;
      int ry = GYM_ROW_Y(i);
      if (x < 70 || x > 396 || y < ry || y > ry + 44) continue;
      if (!gymUnlocked(idx, gymHard)) { sfxPlay(SFX_DENY); return; }
      if (!pet.gymStepsOk(gymRegion, idx, gymHard)) {        // phase 34: walk there first
        sfxPlay(SFX_DENY);
        if (pet.gymSteps >= pet.gymStepsNeed(idx)) {       // phase 36: walked, the week is not up
          fpShowToast(S_GYM_WAIT_1, UI_BAR_WARN);
          gymWaitText(fpToastText, sizeof(fpToastText));
        } else {
          fpShowToast(S_STEPS_TO_FMT, UI_BAR_WARN);
          fpToastNum = pet.gymStepsNeed(idx) - pet.gymSteps;
        }
        return;
      }
      sfxPlay(SFX_TAP);
      if (!fitToFight()) { sfxPlay(SFX_DENY); fpShowToast(S_NEEDS_CENTER, UI_BAR_WARN); return; }
      gymOpen = false;
      pickTrainer = idx;
      pickHard = gymHard;
      pickPage = 0;
      pickDefault(squadCap(idx, gymHard));
      pickOpen = true;
      return;
    }
    gymOpen = false;
    return;
  }
  if (pet.hasLearnOffer()) {
    for (int i = 0; i < MOVE_SLOTS; i++) {
      int ry = LEARN_ROW_Y(i);
      if (x < 70 || x > 396 || y < ry || y > ry + 50) continue;
      sfxPlay(SFX_TAP);
      pet.acceptLearn(i);
      return;
    }
    if (x >= 70 && x <= 396 && y >= LEARN_SKIP_Y && y <= LEARN_SKIP_Y + 44) {
      sfxPlay(SFX_TAP);
      pet.declineLearn();
    }
    return;   // modal: nothing else on screen responds until it is answered
  }
  if (fpOpen) { fpTap(x, y); return; }
  if (arcadeView) { arcadeTap(x, y); return; }
  if (fpMenuCat) { funMenuTap(x, y); return; }
  if (trainOpen) { gamesGridTap(x, y); return; }
  // The menu is modal and has three independent ways out: the CLOSE row, a tap
  // anywhere on the dimmed area outside the panel, and any swipe (see onSwipe).
  // Deliberately no timeout: a menu that vanishes while you read it is worse
  // than one that lingers.
  if (menuOpen) {
    bool inPanel = (x >= MENU_X && x <= MENU_X + MENU_W &&
                    y >= MENU_Y && y <= MENU_Y + MENU_H);
    if (!inPanel) { menuOpen = false; return; }   // tap outside = back to the pet
    for (int i = 0; i < MENU_ROWS; i++) {
      int ry = MENU_ROW_Y(i);
      if (x < MENU_X + 18 || x > MENU_X + MENU_W - 18) continue;
      if (y < ry || y > ry + MENU_ROW_H) continue;
      sfxPlay(SFX_TAP);
      menuOpen = false;
      if (i == 0) { cardOpen = true; cardPage = 1; }   // straight to the stats page
      else if (i == 1) { galleryOpen = true; galleryPick = true; galleryPage = 0; rpickPage = 0; galleryDetail = 0; galleryDirty = true; }
      else if (i == 2) { openClock(); }
      else if (i == 3) {
        if (!pet.canRetireNow()) { sfxPlay(SFX_DENY); return; }
        choiceKind = 3; choiceUntil = millis() + 12000;
      }
      return;                                     // i == 4 is CLOSE: just shut
    }
    return;
  }
  if (movePickOpen) {
    uint8_t all[64];
    uint8_t n = learnableList(all, sizeof(all));
    for (uint8_t i = 0; i < MOVE_PICK_PER_PAGE; i++) {
      uint8_t idx = movePickPage * MOVE_PICK_PER_PAGE + i;
      if (idx >= n) break;
      int ry = MOVE_PICK_Y(i);
      if (x < 70 || x > 396 || y < ry || y > ry + 50) continue;
      sfxPlay(SFX_TAP);
      // Swapping for a move already in another slot would silently duplicate
      // it, so trade the two slots instead of overwriting.
      uint8_t *tgt = pickTargetMoves();
      for (int s = 0; s < MOVE_SLOTS; s++)
        if (tgt[s] == all[idx] && s != movePickSlot) tgt[s] = tgt[movePickSlot];
      tgt[movePickSlot] = all[idx];
      if (movePickParty) party.save(); else pet.flushSave();
      movePickOpen = false;
      return;
    }
    movePickOpen = false;   // tap anywhere else = back to the moves page
    return;
  }
  if (partyOpen) {
    partyTap(x, y);
    return;
  }
  if (galleryOpen) {
    if (galleryPick) {
      if (exitHit(x, y)) { galleryOpen = false; sfxPlay(SFX_TAP); return; }
      int r = regionPickTap(x, y, RPICK_FOR_DEX);
      if (r >= 0) {
        galleryRegion = (uint8_t)r;
        galleryPage = 0;
        galleryDetail = 0;
        galleryDirty = true;
        galleryPick = false;
        sfxPlay(SFX_TAP);
      } else if (y > 380) {
        galleryOpen = false;
      }
      return;
    }
    galleryTap(x, y);
    return;
  }
  if (kbOpen) {
    keyboardTap(x, y);
    return;
  }
  if (clockOpen) {
    clockTap(x, y);
    return;
  }
  if (pet.ceremony) return;  // no buttons during the farewell
  if (cardOpen) {
    if (cardPage == 0 && y < 84) openKeyboard();  // tap the name = rename
    else if (cardPage == 0 && megaBtnHit(x, y)) megaBtnTap();
    else if (cardPage == 2) {
      for (int i = 0; i < MOVE_SLOTS; i++) {   // tap a slot to change it
        int ry = MOVE_ROW_Y(i);
        if (x < 70 || x > 396 || y < ry || y > ry + 50) continue;
        sfxPlay(SFX_TAP);
        movePickParty = 0;      // the live pet
        movePickSlot = i;
        movePickPage = 0;
        movePickOpen = true;
        return;
      }
      cardOpen = false;            // anywhere else on the page still exits
    } else {
      cardOpen = false;
    }
    return;
  }
  if (tourOpen) { tourTap(x, y); return; }
  if (spdOpen) {
    spdTap(x, y);
    return;
  }
  if (gameOpen) {
    gameTap(x, y);
    return;
  }
  if (choiceKind) {          // decision dialog: action button (top) / keep (bottom)
    int c1t, c1b, c2t, c2b;
    uiConfirmRects(&c1t, &c1b, &c2t, &c2b);
    const bool inX = (x >= CONFIRM_BTN_X && x <= CONFIRM_BTN_X + CONFIRM_BTN_W);
    bool b1 = inX && y >= c1t && y <= c1b;   // action
    bool b2 = inX && y >= c2t && y <= c2b;   // keep / stay together
    if (choiceKind == 3) {          // retirement on request
      if (b1) pet.startRetire();
      // b2 is simply "no": nothing to decline, the row is always there
    } else if (choiceKind == 4) {          // evolve or keep: keep just waits for the retry time
      if (b1 && pet.canEvolveNow()) {
        int16_t old = pet.speciesId; pet.evolve(); evoPmd.load(old, pet.shiny);
        audioCry(pet.speciesId);
      }
    } else if (choiceKind == 2) {          // farewell
      if (b1) pet.startFarewell();
      else if (b2) pet.declineFarewell();
    }
    choiceKind = 0;
    return;
  }
  if (confirmUntil) {        // "release?" dialog: YES / NO
    if (timeOn(millis(), confirmUntil) && x >= 118 && x <= 218 && y >= 252 && y <= 304) {
      pet.release();
    }
    confirmUntil = 0;
    return;
  }
  if (foodOpen) { foodTap(x, y); return; }
  if (bathOpen) { bathMenuTap(x, y); return; }
  if (sleepOpen) { sleepMenuTap(x, y); return; }
  if (hubOpen) { hubTap(x, y); return; }
  if (shopOpen && mirrorItem >= 0) { mirrorTap(x, y); return; }
  if (shopOpen) { shopTap(x, y); return; }
  if (bagOpen) { bagTap(x, y); return; }
  if (trophyOpen) { trophyTap(x, y); return; }
  if (choresOpen) { choresTap(x, y); return; }
  if (piggyOpen) { piggyTap(x, y); return; }
  if (gymCardOpen) { gymCardTap(x, y); return; }
  if (stepsOpen) { stepsTap(x, y); return; }
  if (albumOpen) { albumTap(x, y); return; }
  if (diaryOpen) { diaryTap(x, y); return; }
  if (mailOpen) { mailOpen = false; return; }   // any tap folds the letter away
  if (mapOpen) { mapMenuTap(x, y); return; }
  if (placeScene) { placeTap(x, y); return; }
  if (missionsOpen) {                                       // the tabs: missions | adventure
    int tab = missionTabHit(x, y);
    if (tab >= 0) { questView = tab == 1; sfxPlay(SFX_TAP); return; }
  }
  if (missionsOpen || walletOpen) { missionsOpen = walletOpen = false; return; }
  if (hatPadTap(x, y)) return;
  if (feedMenuUntil) {       // food picker
    if (timeOn(millis(), feedMenuUntil) && y >= 288 && y <= 352 && x >= 68 && x <= 398) {
      int item = (x - 68) / 66;
      if (item >= 4) {
        giveMedicineFeedback(pet.giveMedicine());   // Fun Pack: the pill
      } else {
        eatItem = (uint8_t)item;
        if (item == 3) pet.feedCandy();
        else pet.feedBerry(item);
        sfxPlay(SFX_EAT);
      }
    }
    feedMenuUntil = 0;
    return;
  }
  if (int tb = topBarHit(x, y)) {
    sfxPlay(SFX_TAP);
    if (tb == 1) { missionsOpen = true; questView = false; }
    else hubOpen = true;
    return;
  }
  if (pet.isEgg()) {
    // the region pill first, or choosing a region would also crack the egg --
    // and a near miss is swallowed rather than counted, since three taps hatch
    if (eggRegionTap(x, y)) return;
    pet.eggTap();
    sfxPlay(SFX_TAP);
    if (!pet.isEgg()) audioCry(pet.speciesId);   // it just hatched
    return;
  }
  // ending buttons (same box): direct runaway; farewell opens a dialog.
  //
  // The runaway does NOT ask, deliberately. A pet you have to authorise to
  // leave is not really at stake, and neglect having teeth is the whole premise.
  // What was actually wrong is that a night's sleep could reach this state at
  // all -- fixed where it belongs, in the drain, by having the creature put
  // itself to bed (Pet::tick, autoSleep).
  if (x >= FAR_BTN_X && x <= FAR_BTN_X + FAR_BTN_W &&
      y >= FAR_BTN_Y && y <= FAR_BTN_Y + FAR_BTN_H) {
    if (pet.canRunawayNow()) { pet.startRunaway(); return; }
    if (pet.wantFarewellButton()) { choiceKind = 2; choiceUntil = millis() + 12000; return; }
  }
  for (int i = 0; i < BTN_COUNT; i++) {
    int dx = x - buttons[i].cx, dy = y - buttons[i].cy;
    if (dx * dx + dy * dy <= BTN_HIT * BTN_HIT) {
      if (uiButtonDisabled(i)) { sfxPlay(SFX_DENY); return; }
      sfxPlay(SFX_TAP);
      if (i == BTN_FOOD) { foodOpen = true; foodCat = -1; }
      else if (i == BTN_LIGHT) { if (pet.sleeping) pet.toggleLight(); else sleepOpen = true; }
      else if (i == BTN_BATH) bathOpen = true;
      else if (i == BTN_MAP) mapOpen = true;
      else if (!fpBlockedBySick()) trainOpen = true;   // BTN_PLAY: the games, by category
      return;
    }
  }
  // tapping the name/status band opens the menu. This band was inert before,
  // and it sits clear of inPetZone (which starts at y 95). It starts at y 12 so
  // the menu icon beside the clock (drawMenuHint) is inside it.
  if (y >= 12 && y < 94) {
    menuOpen = true;
    sfxPlay(SFX_TAP);
    return;
  }
  // tapping the creature = petting
  if (inPetZone(x, y)) {
    pet.caress();
    if (!pet.sleeping) {
      // the creature answers a pet now and then; every tap would be a racket
      static uint32_t lastCryAt = 0;
      // One sound per PET_CRY_GAP_MS, never a cry followed by a blip: tapping again and again to cheer it up
      // used to give the cry and then a chime on every tap after it. Inside the gap the hearts say it.
      // Only Kanto and Johto have cries: anything else (a Hoenn companion) must not stay silent on its first pet
      static uint32_t lastHeartAt = 0;
      uint32_t &lastAt = cryHas(pet.speciesId) ? lastCryAt : lastHeartAt;   // each sound keeps its own gap
      if (!lastAt || millis() - lastAt > PET_CRY_GAP_MS) {
        lastAt = millis() ? millis() : 1;
        if (cryHas(pet.speciesId)) audioCry(pet.speciesId);
        else sfxPlay(SFX_HEART);
      }
    }
  }
}

// The regional landscapes are SCN_OUT_H rows tall and used to stop above a flat panel. With the panel gone the
// ground carries on as a mirror of the picture's last rows, which reads as more field, not as a seam.
static void groundBelowLand(const uint16_t *land) {
  const int rows = 466 - SCN_OUT_H;
  for (int y = 0; y < rows; y++) {
    const int src = SCN_OUT_H - 1 - (y < SCN_OUT_H ? y : SCN_OUT_H - 1);
    gfx->draw16bitRGBBitmap(0, SCN_OUT_H + y, (uint16_t *)(land + (size_t)src * SCN_OUT_W), SCN_OUT_W, 1);
  }
}

// ---------- render ----------

bool gNight = false;  // real night, by the RTC hour: set by render(). Sleeping does NOT make it night.

// The species accent is picked to read on the dark night sky; on the pale
// morning / afternoon / sunset skies a yellow or light-blue name all but vanishes.
// Darkening it toward black keeps the hue and gives the contrast back.
static uint16_t nameOnSky(uint16_t accent) {
  return lerp565(accent, RGB565_BLACK, 11, 20);
}
bool gOnPainting = false;   // a painted picture is behind the header
bool gDarkBg = false;   // a dark painted picture is behind the header: write in the night ink
uint16_t inkColor() { return gNight || gDarkBg ? UI_INK_NIGHT : UI_INK; }

// ---------- background scene: type biome + real RTC time ----------

#define C565(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#define HORIZON 232  // line where the sky meets the ground

uint16_t lerp565(uint16_t a, uint16_t b, int i, int n) {
  if (n <= 0) return a;
  int ar = (a >> 11) & 31, ag = (a >> 5) & 63, ab = a & 31;
  int br = (b >> 11) & 31, bg = (b >> 5) & 63, bb = b & 31;
  return (uint16_t)((((ar + (br - ar) * i / n) << 11)) |
                    (((ag + (bg - ag) * i / n) << 5)) | (ab + (bb - ab) * i / n));
}

// biome of the live creature (eggs are always meadow) unless overridden
// the Default background: the creature's own painted place, once it has hatched
static bool ownPlaceShown() {
  return !pet.isEgg() && pet.speciesId >= 1 && pet.speciesId <= (int16_t)(sizeof(HABITAT_OF) - 1);
}
static uint8_t sceneBiome() {
  if (gBiomeOverride >= 0) return (uint8_t)gBiomeOverride;
  if (pet.sceneryPick >= 0 && pet.sceneryPick < BIOME_COUNT) return (uint8_t)pet.sceneryPick;
  return pet.isEgg() ? BIOME_MEADOW : DEX_TBL[pet.speciesId].biome;
}

// hour of day 0-23 (from the real time cached every 30s; 13 if there is no clock)
int sceneHour() {
  uint32_t e = pet.lastSeenEpoch;
  return e ? (int)((e / 3600) % 24) : 13;
}

// ground of each biome by day (at night it blends toward the night blue)
static const uint16_t BIOME_SOIL[BIOME_COUNT] = {
  C565(0x7e, 0xc0, 0x7f),  // BIOME_MEADOW
  C565(0xdc, 0xca, 0x94),  // BIOME_BEACH (sand)
  C565(0x3f, 0x78, 0x4c),  // BIOME_FOREST
  C565(0x5e, 0x40, 0x3c),  // BIOME_VOLCANO (dark basalt)
  C565(0xa8, 0x90, 0x6a),  // BIOME_MOUNTAIN
  C565(0xe6, 0xee, 0xf5),  // BIOME_SNOW
  C565(0x5e, 0x5a, 0x6e),  // BIOME_GRAVEYARD (cold violet-grey earth)
};

// One puffy cloud: a flat-bottomed body of overlapping circles, a soft shadow
// band under it and a highlight on the top puffs.
static void drawCloud(int cx, int cy, int s, uint16_t col, uint16_t shade) {
  // s = scale in percent
  auto px = [&](int v) { return v * s / 100; };
  int r1 = px(17), r2 = px(13), r3 = px(11), r4 = px(9);
  // shadow body, one step lower
  gfx->fillRoundRect(cx - px(30), cy + px(2), px(60), px(14), px(7), shade);
  gfx->fillCircle(cx + px(20), cy + px(5), r3, shade);
  gfx->fillCircle(cx - px(20), cy + px(6), r4, shade);
  // main body
  gfx->fillRoundRect(cx - px(30), cy - px(2), px(60), px(14), px(7), col);
  gfx->fillCircle(cx - px(2), cy - px(6), r1, col);
  gfx->fillCircle(cx + px(18), cy + px(1), r2, col);
  gfx->fillCircle(cx - px(19), cy + px(3), r3, col);
  gfx->fillCircle(cx + px(30), cy + px(6), r4, col);
  gfx->fillCircle(cx - px(30), cy + px(7), r4, col);
}

void drawClouds(uint32_t now, uint16_t col, uint16_t shade) {
  static const int Y[3] = { 62, 108, 170 };
  static const int S[3] = { 120, 80, 100 };
  static const int OFS[3] = { 0, 190, 360 };
  static const int DIV[3] = { 70, 110, 90 };  // ms per px: far clouds drift slower
  for (int k = 0; k < 3; k++) {
    int cx = (int)((now / DIV[k] + OFS[k]) % 600) - 70;
    drawCloud(cx, Y[k], S[k], col, shade);
  }
}

// Sun: a stepped halo blended into the sky, slowly turning rays, a disc and a
// small highlight. 'sky' is the sky colour at the sun's height.
static void drawSun(int cx, int cy, int r, uint16_t core, uint16_t sky, uint32_t now) {
  for (int i = 0; i < 4; i++)
    gfx->fillCircle(cx, cy, r + 30 - i * 8, lerp565(sky, core, i + 1, 9));
  float a0 = (now % 24000) * (2.0f * PI / 24000.0f);
  for (int k = 0; k < 8; k++) {
    float a = a0 + k * (PI / 4.0f);
    float ca = cosf(a), sa = sinf(a), cb = cosf(a + 0.16f), sb = sinf(a + 0.16f);
    int r0 = r + 4, r1 = r + (k & 1 ? 20 : 28);
    gfx->fillTriangle(cx + (int)(ca * r0), cy + (int)(sa * r0),
                      cx + (int)(cb * r0), cy + (int)(sb * r0),
                      cx + (int)(ca * r1 + cb * r1) / 2, cy + (int)(sa * r1 + sb * r1) / 2,
                      lerp565(sky, core, 6, 9));
  }
  gfx->fillCircle(cx, cy, r, core);
  gfx->fillCircle(cx, cy, r - 5, lerp565(core, C565(0xff, 0xff, 0xff), 1, 3));
  gfx->fillCircle(cx - r / 3, cy - r / 3, r / 4, C565(0xff, 0xff, 0xff));
}

// Stars: random spots inside the round panel, rolled on first use. Each one
// twinkles on its own period and phase; the bright ones get a small cross.
static void drawStars(uint32_t now, uint16_t top, uint16_t bot, int yMax) {
  static struct { int16_t x, y; uint16_t period, phase; uint8_t size; } st[STAR_COUNT];
  static bool rolled = false;
  if (!rolled) {
    for (int i = 0; i < STAR_COUNT; i++) {
      int x, y;
      do {  // inside the circle (centre 233,233 radius 215), clear of the bottom row
        x = 20 + random(426); y = 24 + random(yMax - 24);
      } while ((x - 233) * (x - 233) + (y - 233) * (y - 233) > 215 * 215);
      st[i] = { (int16_t)x, (int16_t)y, (uint16_t)(1400 + random(2600)),
                (uint16_t)random(4000), (uint8_t)(random(4) == 0 ? 2 : 1) };
    }
    rolled = true;
  }
  for (int i = 0; i < STAR_COUNT; i++) {
    // triangle wave 0..8 over the period
    int t = (int)((now + st[i].phase) % st[i].period) * 16 / st[i].period;
    int b = t < 8 ? t : 16 - t;
    int sy = st[i].y;
    uint16_t sky = lerp565(top, bot, sy, HORIZON);
    uint16_t c = lerp565(sky, C565(0xff, 0xff, 0xf0), 3 + b, 11);
    int sz = st[i].size * 2;
    gfx->fillRect(st[i].x, sy, sz, sz, c);
    if (st[i].size == 2 && b >= 5) {  // sparkle cross
      uint16_t d = lerp565(sky, c, 1, 2);
      gfx->fillRect(st[i].x - 3, sy + 1, 10, 2, d);
      gfx->fillRect(st[i].x + 1, sy - 3, 2, 10, d);
    }
  }
}

// Moon: soft halo, then a crescent painted row by row (moon disc minus a
// shifted cut-out disc), so the dark side stays the halo and never pokes
// outside the moon's outline.
static void drawMoon(int cx, int cy, uint16_t sky) {
  const int R = 26, CR = 22, cutX = cx + 12;
  for (int i = 0; i < 4; i++)
    gfx->fillCircle(cx, cy, 50 - i * 6, lerp565(sky, C565(0xb8, 0xc4, 0xe0), i + 1, 12));
  uint16_t lit = C565(0xf2, 0xf0, 0xdc);
  for (int dy = -R; dy <= R; dy++) {
    int mw = (int)sqrtf((float)(R * R - dy * dy));
    int x0 = cx - mw, x1 = cx + mw;                  // moon span on this row
    if (abs(dy) >= CR) { gfx->fillRect(x0, cy + dy, x1 - x0 + 1, 1, lit); continue; }
    int cw = (int)sqrtf((float)(CR * CR - dy * dy));
    int c0 = cutX - cw;                                // cut-out span starts here
    if (c0 > x0) gfx->fillRect(x0, cy + dy, min(c0, x1 + 1) - x0, 1, lit);
    if (cutX + cw < x1) gfx->fillRect(cutX + cw + 1, cy + dy, x1 - cutX - cw, 1, lit);
  }
  uint16_t cr = C565(0xd6, 0xd6, 0xc2);              // craters, all inside the lit part
  gfx->fillCircle(cx - 18, cy + 8, 3, cr);
  gfx->fillCircle(cx - 20, cy - 8, 2, cr);
  gfx->fillCircle(cx - 12, cy + 18, 2, cr);
}

// Volcano biome, in the forest's style: layered tones lit from the sun side, and
// hand-built shapes rather than flat triangles. Back to front: a jagged distant
// range with a small second cone, a smoke plume lit from below, the main cone
// (craggy scanline-built edges, four rock tones, eroded gullies, a rim warmed by
// the crater), lava streams, an occasional eruption burst and lava bombs, glowing
// ground cracks, a small SLUGMA crawling far back, faceted boulders and a charred
// dead tree. The cone sits left of centre so its plume stays clear of the sun and
// moon (upper right). Keep the ground's lower left clear: poops land there (see
// drawPoops). The step counter covers the far left, the HUD everything below ~310.

// Cheap deterministic noise 0..255: fixed per (a, seed), so edges never shimmer.
static int volNoise(int a, int seed) {
  uint32_t v = (uint32_t)a * 374761393u + (uint32_t)seed * 668265263u;
  v = (v ^ (v >> 13)) * 1274126177u;
  return (int)((v >> 16) & 0xff);
}

// A boulder: a fan of facets around a noisy outline, tone chosen by the facet's
// facing (lit toward the upper right), with a lava rim-light on the lower left.
static void volBoulder(int cx, int cy, int r, int seed, bool night, uint16_t lava) {
  uint16_t t[4];
  if (night) { t[0] = C565(0x0c, 0x08, 0x0e); t[1] = C565(0x18, 0x12, 0x18); t[2] = C565(0x24, 0x1c, 0x24); t[3] = C565(0x34, 0x28, 0x30); }
  else       { t[0] = C565(0x2a, 0x1e, 0x22); t[1] = C565(0x42, 0x30, 0x34); t[2] = C565(0x5e, 0x46, 0x46); t[3] = C565(0x80, 0x60, 0x58); }
  const int N = 8;
  int vx[N + 1], vy[N + 1];
  for (int i = 0; i < N; i++) {
    float an = i * 6.2832f / N;
    int rr = r * (78 + volNoise(i, seed) % 30) / 100;
    vx[i] = cx + (int)(cosf(an) * rr * 1.25f);                // wider than tall: it sits on the ground
    vy[i] = cy + (int)(sinf(an) * rr * 0.8f);
  }
  vx[N] = vx[0]; vy[N] = vy[0];
  for (int i = 0; i < N; i++) {
    float an = (i + 0.5f) * 6.2832f / N;                       // facet facing; y is down, so up-right is negative sin
    float lit = cosf(an) * 0.6f - sinf(an) * 0.8f;             // dot with the sun direction
    uint16_t c = lit > 0.75f ? t[3] : (lit > 0.2f ? t[2] : (lit > -0.4f ? t[1] : t[0]));
    gfx->fillTriangle(cx, cy - r / 6, vx[i], vy[i], vx[i + 1], vy[i + 1], c);
  }
  uint16_t rim = lerp565(t[0], lava, 1, 2);                    // lava glow along the lower-left edge
  for (int i = 3; i <= 5; i++) gfx->drawLine(vx[i], vy[i], vx[i + 1], vy[i + 1], rim);
}

// Charred dead tree: forked bare limbs, a lit edge, and ember cracks that pulse.
// Thickness steps down limb by limb; the tips sway.
static void volDeadTree(int cx, int footY, uint32_t now, float sway, bool night, uint16_t lava) {
  uint16_t ch  = night ? C565(0x14, 0x0e, 0x10) : C565(0x2e, 0x22, 0x22);
  uint16_t chL = night ? C565(0x24, 0x1a, 0x1c) : C565(0x58, 0x40, 0x3a);
  static const int16_t LB[12][5] = {                          // x0 y0 x1 y1 width
    { 0, 0, -3, -50, 4 }, { -3, -50, 2, -96, 3 },
    { -3, -50, -26, -74, 2 }, { -26, -74, -38, -98, 2 },
    { -3, -56, 22, -72, 2 }, { 22, -72, 34, -100, 2 },
    { 2, -96, -12, -122, 2 }, { 2, -96, 16, -118, 2 },
    { -38, -98, -47, -110, 1 }, { 34, -100, 45, -111, 1 },
    { -12, -122, -18, -136, 1 }, { 16, -118, 25, -132, 1 } };
  for (int i = 0; i < 4; i++)                                // root flare
    gfx->fillTriangle(cx + (i < 2 ? -14 : 14), footY + 2, cx + (i < 2 ? -4 : 4), footY - 14, cx + (i < 2 ? -4 : 4), footY + 2, ch);
  for (int i = 0; i < 12; i++) {
    int x0 = cx + LB[i][0] + (int)(sway * -LB[i][1] / 100.0f), y0 = footY + LB[i][1];
    int x1 = cx + LB[i][2] + (int)(sway * -LB[i][3] / 100.0f), y1 = footY + LB[i][3];
    for (int w = 0; w < LB[i][4]; w++) gfx->drawLine(x0 + w - LB[i][4] / 2, y0, x1 + w - LB[i][4] / 2, y1, ch);
    gfx->drawLine(x0 + LB[i][4] / 2, y0, x1 + LB[i][4] / 2, y1, chL);            // lit right edge
  }
  float pulse = (sinf(now / 600.0f) + 1.0f) * 0.5f;
  uint16_t ember = lerp565(lava, C565(0xff, 0xd0, 0x58), (int)(pulse * 4), 8);
  static const int8_t EM[5][3] = { { -1, -14, 8 }, { 0, -30, 6 }, { -3, -52, 6 }, { 1, -74, 7 }, { -27, -80, 5 } };
  for (int i = 0; i < 5; i++)                                // glowing cracks in the char
    gfx->fillRect(cx + EM[i][0] + (int)(sway * -EM[i][1] / 100.0f), footY + EM[i][1], 1, EM[i][2], ember);
}

// A small SLUGMA creeping along the ground far behind the pet. Loaded once on
// entering the volcano (~140 KB of PSRAM) and freed when the biome changes.
static PmdMon gVolcanoMon;
static bool gVolcanoTried = false;

static void drawVolcano(uint32_t now, bool night, uint16_t top, uint16_t bot) {
  const int VX = 170, VT = HORIZON - 104, B = HORIZON + 2;   // crater centre, cone top, base
  float pulse = (sinf(now / 420.0f) + 1.0f) * 0.5f;          // 0..1
  uint16_t rockD = night ? C565(0x0e, 0x0a, 0x10) : C565(0x34, 0x24, 0x28);
  uint16_t rock  = night ? C565(0x1c, 0x16, 0x1c) : C565(0x56, 0x3e, 0x40);
  uint16_t rockM = night ? C565(0x2a, 0x20, 0x28) : C565(0x74, 0x52, 0x4c);
  uint16_t rockL = night ? C565(0x3a, 0x2e, 0x36) : C565(0x98, 0x6c, 0x60);
  uint16_t lava  = lerp565(C565(0xe8, 0x4a, 0x14), C565(0xff, 0x9a, 0x2a), (int)(pulse * 8), 8);
  uint16_t hot   = C565(0xff, 0xd0, 0x58);
  auto skyAt = [&](int y) { return lerp565(top, bot, y < 0 ? 0 : y, HORIZON); };
  auto hw = [&](int y) { return 26 + (y - VT) * 100 / (B - VT); };   // cone half-width at y
  auto seg = [&](int x0, int x1, int y, uint16_t c) { if (x1 > x0) gfx->fillRect(x0, y, x1 - x0, 2, c); };

  // heat glow along the horizon, then a jagged distant range and a small far cone
  gfx->fillRect(0, HORIZON - 12, 466, 14, lerp565(skyAt(HORIZON), lava, 1, 7));
  uint16_t far = lerp565(rock, skyAt(HORIZON - 40), 1, 2);
  for (int x = -10; x < 480; x += 14) {                      // ridge profile interpolated between noisy peaks
    int h1 = 14 + volNoise(x / 14, 11) % 30, h2 = 14 + volNoise(x / 14 + 1, 11) % 30;
    gfx->fillTriangle(x, B, x + 14, B, x, B - h1, far);
    gfx->fillTriangle(x + 14, B, x + 14, B - h2, x, B - h1, far);
  }
  gfx->fillTriangle(330, B, 480, B, 400, HORIZON - 54, far);                              // far second cone
  gfx->fillRect(393, HORIZON - 56, 14, 3, lerp565(far, lava, 1, 3 + (int)(pulse * 1)));  // its faint crater glow

  // smoke: puffs rise, grow and fade; each is a dark body with a lighter disc
  // low on it, so the young ones read as lit orange from the crater below
  uint16_t smoke = night ? C565(0x34, 0x2c, 0x3c) : C565(0x5c, 0x4a, 0x50);
  for (int k = 0; k < 7; k++) {
    int t = (int)((now / 36 + k * 31) % 217);               // 0..216 life of one puff
    int y = VT - 6 - t;
    int x = VX + 6 + t / 3 + (int)(sinf((t + k * 20) / 22.0f) * 8);
    int r = 10 + t / 8;
    uint16_t c = lerp565(smoke, skyAt(y), t, 217);
    uint16_t glowC = t < 90 ? lerp565(c, lava, 90 - t, 260) : lerp565(c, C565(0xff, 0xff, 0xff), 1, night ? 14 : 8);
    gfx->fillCircle(x, y, r, c);
    gfx->fillCircle(x + 1, y + r / 4, r * 65 / 100, glowC);
  }

  // lightning flickering inside the plume every few seconds
  if (now % 5200 < 140) {
    int lx = VX + 30, ly = VT - 120;
    uint16_t bolt = C565(0xff, 0xf4, 0xc8);
    static const int8_t Z[5][2] = { { 0, 0 }, { -9, 14 }, { 6, 28 }, { -8, 44 }, { 2, 62 } };
    for (int i = 0; i < 4; i++) {
      gfx->drawLine(lx + Z[i][0], ly + Z[i][1], lx + Z[i + 1][0], ly + Z[i + 1][1], bolt);
      gfx->drawLine(lx + Z[i][0] + 1, ly + Z[i][1], lx + Z[i + 1][0] + 1, ly + Z[i + 1][1], bolt);
    }
  }

  // main cone, one 2 px scanline at a time: noisy edges, four rock bands whose
  // borders wobble, lava warmth near the rim, and rock/light specks
  for (int y = VT; y <= B; y += 2) {
    int w = hw(y);
    int xl = VX - w + volNoise(y / 4, 1) % 5 - 2, xr = VX + w + volNoise(y / 4, 2) % 5 - 2, W = xr - xl;   // noise per 8 px: craggy, not stair-stepped
    int wob = (int)(sinf(y / 9.0f) * 4.0f);
    int b1 = xl + W * 30 / 100 + wob + volNoise(y, 3) % 7 - 3;
    int b2 = xl + W * 55 / 100 - wob + volNoise(y, 4) % 7 - 3;
    int b3 = xl + W * 76 / 100 + wob + volNoise(y, 5) % 7 - 3;
    int k = y < VT + 30 ? (30 - (y - VT)) * (50 + (int)(pulse * 14)) / 30 : 0;   // lava warmth, 0..~64
    seg(xl, b1, y, k ? lerp565(rockD, lava, k, 160) : rockD);
    seg(b1, b2, y, k ? lerp565(rock, lava, k, 160) : rock);
    seg(b2, b3, y, k ? lerp565(rockM, lava, k, 160) : rockM);
    seg(b3, xr, y, k ? lerp565(rockL, lava, k, 160) : rockL);
    if (volNoise(y, 6) < 70 && W > 4) gfx->fillRect(xl + volNoise(y, 7) % W, y, 3, 2, rockD);
    if (volNoise(y, 8) < 60 && xr > b3 + 3) gfx->fillRect(b3 + volNoise(y, 9) % (xr - b3 - 2), y, 2, 2, lerp565(rockL, C565(0xff, 0xff, 0xff), 1, 6));
  }
  for (int g = 0; g < 6; g++)                                // eroded gullies fanning from the rim
    for (int y = VT + 12; y < B - 4; y += 3) {
      int x = VX + (g * 46 - 115) * (y - VT) / (B - VT) + volNoise(y + g * 31, 12) % 5 - 2;
      gfx->fillRect(x, y, 2, 3, rockD);
    }
  volBoulder(VX - 98, B + 6, 8, 5, night, lava);              // a few boulders at the foot
  volBoulder(VX + 58, B + 8, 9, 6, night, lava);
  volBoulder(VX + 108, B + 4, 6, 7, night, lava);

  // crater: a rocky lip, a dark throat, a lava lake with a hot centre and bubbles
  gfx->fillRoundRect(VX - 34, VT - 9, 68, 17, 8, rockM);
  gfx->fillRoundRect(VX - 34, VT - 9, 68, 5, 3, rockL);                       // lit lip
  gfx->fillRoundRect(VX - 28, VT - 6, 56, 11, 5, rockD);
  gfx->fillRoundRect(VX - 25, VT - 5, 50, 9, 4, lava);
  gfx->fillRoundRect(VX - 13, VT - 3, 26, 4, 2, hot);
  for (int i = 0; i < 3; i++)                                                  // bubbles popping
    if ((now / 260 + i * 2) % 5 < 2) gfx->fillCircle(VX - 16 + i * 16 + (int)(sinf(now / 300.0f + i) * 3), VT - 3, 2, hot);

  // lava streams, wiggling, white-hot at the top, with a bright core and a glow at the foot
  const int SX[3] = { VX - 10, VX + 8, VX + 18 };
  const int SD[3] = { -34, -4, 40 };                         // total drift of each stream
  const int SL[3] = { 96, 70, 100 };                         // length
  for (int i = 0; i < 3; i++) {
    for (int y = 0; y < SL[i]; y += 2) {
      int x = SX[i] + SD[i] * y / SL[i] + (int)(sinf(y / 9.0f + i * 2) * 3);
      gfx->fillRect(x - 3, VT + 4 + y, 7, 3, lerp565(lava, rockD, 1, 5));   // dark crust edge
      gfx->fillRect(x - 2, VT + 4 + y, 5, 3, y < 10 ? hot : lava);
      gfx->fillRect(x - 1, VT + 4 + y, 2, 3, lerp565(lava, hot, 1, 2));     // core
      if (y > 20 && volNoise(y + i * 17, 16) < 50) gfx->fillRect(x - 2, VT + 4 + y, 5, 3, lerp565(lava, rockD, 2, 3));   // cooled crust patches
    }
    int fx = SX[i] + SD[i];
    if (VT + 4 + SL[i] > B - 14) gfx->fillCircle(fx, B - 2, 6 + (int)(pulse * 2), lerp565(rock, lava, 1, 2));
  }

  // every ~9 s the crater erupts for a second: a fountain of sparks and a flare
  uint32_t ep = now % 9000;
  if (ep < 1100) {
    int et = (int)(ep * 100 / 1100);                         // 0..99
    gfx->fillCircle(VX, VT - 2, 16 * (100 - et) / 100 + 4, lerp565(lava, hot, 1, 2));
    for (int i = 0; i < 16; i++) {
      int dx = (volNoise(i, 17) % 121) - 60, vy = 70 + volNoise(i, 18) % 70;
      int x = VX + dx * et / 100, y = VT - vy * et / 100 + 90 * et * et / 10000;
      if (y > 14 && y < B - 4) gfx->fillRect(x, y, 3, 3, i & 1 ? hot : lava);
    }
  }

  // lava bombs: thrown from the crater on arcs, trailing sparks
  static const int8_t BVX[4] = { -92, -40, 56, 104 };         // horizontal reach
  static const uint8_t BH[4] = { 130, 104, 120, 90 };         // arc height
  for (int k = 0; k < 4; k++) {
    for (int tr = 0; tr < 3; tr++) {                         // head, then two fading trail dots
      int ph = (int)((now / 12 + k * 50) % 210) - tr * 5;     // 0..209, tr steps back in time
      if (ph < 0 || ph >= 150) continue;
      int x = VX + BVX[k] * ph / 150;
      int y = VT - 4 * BH[k] * ph * (150 - ph) / (150 * 150);
      uint16_t c = tr == 0 ? hot : (tr == 1 ? lava : lerp565(skyAt(y), lava, 1, 2));
      int sz = tr == 0 ? 5 : (tr == 1 ? 4 : 3);
      if (y > 14 && y < B - 4) gfx->fillRect(x - sz / 2, y - sz / 2, sz, sz, c);
    }
  }

  // cracked ground: thin jagged fissures with dim lava showing through, kept to
  // the edges and well under the stream brightness so the pet stays the focus
  static const int16_t CK[5][8][2] = {                        // x,y points, x < 0 ends the line
    { { 332, 236 }, { 348, 248 }, { 338, 262 }, { 362, 274 }, { 354, 290 }, { 378, 304 }, { -1, 0 } },
    { { 348, 248 }, { 372, 254 }, { 390, 246 }, { -1, 0 } },
    { { 414, 240 }, { 426, 256 }, { 416, 270 }, { 442, 284 }, { -1, 0 } },
    { { 112, 238 }, { 126, 250 }, { 116, 262 }, { 138, 272 }, { -1, 0 } },
    { { 262, 246 }, { 274, 260 }, { 266, 274 }, { 286, 286 }, { -1, 0 } } };
  uint16_t crack = lerp565(lerp565(rockD, lava, 5, 8), lava, (int)(pulse * 3), 8);
  for (int c = 0; c < 5; c++)
    for (int i = 0; CK[c][i + 1][0] >= 0; i++) {
      int x0 = CK[c][i][0], y0 = CK[c][i][1], x1 = CK[c][i + 1][0], y1 = CK[c][i + 1][1];
      gfx->drawLine(x0 - 1, y0, x1 - 1, y1, rockD);           // dark lip either side
      gfx->drawLine(x0 + 1, y0, x1 + 1, y1, rockD);
      gfx->drawLine(x0, y0, x1, y1, crack);
    }

  // a SLUGMA creeping along behind the pet, slowly
  if (!gVolcanoTried) { gVolcanoTried = true; gVolcanoMon.load(218, false); }
  if (gVolcanoMon.loaded) {
    const uint32_t P = 34000;
    uint32_t u = now % (2 * P);
    bool right = u < P;
    uint32_t tri = right ? u : 2 * P - u;
    int x = 250 + (int)(100ULL * tri / P);
    uint8_t act = right ? PMD_WALKR : PMD_WALKL;
    if (!gVolcanoMon.has(act)) act = PMD_IDLE;
    drawPmdActZ(gVolcanoMon, act, x, 262, now, true, false, 2, 70, 220);
  }

  // faceted boulders in front, on the right and the middle ground
  volBoulder(412, 296, 17, 1, night, lava);
  volBoulder(380, 302, 10, 2, night, lava);
  volBoulder(306, 292, 11, 3, night, lava);
  volBoulder(452, 300, 12, 4, night, lava);
  // the charred tree last, so it stands in front
  volDeadTree(436, 274, now, sinf(now / 1700.0f) * 2.0f, night, lava);

  // ash drifting down across the sky, embers rising from the crater
  for (int a = 0; a < 14; a++) {
    int x = (a * 67 + (int)(now / 70) + a * a * 5) % 466;
    int y = (a * 41 + (int)(now / 34)) % (HORIZON - 30) + 24;
    gfx->fillRect(x, y, 2, 2, lerp565(skyAt(y), rockD, 1, 2));
  }
  for (int e = 0; e < 8; e++) {
    int life = (int)((now / (14 + e * 2) + e * 53) % 190);
    int x0 = VX - 20 + e * 6;
    int y0 = VT;
    int x = x0 + (int)(sinf((life + e * 17) / 14.0f) * 10);
    int y = y0 - life;
    if (y < 20) continue;
    gfx->fillRect(x, y, life < 120 ? 3 : 2, life < 120 ? 3 : 2, life < 120 ? hot : lava);
  }
}

// Beach biome: a hazy island and a sailboat on a banded sea whose crests drift
// at depth-scaled speeds, a glitter path under the sun or moon, gulls by day, a
// tide that washes foam in and out over wet sand, an EXEGGUTOR pacing the
// shore, a WINGULL overhead and shells.
// The sea horizon is higher than HORIZON so there is room for water above the
// pet; the lower left stays bare (poops land there, see drawPoops).
#define SEA_TOP 176   // sea horizon y

// A small EXEGGUTOR strolls the shore far behind the pet and a WINGULL flies
// over. Each PMD sprite (~140 KB of PSRAM) is loaded once on entering the beach
// and freed when the biome changes.
static PmdMon gBeachMon;
static PmdMon gBeachBird;          // WINGULL, wheeling across the sky by day
static bool gBeachBirdTried = false;
static bool gBeachTried = false;   // one load attempt per visit: no SD must not retry every frame

static void drawBeach(uint32_t now, bool night, int h, uint16_t top, uint16_t bot, uint16_t soil) {
  bool sunset = !night && h >= 18, sunrise = !night && h < 8;
  auto skyAt = [&](int y) { return lerp565(top, bot, y < 0 ? 0 : y, HORIZON); };

  uint16_t farC, nearC;
  if (night)  { farC = C565(0x1e, 0x38, 0x58); nearC = C565(0x0c, 0x1c, 0x34); }
  else        { farC = C565(0x86, 0xcc, 0xdc); nearC = C565(0x2a, 0x82, 0xb0); }
  if (sunset || sunrise) {                                  // tint the water by the sky
    farC = lerp565(farC, bot, 1, 3);
    nearC = lerp565(nearC, bot, 1, 5);
  }
  uint16_t crest = night ? lerp565(nearC, C565(0x8a, 0xa8, 0xd0), 1, 3) : lerp565(farC, C565(0xff, 0xff, 0xff), 2, 3);

  // distant island and sailboat sit on the horizon, hazed toward the sky
  uint16_t isl = lerp565(night ? C565(0x10, 0x20, 0x1c) : C565(0x3e, 0x72, 0x56), skyAt(SEA_TOP), 1, 3);
  gfx->fillCircle(408, SEA_TOP + 2, 24, isl);
  gfx->fillCircle(380, SEA_TOP + 4, 15, isl);
  if (!night) {
    int bob = (int)(sinf(now / 700.0f) * 1.5f);
    int bx = 172;
    gfx->fillTriangle(bx - 1, SEA_TOP - 22 + bob, bx - 1, SEA_TOP - 4 + bob, bx + 11, SEA_TOP - 4 + bob, C565(0xff, 0xff, 0xff));
    gfx->fillTriangle(bx - 3, SEA_TOP - 17 + bob, bx - 3, SEA_TOP - 4 + bob, bx - 13, SEA_TOP - 4 + bob, lerp565(C565(0xff, 0xff, 0xff), skyAt(SEA_TOP), 1, 4));
    gfx->fillRect(bx - 12, SEA_TOP - 3 + bob, 26, 3, C565(0x7a, 0x4a, 0x30));
  }

  // sea: depth bands, haze at the horizon
  const int ROWS = 6, RH = 11;
  for (int r = 0; r < ROWS; r++)
    gfx->fillRect(0, SEA_TOP + r * RH, 466, RH, lerp565(farC, nearC, r, ROWS - 1));
  gfx->fillRect(0, SEA_TOP, 466, 3, lerp565(skyAt(SEA_TOP), farC, 1, 2));

  // drifting crests: farther rows are slower and shorter (parallax)
  for (int r = 0; r < ROWS; r++) {
    int y0 = SEA_TOP + r * RH;
    for (int k = 0; k < 7; k++) {
      int x = ((k * 83 + r * 37) + (int)(now / (52 - r * 6))) % 540 - 40;
      int yy = y0 + 5 + (int)(sinf(now / 520.0f + k + r) * 2);
      int w = 10 + r * 5;
      gfx->fillRect(x, yy, w, 2, crest);
      gfx->fillRect(x + w / 3, yy + 2, w / 3, 1, lerp565(lerp565(farC, nearC, r, ROWS - 1), crest, 1, 2));
    }
  }

  // glitter path under the sun (or moon): flickering dashes that widen toward us
  int gx = sunset ? 233 : 360;
  uint16_t gl = night ? C565(0xd8, 0xe0, 0xf0) : C565(0xff, 0xf4, 0xd0);
  for (int r = 0; r < ROWS; r++)
    for (int k = 0; k < 4; k++) {
      if ((now / 140 + k * 2 + r * 3) % 4 == 0) continue;     // flicker
      int dx = (int)(sinf(now / 420.0f + k * 1.9f + r) * (5 + r * 5));
      int w = 4 + r * 2;
      gfx->fillRect(gx + dx - w / 2, SEA_TOP + r * RH + 2 + k * 2, w, 1, gl);
    }

  // sand, then the tide: per column the water reaches ye(x), wet sand just beyond
  gfx->fillRect(0, SEA_TOP + ROWS * RH, 466, 466 - (SEA_TOP + ROWS * RH), soil);
  uint16_t wet = lerp565(soil, night ? C565(0x08, 0x0c, 0x18) : C565(0x70, 0x5a, 0x3c), 1, 4);
  for (int x = 0; x < 466; x += 4) {
    int ye = 252 + (int)(sinf(now / 1100.0f + x / 46.0f) * 6);
    gfx->fillRect(x, SEA_TOP + ROWS * RH, 4, ye - (SEA_TOP + ROWS * RH), nearC);
    gfx->fillRect(x, ye, 4, 14, wet);
    gfx->fillRect(x, ye - 1, 4, 3, night ? C565(0xa8, 0xc0, 0xe0) : C565(0xff, 0xff, 0xff));      // foam line
    if (((x / 4) + (int)(now / 300)) % 3) gfx->fillRect(x, ye + 5, 4, 1, lerp565(wet, crest, 1, 2));  // thin trail
  }

  // a WINGULL crossing the sky by day, turning round at each edge: the same
  // triangle-wave beat as the walkers, with a slow bob. Its walk cycle is the
  // wingbeat, so the walk action doubles as flying.
  if (!night && !gBeachBirdTried) { gBeachBirdTried = true; gBeachBird.load(278, false); }
  if (!night && gBeachBird.loaded) {
    const uint32_t P = 17000;
    uint32_t u = (now + 5000) % (2 * P);
    bool right = u < P;
    uint32_t tri = right ? u : 2 * P - u;
    int x = -40 + (int)(540ULL * tri / P);
    int y = 156 + (int)(sinf(now / 900.0f) * 9.0f);
    uint8_t act = right ? PMD_WALKR : PMD_WALKL;
    if (!gBeachBird.has(act)) act = PMD_IDLE;
    drawPmdActZ(gBeachBird, act, x, y, now, true, false, 1, 140, 220);
  }

  // an EXEGGUTOR pacing the waterline, small and far, turning at each end of its
  // beat. Behind the pet, in front of the sea.
  if (!gBeachTried) { gBeachTried = true; gBeachMon.load(103, false); }
  if (gBeachMon.loaded) {
    static const struct { int16_t y; uint16_t zoom; uint32_t period; uint32_t phase; int16_t lo, hi; } WK[1] = {
      { 262, 125, 30000, 0, 50, 420 } };
    for (int i = 0; i < 1; i++) {
      uint32_t u = (now + WK[i].phase) % (2 * WK[i].period);
      bool right = u < WK[i].period;
      uint32_t tri = right ? u : 2 * WK[i].period - u;
      int x = WK[i].lo + (int)((WK[i].hi - WK[i].lo) * (uint64_t)tri / WK[i].period);
      uint8_t act = right ? PMD_WALKR : PMD_WALKL;
      if (!gBeachMon.has(act)) act = PMD_IDLE;
      drawPmdActZ(gBeachMon, act, x, WK[i].y, now, true, false, 1, WK[i].zoom, 220);
    }
  }

  // shells and a starfish on the dry sand, on the right where the pet is not
  gfx->fillCircle(366, 296, 5, night ? C565(0x70, 0x58, 0x60) : C565(0xf0, 0xb8, 0xb0));
  gfx->fillCircle(366, 296, 2, lerp565(soil, C565(0xff, 0xff, 0xff), 1, 3));
  uint16_t star = night ? C565(0x80, 0x48, 0x30) : C565(0xf0, 0x7a, 0x3a);
  for (int a = 0; a < 5; a++) {
    float an = a * 1.2566f - 1.5708f;
    gfx->fillTriangle(424, 292, 424 + (int)(cosf(an) * 11), 292 + (int)(sinf(an) * 11),
                      424 + (int)(cosf(an + 0.6f) * 4), 292 + (int)(sinf(an + 0.6f) * 4), star);
  }

  // gulls drifting across the sky by day, clear of the header text above y 120
  if (!night)
    for (int g = 0; g < 2; g++) {
      int x = (int)(now / 30 + g * 260) % 540 - 40;
      int y = 130 + g * 18 + (int)(sinf(now / 600.0f + g) * 4);
      int up = ((now / 200 + g) & 1) ? -4 : 2;
      uint16_t gc = lerp565(C565(0x30, 0x38, 0x48), skyAt(y), 1, 4);
      gfx->drawLine(x - 7, y + up, x, y, gc);
      gfx->drawLine(x, y, x + 7, y + up, gc);
    }
}

// Forest biome, back to front: two hazy tree lines, drifting mist, a small
// BEEDRILL and CATERPIE, two big trees on the right that sway, ferns and mushrooms on the ground, leaves
// drifting down by day and fireflies by night. The big trees stay right of the
// pet and below the sun and moon; the lower left is bare (poops land there, see
// drawPoops) and the step counter covers the far left.
// Tree-line layer: a mix of spiky pines and rounded leafy crowns, the kind and
// height fixed per x so nothing flickers. Crowns are two overlapping circles on
// a filled base; pines are single triangles.
static void forestRidge(int baseY, int step, int w, int hmin, int hmax, int seed, int x0, uint16_t col) {
  for (int x = x0; x < 480; x += step) {
    int hsh = (x * 37 + seed * 91) & 0x7fff;
    int ht = hmin + hsh % (hmax - hmin + 1);
    if ((hsh / 7) % 3 == 0) {                                // pine
      gfx->fillTriangle(x, baseY, x + w, baseY, x + w / 2, baseY - ht, col);
    } else {                                                 // leafy crown
      int r = ht * 2 / 5 + 4, cy = baseY - ht + r;
      gfx->fillCircle(x + w / 2 - r / 2, cy + r / 4, r, col);
      gfx->fillCircle(x + w / 2 + r / 2, cy, r - 1, col);
      gfx->fillRect(x + w / 2 - r, cy, 2 * r, baseY - cy, col);
    }
  }
}

// Leaf canopy tones, dark to bright, by day or night.
static void forestTones(bool night, uint16_t t[4]) {
  if (night) { t[0] = C565(0x08, 0x18, 0x12); t[1] = C565(0x0e, 0x26, 0x1a); t[2] = C565(0x16, 0x36, 0x24); t[3] = C565(0x20, 0x46, 0x30); }
  else       { t[0] = C565(0x24, 0x62, 0x38); t[1] = C565(0x38, 0x80, 0x44); t[2] = C565(0x5c, 0xa6, 0x4a); t[3] = C565(0x92, 0xcc, 0x58); }
}

// A leafy clump lit from the upper right: dark body, then mid, light and
// highlight discs stepping toward the sun, with a few leaf specks.
static void forestClump(int cx, int cy, int r, int seed, bool night) {
  uint16_t t[4]; forestTones(night, t);
  gfx->fillCircle(cx, cy, r, t[0]);
  gfx->fillCircle(cx + r / 8, cy - r / 8, r * 85 / 100, t[1]);
  gfx->fillCircle(cx + r / 4, cy - r / 4, r * 58 / 100, t[2]);
  gfx->fillCircle(cx + r * 3 / 8, cy - r * 3 / 8, r * 30 / 100, t[3]);
  for (int i = 0; i < 5; i++) {                              // specks of light and shade
    int hsh = (seed * 53 + i * 29) & 0xff;
    int dx = (hsh % (r + 1)) - r / 3, dy = ((hsh * 7) % (r + 1)) - r * 2 / 3;
    if (dx * dx + dy * dy < r * r * 7 / 10) gfx->fillRect(cx + dx, cy + dy, 2, 2, i & 1 ? t[3] : t[0]);
  }
}

// Broadleaf tree: flared roots, a barked trunk that forks, and a crown of
// clumps, with Oran berries in it. The whole crown sways; each clump also
// flutters a little on its own.
static void forestOak(int cx, int footY, uint32_t now, float sway, bool night) {
  uint16_t bark  = night ? C565(0x1c, 0x14, 0x12) : C565(0x5a, 0x3c, 0x28);
  uint16_t barkD = night ? C565(0x10, 0x0c, 0x0a) : C565(0x3c, 0x26, 0x1a);
  uint16_t barkL = night ? C565(0x2a, 0x1e, 0x1a) : C565(0x84, 0x5c, 0x3a);
  const int FORK = footY - 74;
  gfx->fillTriangle(cx - 16, footY + 2, cx - 6, footY - 16, cx - 6, footY + 2, bark);   // roots
  gfx->fillTriangle(cx + 16, footY + 2, cx + 6, footY - 16, cx + 6, footY + 2, bark);
  gfx->fillRect(cx - 7, FORK, 14, footY - FORK + 2, bark);
  gfx->fillRect(cx + 3, FORK, 4, footY - FORK + 2, barkL);                              // lit edge
  gfx->fillRect(cx - 7, FORK, 3, footY - FORK + 2, barkD);                              // shaded edge
  for (int i = 0; i < 5; i++)                                                           // bark grooves
    gfx->fillRect(cx - 2 + (i % 2) * 3, FORK + 8 + i * 13, 1, 9, barkD);
  int csx = (int)sway, ctop = FORK - 38;                                                // crown centre
  for (int k = 0; k < 2; k++) {                                                         // the two limbs
    int ex = cx + (k ? 24 : -22) + csx, ey = FORK - 26;
    for (int w = -1; w <= 1; w++) gfx->drawLine(cx + w, FORK + 2, ex + w, ey, bark);
  }
  static const int8_t CL[8][3] = { { -34, 26, 20 }, { 32, 28, 21 }, { -16, 6, 26 }, { 22, 4, 24 },
                                   { 0, -18, 24 }, { -40, 4, 16 }, { 38, 2, 16 }, { 0, 30, 20 } };
  for (int i = 0; i < 8; i++)                                                           // back to front, lower first
    forestClump(cx + CL[i][0] + csx + (int)(sinf(now / 1100.0f + i) * 1.5f),
                ctop + 28 + CL[i][1], CL[i][2], i + 3, night);
  uint16_t berry = night ? C565(0x20, 0x30, 0x70) : C565(0x4a, 0x78, 0xe0);
  static const int8_t BERRY[4][2] = { { -18, 18 }, { 14, 30 }, { 30, 14 }, { -4, 2 } };
  for (int i = 0; i < 4; i++) {
    int bx = cx + BERRY[i][0] + csx, by = ctop + 28 + BERRY[i][1];
    gfx->fillCircle(bx, by, 3, berry);
    gfx->fillRect(bx - 1, by - 1, 1, 1, night ? berry : C565(0xc8, 0xe0, 0xff));
  }
}

// A ragged pine: trunk plus four tiers with a jagged hem, three tones, the top
// tiers swaying most. The sun-facing (right) side is lit by day.
static void forestPine(int cx, int footY, int h, int w, float sway, bool night) {
  uint16_t trunk = night ? C565(0x20, 0x18, 0x14) : C565(0x5a, 0x3c, 0x28);
  uint16_t dark  = night ? C565(0x08, 0x14, 0x0e) : C565(0x1a, 0x4c, 0x32);
  uint16_t mid   = night ? C565(0x0c, 0x1e, 0x16) : C565(0x2a, 0x6c, 0x40);
  uint16_t lit   = night ? C565(0x12, 0x2c, 0x20) : C565(0x44, 0x92, 0x4c);
  int top = footY - 22 - h, tierH = h * 45 / 100, step = (h - tierH) / 3;
  gfx->fillRect(cx - 4, footY - 26, 8, 28, trunk);
  gfx->fillRect(cx + 1, footY - 26, 3, 28, night ? C565(0x2a, 0x1e, 0x1a) : C565(0x84, 0x5c, 0x3a));
  for (int i = 0; i < 4; i++) {
    int ay = top + i * step, by = ay + tierH;
    int hw = w * (45 + 18 * i) / 200;
    int sx = (int)(sway * (4 - i) / 4.0f);
    gfx->fillTriangle(cx + sx, ay, cx - hw, by, cx + hw, by, dark);
    gfx->fillTriangle(cx + sx, ay, cx + hw, by, cx - hw / 4, by, mid);
    gfx->fillTriangle(cx + sx, ay, cx + hw, by, cx + hw / 2, by, lit);
    for (int x = cx - hw; x < cx + hw; x += 7) {             // jagged hem: drooping boughs
      int t = x - cx + hw;
      uint16_t c = t > hw * 3 / 2 ? lit : (t > hw * 3 / 4 ? mid : dark);
      gfx->fillTriangle(x, by - 1, x + 7, by - 1, x + 3, by + 5 + (x & 3), c);
    }
  }
}

// A low bush: three clumps.
static void forestBush(int x, int y, int r, bool night) {
  forestClump(x - r * 2 / 3, y, r * 3 / 4, 1, night);
  forestClump(x + r * 2 / 3, y + 1, r * 3 / 4, 2, night);
  forestClump(x, y - r / 3, r, 3, night);
}

// A small BEEDRILL hovers and a CATERPIE crawls far behind the pet by day; a
// ZUBAT flutters about at night, swapped in as the hour changes. Each
// PMD sprite (~140 KB of PSRAM) is loaded once on entering the forest and freed
// when the biome changes.
static PmdMon gForestBee, gForestBug, gForestBat;   // bat: ZUBAT, night only
static bool gForestTried = false, gForestBatTried = false;

static void drawForest(uint32_t now, bool night, int h, uint16_t top, uint16_t bot, uint16_t soil) {
  auto skyAt = [&](int y) { return lerp565(top, bot, y < 0 ? 0 : y, HORIZON); };
  uint16_t farC = lerp565(night ? C565(0x10, 0x24, 0x2c) : C565(0x4a, 0x8c, 0x6c), skyAt(HORIZON - 40), 1, 2);
  uint16_t midC = lerp565(night ? C565(0x0c, 0x1c, 0x1c) : C565(0x2e, 0x6c, 0x4a), skyAt(HORIZON - 40), 1, 5);
  float sway = sinf(now / 1500.0f) * 3.0f;

  forestRidge(HORIZON + 2, 20, 30, 28, 50, 1, -10, farC);

  // mist: long soft streaks drifting slowly along the tree line
  uint16_t mist = lerp565(skyAt(HORIZON - 8), C565(0xff, 0xff, 0xff), 1, night ? 12 : 5);
  for (int k = 0; k < 4; k++) {
    int x = (int)((k * 170 + now / 70) % 640) - 140;
    gfx->fillRoundRect(x, HORIZON - 22 + (k & 1) * 12, 130, 9, 4, mist);
  }

  forestRidge(HORIZON + 2, 26, 38, 40, 72, 2, -4, midC);

  // the BEEDRILL drifts on a slow lissajous across the mid air, facing the way it
  // is heading; the CATERPIE crawls back and forth on the ground behind the ferns
  if (night) {                                               // day critters out, bat in
    if (gForestBee.loaded || gForestBug.loaded) { gForestBee.unload(); gForestBug.unload(); }
    gForestTried = false;
    if (!gForestBatTried) { gForestBatTried = true; gForestBat.load(41, false); }
  } else {
    if (gForestBat.loaded) gForestBat.unload();
    gForestBatTried = false;
  }
  if (night && gForestBat.loaded) {                          // erratic: two beats of different speed
    float a = now / 3100.0f, b = now / 1300.0f;
    int x = 190 + (int)(120.0f * sinf(a) + 30.0f * sinf(b * 1.7f));
    int y = 178 + (int)(22.0f * sinf(b) + 8.0f * sinf(a * 3.0f));
    uint8_t act = cosf(a) > 0 ? PMD_WALKR : PMD_WALKL;
    if (!gForestBat.has(act)) act = PMD_IDLE;
    drawPmdActZ(gForestBat, act, x, y, now, true, false, 1, 100, 220);
  }
  if (!night && !gForestTried) { gForestTried = true; gForestBee.load(15, false); gForestBug.load(10, false); }
  if (!night && gForestBug.loaded) {
    const uint32_t P = 26000;
    uint32_t u = now % (2 * P);
    bool right = u < P;
    uint32_t tri = right ? u : 2 * P - u;
    int x = 230 + (int)(150ULL * tri / P);
    uint8_t act = right ? PMD_WALKR : PMD_WALKL;
    if (!gForestBug.has(act)) act = PMD_IDLE;
    drawPmdActZ(gForestBug, act, x, 258, now, true, false, 2, 70, 220);
  }
  if (!night && gForestBee.loaded) {
    float ph = now / 5200.0f;
    int x = 190 + (int)(130.0f * sinf(ph));
    int y = 176 + (int)(16.0f * sinf(now / 1700.0f));
    uint8_t act = cosf(ph) > 0 ? PMD_WALKR : PMD_WALKL;
    if (!gForestBee.has(act)) act = PMD_IDLE;
    drawPmdActZ(gForestBee, act, x, y, now, true, false, 1, 110, 220);
  }

  // ferns and mushrooms, to the right of the pet
  uint16_t fern = night ? C565(0x16, 0x3a, 0x28) : C565(0x4c, 0xa0, 0x58);
  static const int16_t FN[3][2] = { { 306, 266 }, { 322, 288 }, { 338, 262 } };
  for (int f = 0; f < 3; f++)
    for (int b = -2; b <= 2; b++) {
      int ex = FN[f][0] + b * 7, ey = FN[f][1] - 16 + abs(b) * 4 + (int)(sway * 0.3f);
      gfx->drawLine(FN[f][0], FN[f][1], ex, ey, fern);
      gfx->drawLine(FN[f][0] + 1, FN[f][1], ex + 1, ey, fern);
    }
  uint16_t cap = night ? C565(0x70, 0x20, 0x28) : C565(0xe0, 0x44, 0x40);
  uint16_t stem = night ? C565(0x80, 0x78, 0x70) : C565(0xf4, 0xec, 0xdc);
  static const int16_t MU[3][3] = { { 360, 298, 7 }, { 376, 304, 5 }, { 346, 306, 4 } };
  for (int m = 0; m < 3; m++) {
    int x = MU[m][0], y = MU[m][1], r = MU[m][2];
    gfx->fillRect(x - r / 3, y - 2, r * 2 / 3 + 1, r, stem);
    gfx->fillRoundRect(x - r, y - r, r * 2, r + 1, r / 2 + 1, cap);
    gfx->fillRect(x - r / 2, y - r + 2, 2, 2, stem);
    gfx->fillRect(x + r / 3, y - r + 3, 2, 2, stem);
  }

  // the two big pines last, so they stand in front of everything else
  forestPine(384, 262, 66, 44, sway * 0.7f, night);
  forestOak(440, 272, now, sway, night);
  forestBush(404, 296, 13, night);

  if (!night) {  // leaves drifting down on a slow slant
    static const uint16_t LC[3] = { C565(0x6c, 0xb8, 0x4c), C565(0xd8, 0xc0, 0x40), C565(0xd8, 0x80, 0x38) };
    for (int i = 0; i < 6; i++) {
      int x = (i * 83 + (int)(now / 55) + (int)(sinf(now / 600.0f + i * 2.0f) * 12)) % 520 - 30;
      int y = (i * 47 + (int)(now / 30)) % 270 + 36;
      gfx->fillRect(x, y, 4, 2, LC[i % 3]);
      gfx->fillRect(x + 1, y + 2, 2, 1, LC[i % 3]);
    }
  } else {       // fireflies: bob about, each pulsing on its own beat
    uint16_t glow = C565(0xd8, 0xff, 0x70);
    for (int i = 0; i < 10; i++) {
      float pulse = (sinf(now / 350.0f + i * 2.0f) + 1.0f) * 0.5f;
      if (pulse < 0.25f) continue;
      int x = 40 + (i * 97) % 400 + (int)(sinf(now / 700.0f + i) * 14);
      int y = 170 + (i * 53) % 120 + (int)(cosf(now / 900.0f + i * 1.3f) * 10);
      gfx->fillRect(x - 1, y, 5, 3, lerp565(soil, glow, (int)(pulse * 4), 16));   // halo
      gfx->fillRect(x, y - 1, 3, 5, lerp565(soil, glow, (int)(pulse * 4), 16));
      gfx->fillRect(x, y, 3, 3, lerp565(soil, glow, (int)(pulse * 16), 16));
    }
  }
}

// Snow biome, drawn as the POLAR ICE: a flat pale sheet under a wide cold sky,
// a few faceted icebergs standing on it, one open lead, soft pressure ridges and
// cracks, and a thin wind-blown snowfall. At night a full aurora: swaying
// curtains of rays, bright at the base and fading green to cyan to violet,
// mirrored faintly in the ice. Deliberately sparse. Critters: a PIPLUP waddling
// slowly.
// Keep the lower left bare (poops land there, see drawPoops) and everything below
// the sun and moon.

// scanline ellipse (the emulator's GFX has no fillEllipse, and 1 px rows are cheap here)
static void snowEll(int cx, int cy, int rx, int ry, uint16_t c) {
  for (int dy = -ry; dy <= ry; dy++) {
    int w = (int)(rx * sqrtf(1.0f - (float)(dy * dy) / (float)(ry * ry)));
    if (w > 0) gfx->fillRect(cx - w, cy + dy, 2 * w, 1, c);
  }
}

// An iceberg: a fan of seven facets around a centre point, dark on the left to
// bright on the lit right, a darker waterline band and a turquoise glow where it
// meets the ice. 'haze' (0..8) fades it toward the sky for the distant ones.
static void iceberg(int cx, int baseY, int w, int h, int haze, uint16_t sky, uint16_t soil, bool night) {
  static const int8_t P[8][2] = {                              // x, y as percent of w, h (y up)
    { -50, 0 }, { -34, 50 }, { -12, 68 }, { 8, 100 }, { 30, 62 }, { 50, 0 }, { 0, 0 }, { -5, 25 } };
  uint16_t tone[4];
  if (night) { tone[0] = C565(0x20, 0x30, 0x58); tone[1] = C565(0x30, 0x44, 0x74); tone[2] = C565(0x44, 0x5c, 0x90); tone[3] = C565(0x64, 0x80, 0xb4); }
  else       { tone[0] = C565(0x8c, 0xb0, 0xd4); tone[1] = C565(0xb4, 0xd0, 0xe8); tone[2] = C565(0xd8, 0xea, 0xf6); tone[3] = C565(0xff, 0xff, 0xff); }
  for (int i = 0; i < 4; i++) tone[i] = lerp565(tone[i], sky, haze, 10);
  auto X = [&](int i) { return cx + P[i][0] * w / 100; };
  auto Y = [&](int i) { return baseY - P[i][1] * h / 100; };
  static const uint8_t FACE[7][3] = { { 7, 0, 1 }, { 7, 1, 2 }, { 7, 2, 3 }, { 7, 3, 4 }, { 7, 4, 5 }, { 7, 5, 6 }, { 7, 6, 0 } };
  static const uint8_t TONE[7] = { 0, 1, 2, 3, 2, 1, 0 };
  snowEll(cx, baseY + 2, w * 55 / 100, 4, lerp565(soil, night ? C565(0x30, 0x60, 0x90) : C565(0x70, 0xc8, 0xe0), 1, 3 + haze / 2));   // glow in the ice
  for (int f = 0; f < 7; f++)
    gfx->fillTriangle(X(FACE[f][0]), Y(FACE[f][0]), X(FACE[f][1]), Y(FACE[f][1]), X(FACE[f][2]), Y(FACE[f][2]), tone[TONE[f]]);
  gfx->fillRect(cx - w / 2, baseY - 2, w, 3, lerp565(tone[0], night ? C565(0x10, 0x20, 0x50) : C565(0x40, 0x78, 0xb0), 1, 2));   // waterline band
}

// Aurora: swaying curtains of vertical rays. Each column has its own base height,
// ray length and brightness, all moving; rays are brightest at the base, fade
// upward, and shift green -> cyan -> violet. Two layers at different phases give
// depth. Kept clear of the moon by dimming near it. Returns nothing; also tints
// the ice faintly through 'glowAt' so the sky seems to light the ground.
static void drawAurora(uint32_t now, uint16_t top, uint16_t bot, int moonX, int moonY) {
  float t = now / 1000.0f;
  for (int layer = 0; layer < 2; layer++)
    for (int x = 12; x < 454; x += 4) {
      float ph = layer * 1.9f;
      int base = 118 + layer * 14 + (int)(20.0f * sinf(x / 71.0f + t * 0.35f + ph) + 9.0f * sinf(x / 23.0f - t * 0.9f + ph));
      int len = 34 + (int)(24.0f * sinf(x / 43.0f + t * 0.5f + ph) + 12.0f * sinf(x / 15.0f + t * 1.3f));
      float br = 0.55f + 0.45f * sinf(x / 19.0f + t * 1.1f + ph * 2.0f);          // flicker along the curtain
      int dx = x - moonX, dy = base - len / 2 - moonY;
      float d2 = (float)(dx * dx + dy * dy);
      if (d2 < 3600.0f) continue;                                                    // inside 60 px of the moon: leave it alone
      if (d2 < 10000.0f) br *= (d2 - 3600.0f) / 6400.0f;                             // fade in out to 100 px
      if (len < 8 || br < 0.12f) continue;
      for (int j = 0; j < len; j += 6) {
        float f = (float)j / len;                                                    // 0 at the base, 1 at the tip
        int a = (int)(br * (1.0f - f) * (1.0f - f * 0.3f) * 20.0f) + 1;              // brighter at the base
        uint16_t c = f < 0.5f ? lerp565(C565(0x40, 0xff, 0x98), C565(0x40, 0xd8, 0xff), (int)(f * 20), 10)
                              : lerp565(C565(0x40, 0xd8, 0xff), C565(0xb0, 0x60, 0xff), (int)((f - 0.5f) * 20), 10);
        int y = base - j - 6;
        if (y < 18) break;
        gfx->fillRect(x, y, 4, 6, lerp565(lerp565(top, bot, y, HORIZON), c, a, 28));
      }
    }
}

// small walker (PIPLUP, or SEEL without the Sinnoh pack). The sprite is resident
// only while the biome is on screen (~110 KB of PSRAM).
static PmdMon gSnowMon;
static int16_t gSnowMonDex = 0;

static void drawSnow(uint32_t now, bool night, int h, uint16_t top, uint16_t bot, uint16_t soil) {
  auto skyAt = [&](int y) { return lerp565(top, bot, y < 0 ? 0 : y, HORIZON); };
  const int B = HORIZON + 2;
  uint16_t sW = night ? C565(0x98, 0xaa, 0xd0) : C565(0xf6, 0xfb, 0xff);
  uint16_t haze = skyAt(HORIZON - 30);

  if (night) drawAurora(now, top, bot, 360, 122);

  // distant icebergs on the horizon, hazed toward the sky
  iceberg(92, B, 120, 62, 3, haze, soil, night);
  iceberg(300, B, 80, 40, 4, haze, soil, night);
  gfx->fillRect(0, B - 1, 466, 3, lerp565(soil, haze, 1, 3));            // soft horizon line

  // the ice sheet: faint aurora glow in it at night, soft ridges, cracks, one open lead
  if (night) {
    float t = now / 1000.0f;
    for (int x = 0; x < 466; x += 8) {
      int a = 1 + (int)((sinf(x / 40.0f + t * 0.5f) + 1.0f) * 2.5f);
      gfx->fillRect(x, B + 2, 8, 22, lerp565(soil, C565(0x40, 0xe0, 0x98), a, 40));
    }
  }
  uint16_t shade = night ? C565(0x30, 0x40, 0x70) : C565(0xc0, 0xd4, 0xea);
  uint16_t lite = night ? C565(0x78, 0x8c, 0xb8) : C565(0xff, 0xff, 0xff);
  snowEll(240, 256, 84, 4, shade);                                      // two long, low pressure ridges
  snowEll(244, 254, 80, 3, lite);
  snowEll(150, 284, 60, 3, shade);
  snowEll(153, 283, 56, 2, lite);
  uint16_t crack = night ? C565(0x28, 0x38, 0x68) : C565(0x88, 0xa8, 0xd0);
  static const int16_t CK[2][6][2] = { { { 296, 246 }, { 312, 258 }, { 306, 270 }, { 330, 282 }, { 326, 296 }, { -1, 0 } },
                                       { { 100, 248 }, { 118, 256 }, { 112, 266 }, { -1, 0 } } };
  for (int c = 0; c < 2; c++)
    for (int i = 0; CK[c][i + 1][0] >= 0; i++)
      gfx->drawLine(CK[c][i][0], CK[c][i][1], CK[c][i + 1][0], CK[c][i + 1][1], crack);
  uint16_t water = night ? C565(0x10, 0x20, 0x4c) : C565(0x3c, 0x6c, 0x9c);   // the open lead, ice-rimmed
  snowEll(398, 272, 62, 6, night ? C565(0x70, 0x84, 0xb0) : C565(0xe8, 0xf2, 0xfa));
  snowEll(398, 272, 56, 4, water);
  snowEll(404, 271, 28, 1, lerp565(water, sW, 1, 3));                    // sky reflected in it
  iceberg(418, 276, 56, 42, 1, haze, soil, night);                       // one nearer berg beside it

  // sparkles on the ice: a few fixed spots, each twinkling on its own beat
  for (int i = 0; i < 8; i++) {
    int x = 130 + volNoise(i, 23) % 320, y = 244 + volNoise(i, 24) % 54;
    if (x < 200 && y > 262) continue;                        // poops land bottom left
    if ((now / 260 + i * 3) % 8 != 0) continue;
    gfx->fillRect(x, y, 2, 2, sW);
    gfx->fillRect(x - 2, y, 6, 1, lerp565(soil, sW, 1, 2));
    gfx->fillRect(x, y - 2, 1, 6, lerp565(soil, sW, 1, 2));
  }

  // the walker: a PIPLUP waddling slowly behind the pet at any hour (SEEL
  // instead if the Sinnoh pack is not on the card, so it is not left empty)
  if (!gSnowMonDex) {
    gSnowMonDex = 393;
    if (!gSnowMon.load(393, false)) { gSnowMonDex = 86; gSnowMon.load(86, false); }
  }
  if (gSnowMon.loaded) {
    const uint32_t P = 30000;
    uint32_t u = now % (2 * P);
    bool right = u < P;
    uint32_t tri = right ? u : 2 * P - u;
    int x = 250 + (int)(80ULL * tri / P);
    uint8_t act = right ? PMD_WALKR : PMD_WALKL;
    if (!gSnowMon.has(act)) act = PMD_IDLE;
    drawPmdActZ(gSnowMon, act, x, 262, now, true, false, 2, 70, 220);
  }

  // heavy snowfall in three depths, blown sideways by the wind: many small far
  // flakes, fewer big near ones, each with its own speed and a little wobble
  for (int d = 0; d < 3; d++) {
    int n = 46 - d * 12, sz = 2 + d, drift = 22 - d * 5, fall = 60 + d * 25;
    for (int i = 0; i < n; i++) {
      int x = (i * 71 + d * 37 + 466 + (int)(now / drift) + (int)(sinf(now / 700.0f + i) * 5.0f)) % 466;
      int y = (i * 53 + d * 29 + (int)(now / (38 - d * 9 - i % 3 * 3))) % (HORIZON + fall) - 10;
      if (night) { gfx->fillRect(x, y, sz, sz, d == 0 ? lerp565(skyAt(y), sW, 2, 3) : sW); continue; }
      uint16_t tint = C565(0xa8, 0xc4, 0xe4);                // by day white-on-pale is invisible: tint, plus a shadow
      if (d == 0) { gfx->fillRect(x, y, sz, sz, lerp565(skyAt(y), tint, 2, 3)); continue; }
      gfx->fillRect(x + 1, y + 1, sz, sz, tint);
      gfx->fillRect(x, y, sz, sz, C565(0xff, 0xff, 0xff));
    }
  }
}

// Meadow biome: an open flower meadow of tall grass in the wind. Layered rolling
// hills behind; in front, seven rows of long curved blades whose tips sway in a
// wave that travels across the field (brighter where it crests, stronger in
// gusts), with wildflowers standing above the grass and seed fluff drifting.
// Day: a small BUTTERFREE overhead and a RATTATA scurrying through the grass;
// night: fireflies and a VENOMOTH, everything darker. Kept calm. The lower left
// stays short and bare (poops land there, see drawPoops), the sun and moon clear.

// small residents: a flyer (BUTTERFREE by day, VENOMOTH at night) and a RATTATA
// by day, each loaded only while wanted and freed when the biome changes.
static PmdMon gMeadowFly, gMeadowWalk;
static int16_t gMeadowFlyDex = 0;
static bool gMeadowWalkTried = false;

static void drawMeadow(uint32_t now, bool night, int h, uint16_t top, uint16_t bot, uint16_t soil) {
  auto skyAt = [&](int y) { return lerp565(top, bot, y < 0 ? 0 : y, HORIZON); };
  const int B = HORIZON + 2;
  float gust = 1.0f + 0.6f * sinf(now / 3300.0f);             // 0.4..1.6: the wind comes and goes

  // layered hills: pale and hazy far away, richer green near, tiny bushes on the middle one
  uint16_t farH = lerp565(night ? C565(0x18, 0x34, 0x34) : C565(0x6c, 0xaa, 0x8c), skyAt(HORIZON - 30), 1, 3);
  uint16_t midH = night ? C565(0x14, 0x38, 0x2a) : C565(0x4c, 0x98, 0x58);
  snowEll(70, B, 150, 26, farH);
  snowEll(330, B, 170, 22, farH);
  snowEll(455, B, 100, 30, farH);
  snowEll(190, B + 2, 165, 18, midH);
  snowEll(425, B + 2, 125, 20, midH);
  forestBush(150, B - 14, 9, night);
  forestBush(322, B - 12, 8, night);
  forestBush(262, B - 8, 6, night);

  // residents: the flyer by day/night (the rattata is drawn mid-grass below)
  int16_t wantFly = night ? 49 : 12;
  if (gMeadowFlyDex != wantFly) { gMeadowFly.unload(); gMeadowFlyDex = wantFly; gMeadowFly.load(wantFly, false); }
  if (gMeadowFly.loaded) {
    float ph = now / 6200.0f;
    int x = 200 + (int)(120.0f * sinf(ph)), y = 188 + (int)(14.0f * sinf(now / 1500.0f));
    uint8_t act = cosf(ph) > 0 ? PMD_WALKR : PMD_WALKL;
    if (!gMeadowFly.has(act)) act = PMD_IDLE;
    drawPmdActZ(gMeadowFly, act, x, y, now, true, false, 1, 110, 220);
  }
  if (night) { if (gMeadowWalk.loaded) gMeadowWalk.unload(); gMeadowWalkTried = false; }
  else if (!gMeadowWalkTried) { gMeadowWalkTried = true; gMeadowWalk.load(19, false); }

  // grass tones, dark to bright, and the flower palette (day / night)
  uint16_t gT[4];
  if (night) { gT[0] = C565(0x0e, 0x24, 0x1a); gT[1] = C565(0x18, 0x38, 0x28); gT[2] = C565(0x26, 0x50, 0x36); gT[3] = C565(0x5a, 0x7c, 0x5a); }
  else       { gT[0] = C565(0x34, 0x7c, 0x3c); gT[1] = C565(0x4c, 0x9c, 0x46); gT[2] = C565(0x70, 0xbc, 0x54); gT[3] = C565(0xdc, 0xf2, 0x8c); }
  static const uint16_t FC[2][4] = {
    { C565(0xff, 0xff, 0xff), C565(0xe8, 0x40, 0x3c), C565(0x58, 0x88, 0xf0), C565(0xff, 0xd8, 0x3c) },
    { C565(0xa0, 0xa8, 0xc0), C565(0x80, 0x34, 0x40), C565(0x34, 0x4c, 0x90), C565(0xa0, 0x90, 0x40) } };
  uint16_t lav = night ? C565(0x58, 0x40, 0x80) : C565(0xa8, 0x70, 0xe0);

  // seven rows of grass, back to front, each with the flowers that stand in it
  for (int r = 0; r < 7; r++) {
    int y0 = 238 + r * 11, len = 10 + r * 4, sp = 9 + r / 2;
    float amp = 2.0f + r * 0.8f;
    gfx->fillRect(0, y0 - 2, 466, 8, lerp565(soil, gT[0], 1, 3));        // shadowed root band under the blades
    if (r == 3 && gMeadowWalk.loaded && !night) {                         // the rattata runs through the middle of the grass
      const uint32_t P = 22000;
      uint32_t u = now % (2 * P);
      bool right = u < P;
      uint32_t tri = right ? u : 2 * P - u;
      int rx = 236 + (int)(90ULL * tri / P);
      uint8_t act = right ? PMD_WALKR : PMD_WALKL;
      if (!gMeadowWalk.has(act)) act = PMD_IDLE;
      drawPmdActZ(gMeadowWalk, act, rx, 262, now, true, false, 2, 70, 220);
    }
    for (int i = -1; i * sp < 480; i++) {
      int x = i * sp + volNoise(i + r * 17, 45) % sp;
      if (x < 170 && y0 > 262) continue;                                  // keep the poop corner short and bare
      float wv = sinf(now / 560.0f + x / 48.0f + r * 0.5f);              // the travelling wave
      int off = (int)(wv * amp * gust) + volNoise(i + r * 7, 46) % 5 - 2;
      int bl = len - volNoise(i + r * 11, 47) % (len / 3 + 1);
      int mx = x + off * 2 / 5, my = y0 - bl * 55 / 100, tx = x + off, ty = y0 - bl;
      uint16_t c = gT[volNoise(i + r * 5, 48) % 3];
      uint16_t tip = (wv * gust > 0.8f) ? gT[3] : lerp565(c, gT[3], 1, 4); // crests glint
      gfx->drawLine(x, y0 + 4, mx, my, c);
      gfx->drawLine(mx, my, tx, ty, tip);
      if (r >= 3) { gfx->drawLine(x + 1, y0 + 4, mx + 1, my, c); gfx->drawLine(mx + 1, my, tx + 1, ty, tip); }
    }
    for (int f = 0; f < 44; f++) {                                       // wildflowers rooted in this row
      int fy = 240 + volNoise(f, 42) % 66;
      if (fy < y0 || fy >= y0 + 11) continue;
      int fx = 14 + volNoise(f, 43) % 440;
      if (fx < 170 && fy > 262) continue;
      float wv = sinf(now / 560.0f + fx / 48.0f + r * 0.5f);
      int sw = (int)(wv * (amp + 1.0f) * gust), fl = len + 8 + volNoise(f, 49) % 8;
      int hx = fx + sw, hy = fy - fl, kind = volNoise(f, 44) % 6;
      gfx->drawLine(fx, fy + 2, fx + sw / 2, fy - fl / 2, gT[1]);
      gfx->drawLine(fx + sw / 2, fy - fl / 2, hx, hy, gT[1]);
      if (kind == 5) {                                                    // lavender: a tall violet spike
        gfx->fillRect(hx - 1, hy - 7, 3, 9, lav);
        gfx->fillRect(hx - 2, hy - 4, 5, 2, lav);
      } else {
        uint16_t fc = FC[night][kind % 4];
        if (kind == 1) { gfx->fillRect(hx - 3, hy - 2, 7, 5, fc); gfx->fillRect(hx - 1, hy - 1, 3, 3, night ? C565(0x20, 0x10, 0x14) : C565(0x30, 0x20, 0x20)); }   // poppy
        else if (kind == 3) { gfx->fillRect(hx - 2, hy - 2, 5, 5, fc); gfx->fillRect(hx - 1, hy - 2, 2, 1, C565(0xff, 0xf4, 0xa0)); }                              // buttercup
        else { gfx->fillRect(hx - 3, hy - 1, 7, 3, fc); gfx->fillRect(hx - 1, hy - 3, 3, 7, fc); gfx->fillRect(hx - 1, hy - 1, 3, 3, night ? C565(0x80, 0x70, 0x30) : C565(0xff, 0xc0, 0x20)); }   // daisy / cornflower
      }
    }
  }

  if (!night) {  // seed fluff and pollen carried along on the wind
    for (int i = 0; i < 10; i++) {
      int x = (i * 53 + (int)(now / 14) + (int)(sinf(now / 600.0f + i) * 6.0f)) % 520 - 30;
      int y = 190 + (i * 11) % 90 + (int)(sinf(now / 450.0f + i * 1.7f) * 5.0f);
      gfx->fillRect(x, y, 2, 2, C565(0xff, 0xf6, 0xd0));
      gfx->fillRect(x + 2, y - 1, 1, 1, C565(0xff, 0xff, 0xff));
    }
  } else {       // fireflies: bob about, each pulsing on its own beat
    uint16_t glow = C565(0xd8, 0xff, 0x70);
    for (int i = 0; i < 10; i++) {
      float pulse = (sinf(now / 350.0f + i * 2.0f) + 1.0f) * 0.5f;
      if (pulse < 0.25f) continue;
      int x = 40 + (i * 97) % 400 + (int)(sinf(now / 700.0f + i) * 14);
      int y = 200 + (i * 53) % 100 + (int)(cosf(now / 900.0f + i * 1.3f) * 10);
      gfx->fillRect(x - 1, y, 5, 3, lerp565(soil, glow, (int)(pulse * 4), 16));
      gfx->fillRect(x, y - 1, 3, 5, lerp565(soil, glow, (int)(pulse * 4), 16));
      gfx->fillRect(x, y, 3, 3, lerp565(soil, glow, (int)(pulse * 16), 16));
    }
  }
}

// Mountain biome: high alpine country. Back to front: a hazy range, a mid range,
// one big near peak on the left (all faceted fans with snow caps and ragged snow
// hems, lit from the right), drifting fog banks, a rocky cliff on the right with
// a waterfall into a misty pool, one small pine, boulders and scree. Day: a
// FEAROW soaring and a GEODUDE trundling behind the pet; night: a GOLBAT and a
// CUBONE. The peaks stay below the sun and moon; the lower left is bare (poops
// land there, see drawPoops).

// A peak: a fan of eight facets around a centre point, dark on the left to bright
// on the lit right, then a snow cap (shaded left, lit right) with a ragged hem.
// 'haze' (0..10) fades it toward the sky for the far ones; snowPct is how far down
// the cap reaches.
static void mtnPeak(int cx, int baseY, int w, int H, int seed, int haze, uint16_t sky, int snowPct, bool night) {
  static const int8_t V[8][2] = { { -100, 0 }, { -52, 46 }, { -26, 70 }, { 0, 100 }, { 24, 72 }, { 50, 44 }, { 100, 0 }, { 12, 0 } };
  uint16_t tone[4], sW, sS;
  if (night) { tone[0] = C565(0x14, 0x18, 0x2c); tone[1] = C565(0x1e, 0x24, 0x40); tone[2] = C565(0x2c, 0x34, 0x54); tone[3] = C565(0x40, 0x4a, 0x70); sW = C565(0xa0, 0xb0, 0xd8); sS = C565(0x5c, 0x6c, 0x9c); }
  else       { tone[0] = C565(0x4a, 0x4e, 0x6a); tone[1] = C565(0x6a, 0x6e, 0x86); tone[2] = C565(0x8a, 0x8e, 0xa4); tone[3] = C565(0xb4, 0xb6, 0xc8); sW = C565(0xf8, 0xfc, 0xff); sS = C565(0xc0, 0xd0, 0xea); }
  for (int i = 0; i < 4; i++) tone[i] = lerp565(tone[i], sky, haze, 10);
  sW = lerp565(sW, sky, haze, 12); sS = lerp565(sS, sky, haze, 12);
  int px[8], py[8];
  for (int i = 0; i < 8; i++) {
    int jx = volNoise(i, seed) % 9 - 4, jy = (i == 0 || i == 6 || i == 7) ? 0 : volNoise(i + 9, seed) % 7 - 3;
    px[i] = cx + (V[i][0] + jx) * w / 100;
    py[i] = baseY - (V[i][1] + jy) * H / 100;
  }
  int ccx = cx, ccy = baseY - 34 * H / 100;
  static const uint8_t TN[8] = { 0, 1, 2, 3, 2, 1, 0, 0 };         // tone of the facet starting at vertex i
  for (int i = 0; i < 8; i++) {
    int j = (i + 1) & 7;
    gfx->fillTriangle(ccx, ccy, px[i], py[i], px[j], py[j], tone[TN[i]]);
  }
  // snow cap, a fraction of the way down each ridge from the summit
  auto lx = [&](int a, int b) { return px[3] + (px[a] - px[3]) * snowPct / 100; };
  auto ly = [&](int a, int b) { return py[3] + (py[a] - py[3]) * snowPct / 100; };
  int sx[5] = { lx(1, 0), lx(2, 0), px[3], lx(4, 0), lx(5, 0) };    // lower edge of the cap, left to right
  int sy[5] = { ly(1, 0), ly(2, 0), py[3] + (baseY - py[3]) * snowPct / 160, ly(4, 0), ly(5, 0) };
  gfx->fillTriangle(px[3], py[3], sx[0], sy[0], sx[1], sy[1], sS);
  gfx->fillTriangle(px[3], py[3], sx[1], sy[1], sx[2], sy[2], sS);
  gfx->fillTriangle(px[3], py[3], sx[2], sy[2], sx[3], sy[3], sW);
  gfx->fillTriangle(px[3], py[3], sx[3], sy[3], sx[4], sy[4], sW);
  for (int k = 0; k < 4; k++)                                        // ragged hem: teeth hanging off the lower edge
    for (int t = 0; t < 3; t++) {
      int ax = sx[k] + (sx[k + 1] - sx[k]) * t / 3, ay = sy[k] + (sy[k + 1] - sy[k]) * t / 3;
      int bx = sx[k] + (sx[k + 1] - sx[k]) * (t + 1) / 3, by = sy[k] + (sy[k + 1] - sy[k]) * (t + 1) / 3;
      gfx->fillTriangle(ax, ay, bx, by, (ax + bx) / 2, (ay + by) / 2 + 3 + volNoise(k * 3 + t, seed + 3) % 6, k < 2 ? sS : sW);
    }
}

// A grey boulder with a lit upper right, shaded lower left, and a tuft on top.
static void mtnBoulder(int cx, int cy, int r, int seed, bool night) {
  uint16_t t[4];
  if (night) { t[0] = C565(0x18, 0x1c, 0x2c); t[1] = C565(0x28, 0x2e, 0x44); t[2] = C565(0x3a, 0x42, 0x5c); t[3] = C565(0x50, 0x5a, 0x78); }
  else       { t[0] = C565(0x5c, 0x58, 0x5c); t[1] = C565(0x7c, 0x78, 0x78); t[2] = C565(0x9c, 0x96, 0x92); t[3] = C565(0xc0, 0xb8, 0xae); }
  const int N = 8;
  int vx[N + 1], vy[N + 1];
  for (int i = 0; i < N; i++) {
    float an = i * 6.2832f / N;
    int rr = r * (80 + volNoise(i, seed) % 26) / 100;
    vx[i] = cx + (int)(cosf(an) * rr * 1.25f);
    vy[i] = cy + (int)(sinf(an) * rr * 0.8f);
  }
  vx[N] = vx[0]; vy[N] = vy[0];
  for (int i = 0; i < N; i++) {
    float an = (i + 0.5f) * 6.2832f / N, lit = cosf(an) * 0.6f - sinf(an) * 0.8f;
    gfx->fillTriangle(cx, cy - r / 6, vx[i], vy[i], vx[i + 1], vy[i + 1], lit > 0.75f ? t[3] : (lit > 0.2f ? t[2] : (lit > -0.4f ? t[1] : t[0])));
  }
  uint16_t g = night ? C565(0x1c, 0x3a, 0x2c) : C565(0x58, 0x9c, 0x4c);                // moss on top
  gfx->fillRect(cx - r / 3, cy - r * 4 / 5, r * 2 / 3, 2, g);
  gfx->fillRect(cx - r / 4, cy - r * 4 / 5 - 2, r / 2, 2, g);
}

static PmdMon gMtnFly, gMtnWalk;
static int16_t gMtnDay = -1;   // which set is loaded: 1 day, 0 night, -1 none

static void drawMountain(uint32_t now, bool night, int h, uint16_t top, uint16_t bot, uint16_t soil) {
  auto skyAt = [&](int y) { return lerp565(top, bot, y < 0 ? 0 : y, HORIZON); };
  const int B = HORIZON + 2;
  float sway = sinf(now / 1500.0f) * 3.0f;
  uint16_t sW = night ? C565(0xa0, 0xb0, 0xd8) : C565(0xf8, 0xfc, 0xff);

  // three ranges, back to front: hazy and low, mid, then the big near peak on the left
  uint16_t hz = skyAt(HORIZON - 50);
  for (int i = 0; i < 6; i++)
    mtnPeak(10 + i * 88, B, 56 + volNoise(i, 61) % 30, 46 + volNoise(i, 62) % 34, 61 + i, 7, hz, 42, night);
  mtnPeak(60, B, 110, 78, 71, 4, hz, 40, night);
  mtnPeak(300, B, 90, 52, 72, 4, hz, 44, night);                 // below the sun and moon
  mtnPeak(430, B, 80, 48, 73, 4, hz, 44, night);
  mtnPeak(172, B, 124, 118, 81, 0, hz, 44, night);                // the big one, lit from the right

  // fog banks drifting across the ranges
  uint16_t fog = lerp565(skyAt(HORIZON - 20), C565(0xff, 0xff, 0xff), 1, night ? 9 : 4);
  for (int k = 0; k < 3; k++) {
    int x = (int)((k * 190 + now / 90) % 640) - 150;
    snowEll(x, HORIZON - 18 + k * 9, 100 + k * 14, 4, fog);
    snowEll(x + 30, HORIZON - 21 + k * 9, 60, 3, fog);
  }

  // the cliff on the right: ragged-edged strata, shaded left edge, lit right side, grass on top
  uint16_t rc[4];
  if (night) { rc[0] = C565(0x14, 0x18, 0x28); rc[1] = C565(0x20, 0x26, 0x3c); rc[2] = C565(0x2e, 0x36, 0x50); rc[3] = C565(0x42, 0x4c, 0x6c); }
  else       { rc[0] = C565(0x4c, 0x44, 0x48); rc[1] = C565(0x6c, 0x62, 0x60); rc[2] = C565(0x88, 0x7c, 0x74); rc[3] = C565(0xa8, 0x98, 0x88); }
  const int CT = 178, CB = 266;                                     // cliff top and foot
  for (int y = CT; y < CB; y += 2) {
    int xl = 376 + volNoise(y / 4, 63) % 9 - (y - CT) / 14;          // ragged, flaring out toward the foot
    int band = (y / 12 + volNoise(y / 12, 64) % 2) % 3;               // strata
    gfx->fillRect(xl, y, 12, 2, rc[0]);
    gfx->fillRect(xl + 12, y, 466 - xl - 12, 2, rc[band == 2 ? 2 : 1]);
    gfx->fillRect(430, y, 40, 2, rc[band == 0 ? 2 : 3]);             // the lit side
    if (volNoise(y, 65) < 50) gfx->fillRect(xl + 14 + volNoise(y, 66) % 40, y, 3, 2, rc[0]);   // cracks and pits
  }
  uint16_t gTop = night ? C565(0x1c, 0x3c, 0x2a) : C565(0x58, 0xa0, 0x4c);
  uint16_t gTopL = night ? C565(0x2a, 0x54, 0x38) : C565(0x86, 0xcc, 0x58);
  gfx->fillRect(372, CT - 5, 100, 6, gTop);
  gfx->fillRect(420, CT - 5, 50, 3, gTopL);
  for (int x = 374; x < 466; x += 6)                                 // grass hanging over the edge
    gfx->fillTriangle(x, CT, x + 6, CT, x + 3, CT + 4 + volNoise(x, 67) % 5, gTop);

  // the waterfall: a pale ribbon from a notch in the lip to a misty pool, with bright
  // streaks racing down it and spray rising at the foot
  const int WX = 414;
  uint16_t wt = night ? C565(0x70, 0x90, 0xc8) : C565(0xb8, 0xdc, 0xf4);
  gfx->fillRect(WX - 5, CT - 3, 10, 6, lerp565(rc[0], wt, 1, 2));    // the notch
  for (int y = CT + 2; y < CB + 6; y += 2) {
    int wob = (int)(sinf(y / 14.0f + now / 500.0f) * 1.0f);
    gfx->fillRect(WX - 4 + wob, y, 8, 2, wt);
    gfx->fillRect(WX + 2 + wob, y, 2, 2, lerp565(wt, C565(0x30, 0x58, 0x88), 1, 4));   // shaded edge
  }
  int wlen = CB - CT;
  for (int k = 0; k < 5; k++) {
    int yy = CT + 4 + (int)((now / 9 + k * 37) % wlen);
    gfx->fillRect(WX - 3 + (k * 3) % 5, yy, 2, 8, C565(0xff, 0xff, 0xff));
  }
  snowEll(WX + 4, 270, 46, 8, night ? C565(0x3a, 0x4a, 0x70) : C565(0x78, 0x9c, 0xc0));            // pool rim
  snowEll(WX + 4, 270, 42, 6, night ? C565(0x1a, 0x2c, 0x58) : C565(0x4c, 0x80, 0xb4));            // water
  for (int k = 0; k < 3; k++) {                                                                      // ripples spreading out from the splash
    int r = (int)((now / 40 + k * 14) % 42);
    gfx->fillRect(WX + 4 - r, 270, 1, 1, lerp565(C565(0x4c, 0x80, 0xb4), sW, 2, 3));
    gfx->fillRect(WX + 4 + r, 270, 1, 1, lerp565(C565(0x4c, 0x80, 0xb4), sW, 2, 3));
  }
  for (int k = 0; k < 6; k++) {                                                                      // spray: puffs rising and thinning
    int life = (int)((now / 26 + k * 40) % 120);
    int px = WX + (int)(sinf(k * 2.1f + now / 400.0f) * (8 + life / 8)), py = 266 - life / 3;
    gfx->fillCircle(px, py, 3 + life / 24, lerp565(skyAt(py), C565(0xff, 0xff, 0xff), 8 - life / 18, 14));
  }

  // an alpine pine at the cliff foot, boulders around it; tufts and scree on the ground
  forestPine(380, 270, 52, 34, sway * 0.6f, night);
  mtnBoulder(352, 292, 12, 1, night);
  mtnBoulder(300, 300, 10, 2, night);
  mtnBoulder(460, 296, 11, 3, night);
  uint16_t gD = night ? C565(0x14, 0x30, 0x24) : C565(0x4c, 0x86, 0x44);
  for (int i = 0; i < 16; i++) {
    int x = 190 + volNoise(i, 68) % 220, y = 250 + volNoise(i, 69) % 50;
    if (x > 372 && y < 270) continue;
    int sw = (int)(sinf(now / 600.0f + x / 40.0f) * 1.5f);
    gfx->drawLine(x, y, x - 3 + sw, y - 6, gD);
    gfx->drawLine(x + 1, y, x + 1 + sw, y - 8, gD);
    gfx->drawLine(x + 2, y, x + 5 + sw, y - 5, gD);
  }
  for (int i = 0; i < 26; i++) {                                    // scree: scattered pebbles
    int x = 140 + volNoise(i, 70) % 320, y = 240 + volNoise(i, 71) % 62;
    if ((x < 200 && y > 262) || (x > 366 && y < 274)) continue;
    gfx->fillRect(x, y, 2 + i % 2, 2, night ? C565(0x2a, 0x30, 0x48) : (i & 1 ? C565(0x84, 0x7c, 0x78) : C565(0xb8, 0xae, 0xa0)));
  }
  static const int16_t EW[5][2] = { { 268, 262 }, { 318, 278 }, { 232, 296 }, { 340, 258 }, { 280, 292 } };   // edelweiss
  for (int i = 0; i < 5; i++) {
    int x = EW[i][0], y = EW[i][1];
    gfx->drawLine(x, y + 2, x, y - 4, gD);
    gfx->fillRect(x - 2, y - 6, 5, 3, night ? C565(0x90, 0xa0, 0xc0) : C565(0xff, 0xff, 0xf0));
    gfx->fillRect(x, y - 5, 1, 1, C565(0xe0, 0xc0, 0x40));
  }

  // residents: FEAROW soars by day / GOLBAT at night, a GEODUDE or CUBONE trundles behind the pet
  int16_t day = night ? 0 : 1;
  if (gMtnDay != day) {
    gMtnFly.unload(); gMtnWalk.unload(); gMtnDay = day;
    gMtnFly.load(day ? 22 : 42, false);
    gMtnWalk.load(day ? 74 : 104, false);
  }
  if (gMtnFly.loaded) {                                            // a long slow glide, turning at each end, clear of the moon
    const uint32_t P = 20000;
    uint32_t u = now % (2 * P);
    bool right = u < P;
    uint32_t tri = right ? u : 2 * P - u;
    int x = 60 + (int)(250ULL * tri / P), y = 168 + (int)(sinf(now / 1400.0f) * 8.0f);
    uint8_t act = right ? PMD_WALKR : PMD_WALKL;
    if (!gMtnFly.has(act)) act = PMD_IDLE;
    drawPmdActZ(gMtnFly, act, x, y, now, true, false, 1, 100, 220);
  }
  if (gMtnWalk.loaded) {
    const uint32_t P = 26000;
    uint32_t u = now % (2 * P);
    bool right = u < P;
    uint32_t tri = right ? u : 2 * P - u;
    int x = 240 + (int)(80ULL * tri / P);
    uint8_t act = right ? PMD_WALKR : PMD_WALKL;
    if (!gMtnWalk.has(act)) act = PMD_IDLE;
    drawPmdActZ(gMtnWalk, act, x, 262, now, true, false, 2, 70, 220);
  }
}

// Graveyard biome for ghost types: always dusky, never cheerful. Back to front:
// bare gnarled trees on the horizon, a haunted house with flickering windows on a
// far hill, drifting fog, an iron fence, weathered gravestones (round, cross,
// obelisk, slab) with moss and carved lines, scattered bones, more fog, and a few
// will-o'-wisps. A small GASTLY (HAUNTER at night) drifts about; at night two bats
// cross the sky. The lower left is bare (poops land there, see
// drawPoops), and the sun and moon stay clear.

// One gravestone, lit cold from the upper right: a stone body per 'kind', a lit
// right edge, a shadowed left, moss at the foot, a hairline crack, carved lines.
// kind: 0 rounded, 1 cross, 2 obelisk, 3 slab (leaning by 'lean' px).
static void graveStone(int cx, int footY, int kind, int w, int h, int lean, int seed, bool night) {
  uint16_t stL = night ? C565(0x5c, 0x64, 0x88) : C565(0xa8, 0xa2, 0xb8);
  uint16_t stM = night ? C565(0x40, 0x48, 0x68) : C565(0x84, 0x7e, 0x98);
  uint16_t stD = night ? C565(0x26, 0x2c, 0x48) : C565(0x5a, 0x56, 0x6c);
  uint16_t moss = night ? C565(0x1e, 0x3a, 0x34) : C565(0x5c, 0x8c, 0x58);
  uint16_t earth = night ? C565(0x1c, 0x1a, 0x2a) : C565(0x44, 0x40, 0x52);
  snowEll(cx, footY + 1, w * 70 / 100, 4, earth);                              // the mound it stands in
  int x0 = cx - w / 2, top = footY - h;
  if (kind == 0) {                                                            // rounded headstone
    gfx->fillRect(x0, top + w / 2, w, h - w / 2, stM);
    gfx->fillCircle(cx, top + w / 2, w / 2, stM);
    gfx->fillRect(x0 + w - 3, top + w / 2, 3, h - w / 2, stL);
    gfx->fillRect(x0, top + w / 2, 3, h - w / 2, stD);
    gfx->fillRect(cx - 2, top + 4, 4, 5, stD);                                // a small carved cross
    gfx->fillRect(cx - 1, top + 2, 2, 9, stD);
  } else if (kind == 1) {                                                     // a cross
    int bw = w / 3;
    gfx->fillRect(cx - bw / 2, top, bw, h, stM);
    gfx->fillRect(x0, top + h / 4, w, bw, stM);
    gfx->fillRect(cx + bw / 2 - 2, top, 2, h, stL);
    gfx->fillRect(x0 + w - 2, top + h / 4, 2, bw, stL);
    gfx->fillRect(cx - bw / 2, top + h / 4 + bw, 2, h - h / 4 - bw, stD);
  } else if (kind == 2) {                                                     // an obelisk on a plinth
    int pw = w, ph = h / 5;
    gfx->fillRect(cx - pw / 2, footY - ph, pw, ph, stM);
    gfx->fillRect(cx - pw / 2, footY - ph, pw, 2, stL);
    int bw = w * 60 / 100;
    gfx->fillRect(cx - bw / 2, top + bw, bw, h - ph - bw, stM);
    gfx->fillTriangle(cx - bw / 2, top + bw, cx + bw / 2, top + bw, cx, top, stL);
    gfx->fillRect(cx + bw / 2 - 3, top + bw, 3, h - ph - bw, stL);
    gfx->fillRect(cx - bw / 2, top + bw, 3, h - ph - bw, stD);
  } else {                                                                    // a slab, leaning, a corner chipped off
    for (int y = 0; y < h; y += 2) {
      int xo = x0 + lean * (h - y) / h;
      gfx->fillRect(xo, top + y, w, 2, stM);
      gfx->fillRect(xo + w - 3, top + y, 3, 2, stL);
      gfx->fillRect(xo, top + y, 3, 2, stD);
    }
    gfx->fillTriangle(x0 + w - 5 + lean, top, x0 + w + lean, top, x0 + w + lean, top + 5, earth);
  }
  gfx->fillRect(cx - w / 2, footY - 4, w, 4, moss);                           // moss creeping up the foot
  for (int i = 0; i < 4; i++) gfx->fillRect(cx - w / 2 + volNoise(i, seed) % w, footY - 4 - volNoise(i + 5, seed) % 5, 2, 2, moss);
  gfx->drawLine(cx - 2, top + h / 2, cx + 3, top + h * 3 / 4, stD);           // a hairline crack
  if (kind != 1) for (int i = 0; i < 2; i++) gfx->fillRect(cx - w / 4, top + h / 2 + i * 4 - 2, w / 2, 1, stD);   // carved lines
}

// A will-o'-wisp: a flickering teardrop flame, violet outside, white-hot inside.
static void graveWisp(int x, int y, uint32_t now, int seed, bool night) {
  float fl = sinf(now / 90.0f + seed * 2.3f);
  int r = 3 + (fl > 0.3f);
  uint16_t out = night ? C565(0x90, 0x70, 0xe8) : C565(0xa8, 0x98, 0xd0);
  gfx->fillTriangle(x - r, y, x + r, y, x + (int)(fl * 2), y - r * 3, out);
  gfx->fillCircle(x, y + 1, r, out);
  gfx->fillTriangle(x - r / 2, y, x + r / 2, y, x + (int)(fl * 1.5f), y - r * 2, C565(0xe4, 0xd8, 0xff));
  gfx->fillRect(x - 1, y, 2, 2, C565(0xff, 0xff, 0xff));
}

// Bones for the graveyard floor. Ivory, lit on the upper right, shaded below.
static void graveBoneCols(bool night, uint16_t c[3]) {
  if (night) { c[0] = C565(0xb4, 0xbc, 0xd4); c[1] = C565(0x7c, 0x86, 0xa4); c[2] = C565(0x2a, 0x30, 0x4c); }
  else       { c[0] = C565(0xf0, 0xe8, 0xd0); c[1] = C565(0xbc, 0xb0, 0x94); c[2] = C565(0x60, 0x56, 0x4a); }
}

// A long bone (femur): a shaded shaft with a lit edge and a knobbed pair at each end.
static void graveFemur(int x0, int y0, int x1, int y1, bool night) {
  uint16_t c[3]; graveBoneCols(night, c);
  gfx->drawLine(x0, y0 + 1, x1, y1 + 1, c[1]);
  gfx->drawLine(x0, y0, x1, y1, c[0]);
  int dx = x1 - x0, dy = y1 - y0, len = (int)sqrtf((float)(dx * dx + dy * dy));
  if (len < 1) return;
  int px = -dy * 2 / len, py = dx * 2 / len;                                 // perpendicular, 2 px
  for (int e = 0; e < 2; e++) {
    int ex = e ? x1 : x0, ey = e ? y1 : y0;
    gfx->fillCircle(ex + px, ey + py, 2, c[0]);
    gfx->fillCircle(ex - px, ey - py, 2, c[1]);
  }
}

// A skull, optionally sunk into the ground up to the jaw.
static void graveSkull(int x, int y, int r, bool buried, bool night, uint16_t earth) {
  uint16_t c[3]; graveBoneCols(night, c);
  gfx->fillCircle(x, y, r, c[0]);
  gfx->fillCircle(x - r / 4, y + r / 4, r * 3 / 4, c[1]);                    // shaded lower left
  gfx->fillCircle(x + r / 5, y - r / 5, r * 3 / 4, c[0]);                    // lit upper right
  gfx->fillRect(x - r * 2 / 3, y + r / 2, r * 4 / 3, r / 2 + 1, c[1]);       // jaw
  for (int t = 0; t < 4; t++) gfx->fillRect(x - r / 2 + t * (r / 3 + 1), y + r / 2 + 1, 1, r / 3, c[2]);   // teeth
  gfx->fillRect(x - r / 2 - 1, y - r / 6, r * 2 / 5 + 2, r / 2 + 1, c[2]);   // eye sockets
  gfx->fillRect(x + r / 10, y - r / 6, r * 2 / 5 + 2, r / 2 + 1, c[2]);
  gfx->fillTriangle(x - 1, y + r / 3, x + 2, y + r / 3, x, y + r / 6, c[2]);   // nose
  if (buried) snowEll(x, y + r, r + 3, r / 2 + 1, earth);
}

// Half a ribcage: a short spine with curved ribs both sides, shrinking toward the bottom.
static void graveRibs(int x, int y, bool night) {
  uint16_t c[3]; graveBoneCols(night, c);
  gfx->drawLine(x, y, x, y + 20, c[1]);
  gfx->drawLine(x + 1, y, x + 1, y + 20, c[0]);
  for (int k = 0; k < 5; k++)
    for (int side = -1; side <= 1; side += 2) {
      int ry = y + 2 + k * 4, w = 11 - k;
      gfx->drawLine(x, ry, x + side * w, ry + 3, side > 0 ? c[0] : c[1]);
      gfx->drawLine(x + side * w, ry + 3, x + side * (w - 2), ry + 8, side > 0 ? c[0] : c[1]);
    }
}

// A row of vertebrae curving across the ground.
static void graveSpine(int x, int y, bool night) {
  uint16_t c[3]; graveBoneCols(night, c);
  for (int i = 0; i < 7; i++) {
    int vx = x + i * 5, vy = y + (int)(sinf(i * 0.7f) * 3.0f);
    gfx->fillRect(vx, vy, 4, 3, c[i & 1 ? 1 : 0]);
    gfx->fillRect(vx + 1, vy - 2, 2, 2, c[1]);                              // the spinous process
  }
}

static PmdMon gGhostMon;
static int16_t gGhostDex = 0;

static bool drawLightning(uint32_t now, int skyBottom, uint8_t seed) {
  uint32_t slot = now / 1000;
  // find the strike this second belongs to: one every 7-16 s, at a time fixed by the seed
  uint32_t period = 7 + volNoise(seed, 91) % 10;
  uint32_t n = slot / period;
  uint32_t at = (n * period + volNoise((int)n + seed, 92) % period) * 1000 + volNoise((int)n, 93) % 1000;
  if (now < at || now - at > 420) return false;
  uint32_t t = now - at;
  if (t < 70) { gfx->fillScreen(C565(0xf4, 0xf2, 0xff)); return true; }   // the flash
  if (t > 160 && t < 220) return false;                                    // a flicker in the middle of the bolt
  int x = 60 + volNoise((int)n * 3 + seed, 94) * 346 / 256, y = 0;
  uint16_t core = C565(0xff, 0xff, 0xff), glow = C565(0xb8, 0xc0, 0xff);
  int k = 0;
  while (y < skyBottom) {
    int nx = x + (int)(volNoise((int)n * 31 + k, 95) % 41) - 20, ny = y + 14 + volNoise((int)n * 17 + k, 96) % 18;
    if (ny > skyBottom) ny = skyBottom;
    for (int d = -2; d <= 2; d++) gfx->drawLine(x + d, y, nx + d, ny, abs(d) < 1 ? core : glow);
    if (volNoise((int)n * 7 + k, 97) % 5 == 0) {                          // a forked branch
      int bx = nx + ((k & 1) ? 26 : -26), by = ny + 22;
      gfx->drawLine(nx, ny, bx, by, glow);
      gfx->drawLine(nx + 1, ny, bx + 1, by, core);
    }
    x = nx; y = ny; k++;
  }
  return false;
}

// Mist drifting along the bottom: every other pixel in a few thin bands, so the picture shows through.
PaintedScene gPainted;
#include "habfx.h"
// Mist over a painted scenery: soft translucent wisps drifting across the ground, blended into the
// picture (no dot pattern, which read as a stripe on the glass), from about the middle of the picture
// down to where the lower panel starts.
static void drawMist(const uint16_t *px, int w, int h, uint32_t now, uint16_t col) {
  const int ox = (466 - w) / 2, y0 = h * 52 / 100, y1 = h * 67 / 100 < 312 ? h * 67 / 100 : 312;
  if (y1 <= y0 || w > 466) return;
  static uint16_t line[466];
  for (int y = y0; y < y1; y++) {
    memcpy(line, px + (size_t)y * w, (size_t)w * 2);
    const int vw = (y - y0) * 256 * 2 / (y1 - y0) > 256 ? 256 : (y - y0) * 256 * 2 / (y1 - y0);   // fades in at the top
    for (int r = 0; r < 2; r++) {
      const int len = 190 + r * 70;
      const int bend = 36 * hfxSin(y * 14 + r * 400) / 256;                 // wavy edges, no steps between rows
      const int start = (int)((now / (120 + r * 50) + r * 233 + bend + 2000) % (uint32_t)(w + len)) - len;
      for (int x = start < 0 ? 0 : start; x < start + len && x < w; x++) {
        const int d = x - start, tri = d < len / 2 ? d : len - d;          // thickest in the middle
        const int a = tri * 2 * vw / len;                                    // 0..256
        line[x] = lerp565(line[x], col, a * 3, 256 * 8);                     // at most 3/8 of the mist colour
      }
    }
    gfx->draw16bitRGBBitmap(ox, y, line, w, 1);
  }
}

// What each painted scenery adds over its picture: lightning, mist and its colour.
struct PaintedFx { bool lightning; bool mist; uint16_t mistCol; };
static const PaintedFx PAINTED_FX[SCENERY_PAINTED_COUNT] = {
  { true, true, C565(0xb0, 0xb8, 0xd8) },    // haunted house
  { true, true, C565(0x90, 0xb0, 0x90) },    // cursed woods
  { false, true, C565(0xe0, 0xb0, 0xf0) },   // dream world
  { true, false, 0 },                         // asylum
  { false, true, C565(0xc0, 0xa0, 0xb0) },   // dark circus
  { true, true, C565(0xa0, 0xa8, 0xc8) },    // castle
  { true, true, C565(0xc0, 0xd0, 0xe0) },    // lake camp
  { false, true, C565(0x90, 0xb8, 0x80) },   // swamp
  { true, true, C565(0xb8, 0xb8, 0xc8) },    // ruined abbey
  { true, true, C565(0xc8, 0xb8, 0xa0) },    // ghost town
  { false, false, 0 },                        // the Christmas square (drawXmas)
  { false, false, 0 },                        // the Christmas home
};

// Its lights: each group of lit pixels goes dim now and then, the way a candle or a bad bulb does.
static bool lightOff(uint8_t g, uint32_t now) {
  uint32_t tick = now / 110;
  int r = volNoise((int)tick + g * 37, 88) % 100;
  if (g % 3 == 0) return r < 22;                                       // a bad bulb: drops out often
  if (g % 3 == 1) return volNoise((int)(now / 900) + g * 11, 89) % 7 == 0 && r < 60;   // a candle: now and then
  return (now / 4000 + g) % 5 == 0 && (now / 120) % 3 == 0;            // a sign that buzzes once in a while
}

// The Christmas square: rockets climb from behind the roofs and burst, and a string of firecrackers goes
// off on the cobbles now and then. Fixed by the clock, so nothing is stored.
static void drawFireworks(uint32_t now) {
  static const uint16_t COL[6] = { C565(0xff, 0x5a, 0x5a), C565(0xff, 0xd2, 0x4a), C565(0x6a, 0xe0, 0x7a),
                                   C565(0x6a, 0xc8, 0xff), C565(0xe0, 0x8a, 0xff), C565(0xff, 0xf0, 0xd0) };
  const uint16_t sky = C565(0x0c, 0x10, 0x28);
  for (int i = 0; i < 3; i++) {
    const uint32_t t0 = now + i * 1130, slot = t0 / 3400, r = hfxHash(slot * 3 + i, 501);
    const int t = (int)(t0 % 3400), x = 50 + i * 130 + (int)(r % 106), top = 70 + (int)((r >> 8) % 70);
    const uint16_t c = COL[(r >> 16) % 6], c2 = COL[(r >> 20) % 6];
    if (t < 700) {                                                     // the climb, with its tail
      const int y = 215 - (215 - top) * (1400 - t) / 1400 * t / 350;
      for (int k = 0; k < 4; k++) gfx->fillRect(x, y + k * 5, 2, 4, lerp565(C565(0xff, 0xe0, 0x90), sky, k, 5));
    } else if (t < 2300) {                                             // the burst: two rings that slow down and fall
      const int b = t - 700, grow = 256 - (1600 - b) / 100 * ((1600 - b) / 100);   // 0..256, easing out
      for (int s = 0; s < 26; s++) {   // 16 outside, 10 inside
        const bool inner = s >= 16;
        const int a = inner ? (s - 16) * 1024 / 10 + 40 : s * 64, R = inner ? 36 : 70;
        const int px = x + R * grow / 256 * hfxSin(a + 256) / 256;
        const int py = top + R * grow / 256 * hfxSin(a) / 256 + b * b / 160000;
        if (b > 1000 && ((s + now / 90) & 1)) continue;                // the last sparks crackle
        gfx->fillRect(px - 1, py - 1, b < 900 ? 5 : 3, b < 900 ? 5 : 3, lerp565(inner ? c2 : c, sky, b, 3200));
      }
      if (b < 120) gfx->fillCircle(x, top, 9 - b / 20, C565(0xff, 0xff, 0xf0));
    }
  }
  const uint32_t cs = now / 5200, ct = now % 5200;                     // the firecrackers: pops running along a string
  if (ct < 1300) {
    const uint32_t r = hfxHash(cs, 733);
    const int x0 = (r & 1) ? 62 : 330, at = (int)(ct / 90);
    for (int k = 0; k < 14; k++) {
      const int x = x0 + k * 6, y = 292 + hfxSin(k * 90) * 3 / 256;
      if (k > at) { gfx->fillRect(x, y, 3, 7, C565(0xd8, 0x30, 0x30)); continue; }   // still to go off
      if (k < at - 1) { if (k > at - 6) gfx->drawPixel(x, y - 6 - (at - k) * 2, C565(0xa0, 0xa0, 0xb0)); continue; }
      const uint16_t f = (k & 1) ? C565(0xff, 0xf0, 0x90) : C565(0xff, 0xff, 0xff);
      gfx->fillCircle(x + 1, y, 4, f);
      for (int d = -1; d <= 1; d += 2) { gfx->drawLine(x, y, x + d * 11, y - 9, f); gfx->drawLine(x, y, x + d * 10, y + 6, f); }
    }
  }
}

// The Christmas sceneries: every little light of the picture twinkles in turn, gently.
static void drawXmas(bool home, uint32_t now) {
  const int ox = (466 - gPainted.w) / 2;
  for (uint16_t i = 0; i < gPainted.nRuns; i++) {
    const SceneRun &r = gPainted.runs[i];
    if (r.y >= gPainted.h || r.y >= 264 || (r.group + now / 420) % 4) continue;
    const uint16_t *row = gPainted.px + (size_t)r.y * gPainted.w;
    for (uint16_t j = 0; j < r.n && r.x + j < gPainted.w; j++)
      gfx->drawPixel(ox + r.x + j, r.y, lerp565(row[r.x + j], C565(0x30, 0x20, 0x18), 1, 2));
  }
  if (!home) { drawFireworks(now); return; }
  for (int i = 0; i < 12; i++) {                                       // snow falling outside the window
    const uint32_t r = hfxHash(i, 611);
    gfx->fillRect(188 + (int)(r % 54), 58 + (int)((now / (38 + r % 17) + (r >> 8)) % 126), 2, 2, C565(0xe8, 0xf0, 0xff));
  }
}

// Draws painted scenery k (a picture number, see picIsHabitat); false if its picture is not on the card
// (the caller falls back).
static const uint16_t HABITAT_FX[HABITAT_COUNT] = HABITAT_FX_TABLE;

// The drawn biome as a painted picture (/mons/bio<N>.bin), dimmed at night by the loader. False when the card does
// not have it: the caller draws the scenery as before.
static bool drawBiomePicture(uint8_t biome, uint32_t now) {
  if (biome >= BIOME_COUNT || !gPainted.load((uint8_t)(PIC_BIO_FIRST + biome), gNight)) return false;
  static uint8_t darkB = 0xFF; static bool darkNight = false, dark = false;
  if (darkB != biome || darkNight != gNight) {   // a dark place reads in the night ink
    uint32_t sum = 0, n = 0;
    for (int y = 20; y < 110 && y < gPainted.h; y += 3)
      for (int x = 100; x < gPainted.w - 100; x += 5, n++) {
        const uint16_t c = gPainted.px[(size_t)y * gPainted.w + x];
        sum += ((c >> 11) << 3) * 3 + (((c >> 5) & 63) << 2) * 6 + ((c & 31) << 3);
      }
    dark = n && sum / n < 1150;
    darkB = biome; darkNight = gNight;
  }
  gDarkBg = dark;
  hfxPicture(gPainted.px, gPainted.w, gPainted.h, 0, now);
  // alive like every other picture: what moves over it depends on the place (habfx.h)
  static const uint16_t BIO_FX[BIOME_COUNT] = {
    HFX_SWAY | HFX_PETALS | HFX_BIRDS,        // meadow
    HFX_GLINT | HFX_SAND | HFX_BIRDS,         // beach
    HFX_SWAY | HFX_LEAVES | HFX_FIREFLIES,    // forest
    HFX_EMBERS | HFX_DUST,                    // volcano
    HFX_SWAY | HFX_BIRDS | HFX_DUST,          // mountain
    HFX_SNOW | HFX_GLINT,                     // snow
    HFX_FIREFLIES | HFX_DUST };               // graveyard
  const uint16_t fx = powerFxAllowed(gPowerLevel) ? BIO_FX[biome] : 0;   // still when the battery is low
  if (fx) hfxParticles(gPainted.px, gPainted.w, gPainted.h, fx, now);
  return true;
}

static bool drawPainted(uint8_t k, uint32_t now) {
  if (picIsHabitat(k)) {                          // a creature's own habitat: a daylight picture, dimmed at night
    if (!gPainted.load(k, gNight)) return false;
    {   // a dark place (the deep sea, a cave) reads in the night ink, like a terror scenery
      static uint8_t darkK = 0xFF; static bool darkNight = false, dark = false;
      if (darkK != k || darkNight != gNight) {
        uint32_t sum = 0, n = 0;
        for (int y = 20; y < 110 && y < gPainted.h; y += 3)
          for (int x = 100; x < gPainted.w - 100; x += 5, n++) {
            const uint16_t c = gPainted.px[(size_t)y * gPainted.w + x];
            sum += ((c >> 11) << 3) * 3 + (((c >> 5) & 63) << 2) * 6 + ((c & 31) << 3);   // luma x10
          }
        dark = n && sum / n < 1150;  // darker than about 115 of 255
        darkK = k; darkNight = gNight;
      }
      gDarkBg = dark;
    }
    // alive: wind, water and a few particles (habfx.h); still when the battery is low
    const uint16_t fx = powerFxAllowed(gPowerLevel) ? HABITAT_FX[k - HABITAT_FIRST] : 0;
    hfxPicture(gPainted.px, gPainted.w, gPainted.h, fx, now);
    if (fx) hfxParticles(gPainted.px, gPainted.w, gPainted.h, fx, now);
    return true;
  }
  const uint8_t n = picFile(k);                   // its place among the painted sceneries
  if (n >= SCENERY_PAINTED_COUNT || !gPainted.load(k)) return false;
  gDarkBg = true;
  const PaintedFx &fx = PAINTED_FX[n];
  if (fx.lightning && drawLightning(now, HORIZON - 40, k)) return true;
  gfx->draw16bitRGBBitmap((466 - gPainted.w) / 2, 0, gPainted.px, gPainted.w, gPainted.h);
  int ox = (466 - gPainted.w) / 2;
  // The flickering lights. The bright spots found in the pictures are real lamps only in the haunted
  // house's windows, the asylum's door and the circus bulbs; elsewhere they were the moon, stairs,
  // sky and puddles on the ground, which flickered like interference. So only those three flicker,
  // and only above the ground.
  const bool lamps = n == 0 || n == 3 || n == 4;
  for (uint16_t i = 0; lamps && i < gPainted.nRuns; i++) {
    const SceneRun &r = gPainted.runs[i];
    if (r.y >= gPainted.h || r.y >= 280 || !lightOff(r.group, now)) continue;
    const uint16_t *row = gPainted.px + (size_t)r.y * gPainted.w;
    for (uint16_t j = 0; j < r.n && r.x + j < gPainted.w; j++)
      gfx->drawPixel(ox + r.x + j, r.y, lerp565(row[r.x + j], C565(0x10, 0x0c, 0x18), 2, 3));
  }
  if (k >= PIC_XMAS && gPowerLevel == PL_NORMAL) drawXmas(n == 11, now);
  if (fx.mist) drawMist(gPainted.px, gPainted.w, gPainted.h, now, fx.mistCol);
  if (fx.lightning) drawLightning(now, HORIZON - 40, k);   // the bolt over the picture
  return true;
}

static void drawGraveyard(uint32_t now, bool night, int h, uint16_t top, uint16_t bot, uint16_t soil) {
  auto skyAt = [&](int y) { return lerp565(top, bot, y < 0 ? 0 : y, HORIZON); };
  const int B = HORIZON + 2;
  uint16_t hz = skyAt(HORIZON - 30);
  uint16_t dark = night ? C565(0x0c, 0x0a, 0x1c) : C565(0x30, 0x2a, 0x40);

  // bare gnarled trees along the horizon, hazed toward the sky
  uint16_t farT = lerp565(dark, hz, 1, 3);
  for (int i = 0; i < 9; i++) {
    int x = 14 + i * 56 + volNoise(i, 81) % 20, ht = 34 + volNoise(i, 82) % 30;
    gfx->drawLine(x, B, x + volNoise(i, 83) % 5 - 2, B - ht, farT);
    gfx->drawLine(x + 1, B, x + 1 + volNoise(i, 83) % 5 - 2, B - ht, farT);
    for (int b = 0; b < 4; b++) {                                              // crooked branches, alternating sides
      int by = B - ht * (30 + b * 18) / 100, dir = (b & 1) ? 1 : -1, len = 8 + volNoise(i + b, 84) % 10;
      gfx->drawLine(x, by, x + dir * len, by - len / 2 - 3, farT);
      gfx->drawLine(x + dir * len, by - len / 2 - 3, x + dir * (len + 5), by - len - 4, farT);
    }
  }

  // the haunted house on a far hill: a main block, a roof with a gable, a tower, lit windows
  snowEll(280, B, 100, 12, lerp565(dark, hz, 1, 4));
  uint16_t hs = lerp565(dark, hz, 1, 5);
  gfx->fillRect(246, B - 40, 70, 40, hs);                                      // main block
  gfx->fillTriangle(240, B - 40, 322, B - 40, 281, B - 62, hs);               // roof
  gfx->fillRect(252, B - 66, 16, 26, hs);                                      // tower
  gfx->fillTriangle(249, B - 66, 271, B - 66, 260, B - 88, hs);               // its spire
  gfx->fillRect(300, B - 58, 6, 14, hs);                                       // chimney
  uint16_t win = night ? C565(0xff, 0xd0, 0x70) : C565(0xd8, 0xc0, 0x80);
  static const int16_t WN[5][2] = { { 256, 56 }, { 262, 28 }, { 274, 24 }, { 290, 24 }, { 303, 24 } };   // x, height above the base
  for (int i = 0; i < 5; i++) {
    int flick = volNoise((int)(now / 160) + i * 7, 85);                         // some windows flicker out for a beat
    if (flick < (night ? 26 : 90)) continue;
    gfx->fillRect(WN[i][0], B - WN[i][1], 5, 7, i == 1 ? C565(0xa8, 0x80, 0xff) : win);
  }

  // low fog behind the fence
  uint16_t fog = lerp565(soil, C565(0xd0, 0xc8, 0xf0), 1, night ? 7 : 4);
  for (int k = 0; k < 3; k++) {
    int x = (int)((k * 220 + now / (60 + k * 17)) % 700) - 170;
    snowEll(x, B + 6 + k * 6, 110 + k * 10, 5, fog);
  }

  // iron fence along the back: pointed bars between two rails, with taller posts
  uint16_t fc = night ? C565(0x10, 0x10, 0x20) : C565(0x2e, 0x2a, 0x3c);
  uint16_t fl = night ? C565(0x34, 0x3c, 0x60) : C565(0x6c, 0x66, 0x80);
  gfx->fillRect(0, B + 6, 466, 2, fc);
  gfx->fillRect(0, B + 16, 466, 2, fc);
  for (int x = 4; x < 466; x += 9) {
    gfx->fillRect(x, B, 2, 22, fc);
    gfx->fillTriangle(x - 1, B, x + 3, B, x + 1, B - 5, fc);
    gfx->fillRect(x + 1, B + 1, 1, 18, fl);                                    // lit edge
  }
  for (int x = 40; x < 466; x += 117) {                                          // taller posts with ball tops
    gfx->fillRect(x, B - 8, 5, 30, fc);
    gfx->fillCircle(x + 2, B - 10, 4, fc);
    gfx->fillRect(x + 3, B - 6, 2, 26, fl);
  }

  // gravestones: three rows back to front, nothing in the poop corner
  graveStone(196, B + 20, 0, 22, 28, 0, 1, night);
  graveStone(262, B + 18, 1, 26, 34, 0, 2, night);
  graveStone(330, B + 20, 2, 22, 40, 0, 3, night);
  graveStone(404, B + 22, 3, 24, 28, 4, 4, night);
  graveStone(300, B + 40, 3, 26, 28, -5, 5, night);
  graveStone(372, B + 46, 0, 30, 36, 0, 6, night);
  graveStone(442, B + 40, 1, 26, 32, 0, 7, night);

  // bones scattered about the ground, clear of the poop corner
  {
    uint16_t earth = night ? C565(0x1c, 0x1a, 0x2a) : C565(0x44, 0x40, 0x52);
    graveSpine(178, 274, night);
    graveFemur(288, 268, 312, 261, night);
    graveSkull(356, 262, 6, true, night, earth);
    graveSkull(330, 284, 8, false, night, earth);
    graveFemur(380, 288, 406, 280, night);
    graveFemur(388, 280, 402, 292, night);                                  // the two cross in the middle
    graveRibs(422, 262, night);
  }

  // fog drifting in front of the stones
  for (int k = 0; k < 3; k++) {
    int x = (int)((k * 240 + 200 + now / (45 + k * 13)) % 720) - 180;
    snowEll(x, 286 + k * 8, 130 + k * 12, 6, lerp565(soil, C565(0xd0, 0xc8, 0xf0), 1, night ? 6 : 4));
  }

  // wisps drifting among the graves, more of them at night
  for (int i = 0; i < (night ? 5 : 2); i++) {
    int x = 190 + (int)(sinf(now / 2100.0f + i * 1.9f) * 80.0f) + i * 36;
    int y = 262 - (int)((sinf(now / 1300.0f + i * 2.4f) + 1.0f) * 12.0f) - i * 4;
    if (x < 170 && y > 250) continue;
    graveWisp(x, y, now, i, night);
  }

  // the small ghost: GASTLY by day, HAUNTER at night, drifting about the upper air
  int16_t want = night ? 93 : 92;
  if (gGhostDex != want) { gGhostMon.unload(); gGhostDex = want; gGhostMon.load(want, false); }
  if (gGhostMon.loaded) {
    float ph = now / 7400.0f;
    int x = 180 + (int)(110.0f * sinf(ph)), y = 176 + (int)(12.0f * sinf(now / 1900.0f));
    uint8_t act = cosf(ph) > 0 ? PMD_WALKR : PMD_WALKL;
    if (!gGhostMon.has(act)) act = PMD_IDLE;
    drawPmdActZ(gGhostMon, act, x, y, now, true, false, 1, night ? 80 : 100, 220);
  }

  // two bats crossing the night sky
  if (night)
    for (int g = 0; g < 2; g++) {
      int x = 520 - (int)(now / 22 + g * 300) % 640, y = 96 + g * 30 + (int)(sinf(now / 500.0f + g * 2.0f) * 8.0f);
      int up = ((now / 110 + g) & 1) ? -5 : 3;
      uint16_t bc = C565(0x0a, 0x08, 0x14);
      gfx->fillRect(x - 1, y - 1, 3, 3, bc);
      gfx->drawLine(x - 8, y + up, x - 1, y, bc);
      gfx->drawLine(x + 1, y, x + 8, y + up, bc);
      gfx->drawLine(x - 8, y + up, x - 5, y + up + 3, bc);
      gfx->drawLine(x + 8, y + up, x + 5, y + up + 3, bc);
    }
}

// Rain, snow or a storm over the scene (the temperature goes by the clock). Drawn
// after the background and before the creature, so it rains BEHIND it.
float snowDepth = 0;              // 0..1, the snow lying on the ground

// a horizontal run that wraps around the screen edge
static void wrapHLine(int x, int y, int w, uint16_t col) {
  x = ((x % 466) + 466) % 466;
  if (x + w <= 466) { gfx->drawFastHLine(x, y, w, col); return; }
  gfx->drawFastHLine(x, y, 466 - x, col);
  gfx->drawFastHLine(0, y, w - (466 - x), col);
}

void drawSkyWeather(uint32_t now) {
  uint8_t wx = weatherShown(now);
  // the snow on the ground builds over ~20 min of snowing and melts over ~1 h
  static uint32_t lastMs = 0;
  uint32_t dt = lastMs ? now - lastMs : 0;
  lastMs = now;
  if (dt > 5000) dt = 5000;
  snowDepth += wxIsSnow(wx) ? dt / (20.0f * 60000.0f) : -(dt / (60.0f * 60000.0f));
  if (snowDepth < 0) snowDepth = 0;
  if (snowDepth > 1) snowDepth = 1;
  if (snowDepth > 0.01f) {
    int sh = 4 + (int)(snowDepth * 24);
    gfx->fillRoundRect(-60, HORIZON - 14, 586, 14 + sh, 22, UI_WHITE);   // the hill turns white
    for (int k = 0; k < 9; k++)                                          // and drifts on the ground
      gfx->fillCircle(20 + k * 54, HORIZON + 38 + (k % 3) * 14, 4 + (int)(snowDepth * 10), UI_WHITE);
  }
  if (wx == WX_NONE) return;
  if (wx == WX_FOG) {                // pale mist drifting slowly across
    uint16_t mist = gNight ? C565(0x4c, 0x52, 0x60) : C565(0xec, 0xf0, 0xf4);
    for (int b = 0; b < 4; b++) {
      int y0 = 118 + b * 46 + (int)(sinf(now / 3000.0f + b) * 6);
      int off = (int)(now / (60 + b * 15)) + b * 120;
      for (int y = y0; y < y0 + 22; y += 2) wrapHLine(off + (y % 6) * 9, y, 280, mist);
    }
  }
  if (wx == WX_RAIN || wx == WX_STORM) {
    uint16_t pc = C565(0x6c, 0x84, 0xa0);           // puddles, and the drops landing in them
    static const int16_t PX[3] = { 40, 330, 400 };
    for (int k = 0; k < 3; k++) {
      gfx->fillRoundRect(PX[k], 292 + k * 4, 54, 8, 4, pc);
      uint32_t ph = (now / 70 + k * 7) % 12;
      if (ph < 3) {
        int sx = PX[k] + 12 + (int)((now / 840 + k * 13) % 30), sy = 294 + k * 4;
        gfx->drawLine(sx, sy, sx - 4 - (int)ph * 2, sy - 6 - (int)ph * 2, C565(0xd8, 0xe4, 0xf4));
        gfx->drawLine(sx, sy, sx + 4 + (int)ph * 2, sy - 6 - (int)ph * 2, C565(0xd8, 0xe4, 0xf4));
      }
    }
  }
  if (wx == WX_RAIN || wx == WX_STORM) {
    uint16_t rc = C565(0xc8, 0xd8, 0xf0);
    int n = wx == WX_STORM ? 70 : 44;
    for (int k = 0; k < n; k++) {
      int x = (int)((k * 97 + now / 6) % 486) - 10;
      int y = (int)((k * 151 + now / 2) % 466);
      gfx->drawLine(x, y, x - 4, y + 14, rc);
    }
    // lightning about every 20 s, and its thunder -- never at night or while it sleeps
    static bool wasFlash = false;
    bool flash = wx == WX_STORM && now % 20000 < 120;
    if (flash) gfx->fillRect(0, 0, 466, 140, C565(0xf0, 0xf4, 0xff));
    if (flash && !wasFlash && !gNight && !pet.sleeping) sfxPlay(SFX_THUNDER);
    wasFlash = flash;
  } else if (wxIsSnow(wx)) {
    for (int k = 0; k < 40; k++) {
      int x = (int)((k * 113 + (int)(sinf(now / 900.0f + k) * 12)) % 466);
      int y = (int)((k * 131 + now / 14) % 466);
      gfx->fillCircle(x, y, 2 + (k % 2), UI_WHITE);
    }
  }
}

// The drawn sceneries put their detail between the horizon and row 312, where the lower panel used to start. With the
// panel gone the ground runs on to the bottom edge: carry on the nearest strip of it (grass, rocks, snow) row after
// row, each copy slid sideways so the repeat does not show. The wind in the grass is in the strip, so it moves too.
static void extendGround() {
  uint16_t *fb = gfx->getFramebuffer();
  if (!fb) return;
  const int SRC = 272, ROWS = 40, FROM = 312;
  static const int16_t SHIFT[4] = { 0, 131, 287, 59 };
  for (int y = FROM, c = 0; y < 466; c++) {
    const int sh = SHIFT[c & 3];
    for (int j = 0; j < ROWS && y < 466; j++, y++) {
      const uint16_t *s = fb + (size_t)(SRC + j) * 466;
      uint16_t *d = fb + (size_t)y * 466;
      memcpy(d, s + sh, (size_t)(466 - sh) * 2);
      if (sh) memcpy(d + (466 - sh), s, (size_t)sh * 2);
    }
  }
}

void drawScene(uint8_t biome, uint32_t now, bool night) {
  int h = sceneHour();
  uint16_t top, bot;
  if (night)            { top = C565(0x0c, 0x12, 0x24); bot = C565(0x1e, 0x26, 0x46); }
  else if (h < 8)       { top = C565(0xd1, 0x6a, 0x86); bot = C565(0xf3, 0xb8, 0x7c); }  // sunrise
  else if (h < 18)      { top = C565(0x8f, 0xc8, 0xea); bot = C565(0xdc, 0xee, 0xe6); }  // day
  else                  { top = C565(0xc7, 0x5a, 0x4a); bot = C565(0xf0, 0xae, 0x64); }  // sunset

  if (biome == BIOME_GRAVEYARD) {  // graveyard: always dusky, violet-grey, even at noon
    top = lerp565(top, night ? C565(0x1c, 0x10, 0x34) : C565(0x4c, 0x40, 0x6c), night ? 1 : 3, night ? 2 : 4);
    bot = lerp565(bot, night ? C565(0x42, 0x2c, 0x5c) : C565(0xb4, 0x9c, 0xc4), 1, 2);
  }
  if (biome == BIOME_SNOW) {  // snow: cold, overcast tint
    top = lerp565(top, night ? C565(0x0a, 0x18, 0x30) : C565(0xa8, 0xc0, 0xd8), 1, 3);
    bot = lerp565(bot, night ? C565(0x2a, 0x3c, 0x66) : C565(0xea, 0xf2, 0xfa), 1, 2);
  }
  if (biome == BIOME_FOREST && !night) bot = lerp565(bot, C565(0xcc, 0xe8, 0xd4), 1, 3);   // forest: faint green haze
  uint8_t wx = weatherShown(now);
  bool overcast = wx >= WX_CLOUDY;
  if (overcast) {  // the weather outside: grey skies, darker when it rains
    uint16_t grey = night ? C565(0x22, 0x26, 0x30) : wx >= WX_RAIN ? C565(0x88, 0x90, 0x9c) : C565(0xb4, 0xbc, 0xc6);
    top = lerp565(top, grey, 2, 3);
    bot = lerp565(bot, grey, 1, 2);
  }
  if (biome == BIOME_VOLCANO) {  // volcano: ash-red sky, hazier toward the horizon
    top = lerp565(top, night ? C565(0x2a, 0x0e, 0x14) : C565(0x6a, 0x2c, 0x2c), 1, 2);
    bot = lerp565(bot, night ? C565(0x6a, 0x24, 0x1c) : C565(0xf0, 0x7c, 0x3c), 1, 2);
  }

  // sky in bands
  for (int y = 0; y < HORIZON; y += 8)
    gfx->fillRect(0, y, 466, 8, lerp565(top, bot, y, HORIZON));

  // sol o luna
  if (overcast) {
    uint16_t cc = night ? C565(0x40, 0x46, 0x54) : wx >= WX_RAIN ? C565(0xa0, 0xa6, 0xb0) : C565(0xe4, 0xe8, 0xec);
    drawClouds(now, cc, lerp565(cc, top, 1, 2));
  } else if (night) {
    const int moonY = 122;   // clear of the header text above it
    drawStars(now, top, bot, HORIZON - 10);
    drawMoon(360, moonY, lerp565(top, bot, moonY, HORIZON));
  } else if (h < 18) {
    drawSun(360, 84, 24, h < 8 ? C565(0xff, 0xc8, 0x6a) : C565(0xff, 0xd9, 0x5c),
            lerp565(top, bot, 84, HORIZON), now);
    drawClouds(now, biome == BIOME_VOLCANO ? C565(0xc8, 0x9c, 0x90) : C565(0xff, 0xff, 0xff),
               lerp565(top, bot, 150, HORIZON));
  } else {
    drawSun(233, biome == BIOME_BEACH ? SEA_TOP : HORIZON - 6, 32, C565(0xff, 0xe6, 0xa0),
            lerp565(top, bot, biome == BIOME_BEACH ? SEA_TOP : HORIZON - 6, HORIZON), now);  // setting sun
  }

  // beach sea: a strip of water over the sand
  uint16_t soil = BIOME_SOIL[biome < BIOME_COUNT ? biome : 0];
  if (night) soil = lerp565(soil, C565(0x16, 0x1c, 0x30), 9, 16);
  if (biome != BIOME_BEACH && (gBeachMon.loaded || gBeachTried || gBeachBird.loaded || gBeachBirdTried)) {
    gBeachMon.unload(); gBeachTried = false;
    gBeachBird.unload(); gBeachBirdTried = false;
  }
  if (biome != BIOME_GRAVEYARD && (gGhostMon.loaded || gGhostDex)) { gGhostMon.unload(); gGhostDex = 0; }
  if (biome != BIOME_MOUNTAIN && (gMtnFly.loaded || gMtnWalk.loaded || gMtnDay != -1)) {
    gMtnFly.unload(); gMtnWalk.unload(); gMtnDay = -1;
  }
  if (biome != BIOME_MEADOW && (gMeadowFly.loaded || gMeadowWalk.loaded || gMeadowFlyDex || gMeadowWalkTried)) {
    gMeadowFly.unload(); gMeadowWalk.unload(); gMeadowFlyDex = 0; gMeadowWalkTried = false;
  }
  if (biome != BIOME_SNOW && (gSnowMon.loaded || gSnowMonDex)) { gSnowMon.unload(); gSnowMonDex = 0; }
  if (biome != BIOME_VOLCANO && (gVolcanoMon.loaded || gVolcanoTried)) { gVolcanoMon.unload(); gVolcanoTried = false; }
  if (biome != BIOME_FOREST && (gForestBee.loaded || gForestBug.loaded || gForestBat.loaded || gForestTried || gForestBatTried)) {
    gForestBee.unload(); gForestBug.unload(); gForestBat.unload();
    gForestTried = gForestBatTried = false;
  }
  if (biome == BIOME_BEACH) {  // beach: draws its own sea, sand and tide
    drawBeach(now, night, h, top, bot, soil);
    extendGround();
    return;
  }

  // ground
  gfx->fillRect(0, HORIZON, 466, 466 - HORIZON, soil);
  uint16_t hill = lerp565(soil, night ? C565(0x0c, 0x12, 0x24) : C565(0xff, 0xff, 0xff), 3, 16);
  gfx->fillRoundRect(-60, HORIZON - 14, 586, 60, 30, hill);

  // biome details
  uint16_t dk = lerp565(soil, C565(0x10, 0x18, 0x20), night ? 11 : 7, 16);
  if (biome == BIOME_FOREST) {  // forest
    drawForest(now, night, h, top, bot, soil);
  } else if (biome == BIOME_VOLCANO) {  // volcano
    drawVolcano(now, night, top, bot);
  } else if (biome == BIOME_MOUNTAIN) {  // mountain
    drawMountain(now, night, h, top, bot, soil);
  } else if (biome == BIOME_SNOW) {  // snow
    drawSnow(now, night, h, top, bot, soil);
  } else if (biome == BIOME_GRAVEYARD) {  // graveyard
    drawGraveyard(now, night, h, top, bot, soil);
  } else if (biome == BIOME_MEADOW) {  // meadow
    drawMeadow(now, night, h, top, bot, soil);
  }
  extendGround();
}

// first game: pick a starter among Bulbasaur / Charmander / Squirtle
const UiFont &uiFitAll(const UiFont &f, const char *const *s, const int *maxW, int n);   // defined with uiTextFit

void renderStarterSelect() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  const char *t = T(S_CHOOSE_STARTER);
  uiTextFit(UIF_SMALL, CX, 82, t, UI_INK, 1, 300);
  // the three names share one size: the longest one decides it
  const char *nm[3]; int nw[3]; int nn = starterCountShown(pet.region);
  if (nn > 3) nn = 3;
  for (int i = 0; i < nn; i++) { nm[i] = DEX_TBL[starterOf(pet.region, i)].name; nw[i] = 208; }
  const UiFont &nameFont = uiFitAll(UIF_BIG, nm, nw, nn);
  for (int i = 0; i < nn; i++) {
    int16_t d = starterOf(pet.region, i);
    const DexEntry &de = DEX_TBL[d];
    int ry = STARTER_ROW_Y + i * (STARTER_ROW_H + STARTER_ROW_GAP);
    gfx->fillRoundRect(70, ry, 326, STARTER_ROW_H, 14, lerp565(de.accent, UI_WHITE, 6, 8));
    gfx->drawRoundRect(70, ry, 326, STARTER_ROW_H, 14, de.accent);
    const uint8_t *th = thumbs.get(d);     // starter thumbnail (if the SD is ready)
    if (th) drawThumb(th, 76, ry - 5, 3, false);
    uiText(nameFont, 178, ry + 45, de.name, UI_INK, 0);
  }
  gfx->flush();
}

// ---------- crash breadcrumbs ----------
//
// "It has a mini crash" is not a bug report you can act on, because the board
// never says WHY it restarted. These three live in RTC memory, which survives
// a panic, a watchdog and a software reset -- everything except pulling the
// power -- so the next boot can say what the firmware was doing when it died.
//
// Written every frame. That is one word to RTC RAM per render, which costs
// nothing next to a full-screen redraw, and it means the crumb always names
// the screen that was actually on the panel rather than the last one opened.
#define CRUMB_MAGIC 0x7AABE10C
RTC_NOINIT_ATTR uint32_t gCrumbMagic;
RTC_NOINIT_ATTR uint32_t gCrumbScreen;
RTC_NOINIT_ATTR uint32_t gCrumbHeap;


// Which screen is on the panel RIGHT NOW, in the same order render() tests.
uint8_t uiCurrentScreen() {
  if (pet.awaitingStarter()) return starterRegionDone ? SCR_STARTER : SCR_REGION;
  if (galleryOpen) return galleryPick ? SCR_DEXPICK : SCR_GALLERY;
  if (movePickOpen) return SCR_MOVEPICK;
  if (partyOpen) return boxOpen ? SCR_BOX : SCR_PARTY;
  if (kbOpen) return SCR_KEYBOARD;
  if (cardOpen) return SCR_CARD;
  if (playerOpen) return SCR_PLAYER;
  if (clockOpen) return SCR_CLOCK;
  if (btlWinUntil) return SCR_WIN;
  if (battleOpen) return SCR_BATTLE;
  if (pickOpen) return SCR_PICK;
  if (lanOpen) return SCR_LAN;
  if (gymOpen) return gymPick ? SCR_GYMPICK : SCR_GYM;
  if (pet.hasLearnOffer()) return SCR_LEARN;
  if (gameOpen || sackOpen || spdOpen || fpOpen || scrubOpen || tourOpen) return SCR_GAME;
  if (shopOpen) return SCR_MENU;               // the shop can open over the store
  if (placeScene) return SCR_GAME;
  if (trainOpen || fpMenuCat || arcadeView) return SCR_TRAIN;
  if (menuOpen || missionsOpen || walletOpen || hubOpen || shopOpen || bagOpen || foodOpen || bathOpen || sleepOpen || mapOpen || trophyOpen || choresOpen || piggyOpen || diaryOpen || mailOpen || albumOpen || gymCardOpen || stepsOpen) return SCR_MENU;
  return SCR_MAIN;
}

static void crumbDrop() {
  gCrumbMagic = CRUMB_MAGIC;
  gCrumbScreen = uiCurrentScreen();
  gCrumbHeap = ESP.getFreeHeap();
}

static const char *resetReasonName(int r) {
  switch (r) {
    case ESP_RST_POWERON:  return "power on";
    case ESP_RST_EXT:      return "reset pin";
    case ESP_RST_SW:       return "software (our own restart)";
    case ESP_RST_PANIC:    return "PANIC -- a crash";
    case ESP_RST_INT_WDT:  return "INTERRUPT WATCHDOG";
    case ESP_RST_TASK_WDT: return "TASK WATCHDOG -- something blocked too long";
    case ESP_RST_WDT:      return "watchdog";
    case ESP_RST_BROWNOUT: return "BROWNOUT -- the supply sagged";
    case ESP_RST_DEEPSLEEP: return "deep sleep";
    case 11:               return "USB (cable plugged in)";
    default: return "unknown";
  }
}

// Printed once at boot. On a clean start it is one line; after a crash it says
// which screen was up and how much heap was left, which is the whole point.
void bootReport() {
  int r = (int)esp_reset_reason();
  bool bad = (r == ESP_RST_PANIC || r == ESP_RST_INT_WDT ||
              r == ESP_RST_TASK_WDT || r == ESP_RST_WDT || r == ESP_RST_BROWNOUT);
  Serial.printf("boot: reset=%s heap=%u psram=%u\n", resetReasonName(r),
                (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getFreePsram());
  if (bad && gCrumbMagic == CRUMB_MAGIC) {
    Serial.printf("CRASH: it died on the '%s' screen with heap=%u\n",
                  gCrumbScreen < SCR_COUNT ? SCREEN_NAME[gCrumbScreen] : "?",
                  (unsigned)gCrumbHeap);
  } else if (bad) {
    Serial.println("CRASH: no breadcrumb (RTC memory was lost too)");
  }
  gCrumbMagic = 0;   // one report per crash, not on every later boot
}

// ---------- ambient life over the region landscapes ----------
//
// Sparkles on the pixels the packer found in the picture (water, lit windows, stars) and, by region
// and mood, something that drifts: petals, maple leaves, ash and embers, snow, pollen, hibiscus
// petals, fireflies, birds. The rules are pure (scenery.h: fxKind, fxParticle...); this only paints
// them with 2 to 4 px blocks, like the doubled art. Drawn over the picture, under the creature.

static void fxBlock(int x, int y, int w, int h, uint16_t c) {
  if (x > 470 || y > 312 || x + w < 0 || y + h < 0) return;
  gfx->fillRect(x, y, w, h, c);
}

static void drawLandscapeFx(uint8_t region, uint8_t variant, uint32_t now, uint8_t weatherKind) {
  // sparkles first, always: they belong to the picture
  const uint16_t spark = variant == SCN_NIGHT ? C565(0xff, 0xe6, 0x96) : variant == SCN_GOLD ? C565(0xff, 0xec, 0xbe) : C565(0xff, 0xff, 0xff);
  for (uint8_t i = 0; i < gScenery.nspots; i++) {
    float tw = fxTwinkle(now, i);
    if (tw < 0.25f) continue;
    int x = gScenery.spots[i * 2] * 2, y = gScenery.spots[i * 2 + 1] * 2;
    fxBlock(x, y, 4, 4, spark);
    if (tw > 0.7f) { fxBlock(x - 4, y + 1, 12, 2, spark); fxBlock(x + 1, y - 4, 2, 12, spark); }
  }
  if (!fxDriftAllowed(weatherKind)) return;           // rain, snow and storms are the real weather's
  const uint8_t kind = fxKind(region, variant);
  const uint8_t n = fxCount(kind, variant);
  for (uint8_t i = 0; i < n; i++) {
    const FxP p = fxParticle(kind, now, i);
    uint16_t c = 0xFFFF;
    int w = p.size, h = p.size;
    switch (kind) {
      case LFX_PETALS: c = p.shade == 0 ? C565(0xff, 0xae, 0xc4) : p.shade == 1 ? C565(0xff, 0xff, 0xff) : C565(0xff, 0xd6, 0xe2); break;
      case LFX_LEAVES: {
        c = p.shade == 0 ? C565(0xe8, 0x78, 0x28) : p.shade == 1 ? C565(0xc8, 0x3c, 0x28) : C565(0xf0, 0xbe, 0x3c);
        if (((now / 300u) + i) & 1u) { w = 7; h = 5; } else { w = 5; h = 7; }                // it tumbles
        break;
      }
      case LFX_EMBERS:
        if (variant == SCN_DAY) c = p.shade == 0 ? C565(0x8c, 0x84, 0x80) : C565(0xb4, 0xaa, 0xa0);   // ash
        else c = p.shade == 0 ? C565(0xff, 0x96, 0x3c) : C565(0xff, 0xd2, 0x5a);                       // embers
        if (((now / 90u) + i) % 5u == 0u) continue;                                                    // they flicker
        break;
      case LFX_SNOW: c = p.shade ? C565(0xff, 0xff, 0xff) : C565(0xe6, 0xf0, 0xfa); break;
      case LFX_POLLEN: c = p.shade == 0 ? C565(0xce, 0xb0, 0xff) : C565(0xff, 0xff, 0xff); break;
      case LFX_FLOWERS: c = p.shade == 0 ? C565(0xe8, 0x3c, 0x46) : p.shade == 1 ? C565(0xfa, 0x82, 0xaa) : C565(0xfa, 0xd2, 0x50); break;
      case LFX_FIREFLIES:
        c = p.shade == 0 ? C565(0x78, 0x96, 0x3c) : p.shade == 1 ? C565(0xc8, 0xe6, 0x5a) : C565(0xf0, 0xff, 0x8c);
        if (p.shade == 2) fxBlock(p.x - 3, p.y - 3, 10, 10, C565(0x50, 0x6e, 0x28));             // a small glow
        break;
      case LFX_BIRDS: {
        const uint16_t dark = C565(0x2c, 0x34, 0x4c);
        if (p.shade) { fxBlock(p.x, p.y, 4, 3, dark); fxBlock(p.x + 4, p.y + 3, 4, 3, dark); fxBlock(p.x + 8, p.y, 4, 3, dark); }
        else { fxBlock(p.x, p.y + 3, 4, 3, dark); fxBlock(p.x + 4, p.y, 4, 3, dark); fxBlock(p.x + 8, p.y + 3, 4, 3, dark); }
        continue;
      }
      default: break;
    }
    fxBlock(p.x, p.y, w, h, c);
  }
}

void render() {
  crumbDrop();   // so a crash can name the screen it happened on
  if (alarmRinging) { renderAlarm(); return; }
  if (gStandbyOn) { renderStandby(); return; }
  if (pet.awaitingStarter()) {  // first game: region, then starter
    if (!starterRegionDone) renderRegionPick(RPICK_FOR_START);
    else renderStarterSelect();
    return;
  }
  if (galleryOpen) {
    if (galleryPick) { renderRegionPick(RPICK_FOR_DEX); return; }
    renderGallery();
    return;
  }
  if (movePickOpen) {
    renderMovePick();
    return;
  }
  if (partyOpen) {
    if (boxOpen) {
      if (boxDetail) renderBoxDetail();
      else renderBox();
    } else if (partyDetail) renderPartyDetail();
    else renderParty();
    return;
  }
  if (tourOpen) { renderTournament(); return; }
  if (gameOpen) {
    renderGame();
    return;
  }
  if (sackOpen) {
    renderSack();
    return;
  }
  if (spdOpen) {
    renderSpeed();
    return;
  }
  if (fpOpen) {
    renderFunPack();
    return;
  }
  if (missionsOpen) {
    renderMissions();
    return;
  }
  if (walletOpen) {
    renderWallet();
    return;
  }
  if (scrubOpen) {
    renderScrub();
    return;
  }
  if (foodOpen) {
    renderFood();
    return;
  }
  if (bathOpen) {
    renderBathMenu();
    return;
  }
  if (sleepOpen) {
    renderSleepMenu();
    return;
  }
  if (hubOpen) {
    renderHub();
    return;
  }
  if (shopOpen && mirrorItem >= 0) {
    renderMirror();
    return;
  }
  if (shopOpen) {
    renderShop();
    return;
  }
  if (bagOpen) {
    renderBag();
    return;
  }
  if (trophyOpen) {
    renderTrophies();
    return;
  }
  if (choresOpen) { renderChores(); return; }
  if (piggyOpen) { renderPiggy(); return; }
  if (gymCardOpen) { renderGymCard(); return; }
  if (stepsOpen) { renderSteps(); return; }
  if (albumOpen) { renderAlbum(); return; }
  if (diaryOpen) { renderDiary(); return; }
  if (mailOpen) { renderMail(); return; }
  if (mapOpen) {
    renderMapMenu();
    return;
  }
  if (placeScene) {
    renderPlace();
    return;
  }
  if (arcadeView) {
    renderArcade();
    return;
  }
  if (fpMenuCat) {
    renderFunMenu();
    return;
  }
  if (trainOpen) {
    renderTrain();
    return;
  }
  if (kbOpen) {
    renderKeyboard();
    return;
  }
  if (clockOpen) {
    renderClock();
    return;
  }
  if (battleOpen) {
    btlLinkPoll();
    renderBattle();
    return;
  }
  if (pickOpen) {
    renderPick();
    return;
  }
  if (lanOpen) {
    renderLan();
    return;
  }
  if (gymOpen) {
    if (gymPick) renderRegionPick(RPICK_FOR_GYMS);
    else renderGyms();
    return;
  }
  if (playerOpen) {
    renderPlayer();
    return;
  }
  if (pet.hasLearnOffer() && !gDeskOn) {   // on the desk it waits for a touch
    gDarkBg = false;   // the lower panel, as below
    renderLearn();
    return;
  }
  if (cardOpen) {
    renderCard();
    return;
  }
  int h = sceneHour();
  gNight = h < 6 || h >= 20;   // by the clock only: a creature asleep at noon sleeps in daylight
  // drawScene covers the full 466x466: no fillScreen(BLACK) beforehand so
  // that an overlapping DMA flush never captures half-painted black (anti-flicker)
  if (pet.sceneryPick == SCENERY_ROOM && !pet.ceremony) drawRoom(gNight);
  else {
    // The region's landscape (SD) behind the companion, in the mood of the hour; the drawn scene when
    // there is none (an egg, a bought scenery, a card without the scenery pack).
    const uint16_t *land = nullptr;
    uint8_t landRegion = 0, landVariant = 0;
    gDarkBg = false;   // drawPainted() sets it for a dark picture
    gOnPainting = false;
    bool painted = false;
    if (gBiomeOverride < 0) {
      if (pet.sceneryPick >= SCENERY_PAINTED)
        painted = drawPainted(picOfPainted((uint8_t)(pet.sceneryPick - SCENERY_PAINTED)), millis());
      else if (pet.sceneryPick < 0 && ownPlaceShown())
        painted = drawPainted(HABITAT_OF[pet.speciesId], millis());   // where it lives
    }
    if (!painted && !pet.isEgg() && pet.sceneryPick < 0 && gBiomeOverride < 0) {
      const uint8_t rg = regionOfDex(pet.speciesId);
      if (rg < SCN_REGIONS) {
        landVariant = sceneryVariant(h, gNight);
        land = gScenery.get(rg, landVariant);
        landRegion = rg;
      }
    }
    // No place picture and no regional landscape: the drawn scenery, painted as a picture when the card has it.
    if (!painted && !land && gBiomeOverride < 0 && pet.sceneryPick < SCENERY_PAINTED)
      painted = drawBiomePicture(sceneBiome(), millis());
    gOnPainting = painted;
    if (!painted && gPainted.px) gPainted.unload();   // 434 KB of PSRAM back
    if (painted) {
      drawSkyWeather(millis());   // the picture is the full 466 rows: it runs behind the buttons now
    } else if (land) {
      gfx->draw16bitRGBBitmap(0, 0, (uint16_t *)land, SCN_OUT_W, SCN_OUT_H);
      groundBelowLand((const uint16_t *)land);
      if (powerFxAllowed(gPowerLevel)) drawLandscapeFx(landRegion, landVariant, millis(), weatherShown(millis()));   // it is alive (not while saving power)
      drawSkyWeather(millis());
    } else {
      drawScene(pet.sceneryPick >= SCENERY_XMAS_SQUARE ? BIOME_SNOW : pet.sceneryPick >= SCENERY_PAINTED ? BIOME_GRAVEYARD : sceneBiome(), millis(), gNight);
      drawSkyWeather(millis());
    }
  }
  backdropToGlass();   // watch: the backdrop covers the whole glass, not just the 466 design rows
  // Lights off: drawLightsOff() darkens rows 104..312, but the backdrop now runs above and below them (and, on the
  // watch, into both bands). Darken those parts here, before anything is drawn on them, so the sky and the ground
  // go dark with the rest and the header and the buttons stay bright.
  if (pet.sleeping && !pet.lightOn && !pet.isEgg() && !pet.ceremony) {
    if (uint16_t *fb = gfx->getFramebuffer()) {
#ifdef TP_WATCH_LAYOUT
      const int top = -18, bot = 466 + 18;
#else
      const int top = 0, bot = 466;
#endif
      for (int y = top; y < bot; y++) {
        if (y >= 104 && y < 312) continue;
        uint16_t *row = fb + (ptrdiff_t)y * 466;
        for (int x = 0; x < 466; x++) row[x] = ((row[x] >> 1) & 0x7BEF) | 0x0004;
      }
    }
  }

  if (pet.ceremony) {
    const DexEntry &d = DEX_TBL[pet.speciesId];
    const char *msg = (pet.ceremony == CER_FAREWELL) ? T(S_FAREWELL)
                      : (pet.ceremony == CER_RUNAWAY) ? T(S_RUNAWAY)
                                                      : T(S_GOODBYE);
    drawHeader(d.name, nameOnSky(d.accent), msg);
    drawCeremony();
    gfx->flush();
    return;
  }

  if (pet.isEgg()) {
    drawHeader(T(S_EGG_HDR), inkColor(), eggMsg());
    int s = 5, x = CX - 16 * s, y = PET_CY - 16 * s;
    drawMap(SPR_EGG, SPRITE_H, x, y, s, false);
    if (pet.eggCracks() >= 1)
      for (auto &c : CRACK1) gfx->fillRect(x + c[0] * s, y + c[1] * s, s, s, INK_K);
    if (pet.eggCracks() >= 2)
      for (auto &c : CRACK2) gfx->fillRect(x + c[0] * s, y + c[1] * s, s, s, INK_K);
    if (pet.eggRarity() >= R_RARO) {
      const char *rar = (pet.eggRarity() == R_LEGENDARIO) ? T(S_EGG_LEGEND) : T(S_EGG_RARE);
      uiText(UIF_SMALL, CX, 316 + 14, rar,
             pet.eggRarity() == R_LEGENDARIO ? UI_BAR_WARN : 0x4C98, 1);
    }
    char reg[24];
    snprintf(reg, sizeof(reg), T(S_POKEDEX_FMT), pet.registeredCount(), DEX_COUNT);
    gfx->fillRect(0, 312, 466, 154, gNight ? UI_BG_NIGHT : UI_BG_DAY);
    uiText(UIF_SMALL, CX, 344 + 14, reg, inkColor(), 1);

    // Which generation this egg comes from. It lives HERE rather than in the
    // settings screen because this is the only moment it does anything: the
    // species is decided when the egg appears, so choosing the region is
    // something you do to the egg in front of you.
    if (pet.eggBred) {
      nurFace(pet.nursery.eggA, CX - 150, PET_CY + 20, 1, false);
      nurFace(pet.nursery.eggB, CX + 150, PET_CY + 20, 1, false);
      uiTextFit(UIF_SMALL, CX, 404, T(S_EGG_BRED), inkColor(), 1, 260);
    } else drawEggRegion();
  } else {
    const DexEntry &d = DEX_TBL[pet.speciesId];
    char name[28];
    const char *base = pet.nick[0] ? pet.nick : d.name;
    snprintf(name, sizeof(name), T(S_NAME_FMT), pet.shiny ? "*" : "", base, pet.level());
    drawHeader(name, gNight || gDarkBg ? UI_INK_NIGHT : nameOnSky(d.accent), statusMsg());
    if (!gDeskOn) {   // the desk shows the pet and its place, nothing to press
      { WView v(WTOP_DY); drawStreakBadge(); }
      drawTopBar();
    }
    drawDecor();
    drawPet();
    drawEatFood();
    drawBath();
    drawBathDuck();
    drawShine();
    drawWeather();
    drawEvents();
    drawSeasonDecor();
    drawPoops();
    drawSweep();
    drawLightsOff();
    if (!gDeskOn) { WView v(WTOP_DY); const bool dk = gDarkBg; gDarkBg = false; drawStepPlate(); gDarkBg = dk; }   // a white plate: the day ink
#ifdef TP_WATCH_LAYOUT
    if (!gDeskOn && !pet.ceremony && !confirmUntil && !pet.awaitingStarter()) drawGymDial(inkColor());   // over the scenery, which hid it
#endif
    if (!gDeskOn) {
      WView v(WBOT_DY);   // the watch: buttons and arrow sit lower, in the bottom band
      drawButtons();
      drawUpHint();
    }
    drawCelebration();
    {
      WView v(WBOT_DY);
      if (pet.canRunawayNow()) drawRunawayButton();     // gloomy CTA: runaway (neglect)
      else if (pet.wantFarewellButton()) drawFarewellButton();  // golden CTA: farewell
    }
  }

  drawSickGerm();
  if (pet.sleeping) drawSnore();
  drawDream();
  drawTalk();
  drawWish();
  drawBirthday();

  // food picker
  if (feedMenuUntil) {
    if (timeUp(millis(), feedMenuUntil)) {
      feedMenuUntil = 0;
    } else {
      gfx->fillRoundRect(68, 288, 330, 64, 14, UI_WHITE);
      gfx->drawRoundRect(68, 288, 330, 64, 14, inkColor());
      drawMap(SPR_ICON_FOOD, 16, 77, 296, 3, false);
      drawMap(SPR_ICON_BERRY_B, 16, 143, 296, 3, false);
      drawMap(SPR_ICON_BERRY_G, 16, 209, 296, 3, false);
      drawMap(SPR_ICON_CANDY, 16, 275, 296, 3, false);
      drawMap(SPR_ICON_PILL, 16, 341, 296, 3, false);
    }
  }

  if (tripCallAsk && !pet.onTrip()) tripCallAsk = false;   // it came home meanwhile
  if (tripCallAsk) drawTripCallAsk();
  if (pet.tripTale) drawTripTale();

  // "release?" dialog (long press on the creature)
  if (confirmUntil) {
    if (timeUp(millis(), confirmUntil)) {
      confirmUntil = 0;
    } else {
      gfx->fillRoundRect(94, 168, 278, 152, 16, UI_WHITE);
      gfx->drawRoundRect(94, 168, 278, 152, 16, UI_INK);
      char q[28];
      snprintf(q, sizeof(q), T(S_RELEASE_FMT), DEX_TBL[pet.speciesId].name);
      uiTextFit(UIF_SMALL, CX, 196 + 14, q, UI_INK, 1, 258);
      gfx->fillRoundRect(118, 252, 100, 52, 12, UI_BAR_OK);
      uiTextFit(UIF_SMALL, 118 + 50, 270 + 14, T(S_YES), UI_WHITE, 1, 92);
      gfx->fillRoundRect(248, 252, 100, 52, 12, UI_BAR_BAD);
      uiTextFit(UIF_SMALL, 248 + 50, 270 + 14, T(S_NO), UI_WHITE, 1, 92);
    }
  }

  // decision dialog (evolve/keep, farewell/stay together)
  if (choiceKind) {
    if (timeUp(millis(), choiceUntil)) choiceKind = 0;
    else drawChoiceDialog();
  }

  // "<name> joined the party!" after a farewell or release
  if (partyBannerUntil) {
    if (timeUp(millis(), partyBannerUntil)) {
      partyBannerUntil = 0;
    } else {
      char b[40];
      snprintf(b, sizeof(b), T(S_PARTY_JOINED), partyBannerName);
      gfx->fillRoundRect(53, 176, 360, 74, 16, UI_BAR_OK);
      gfx->drawRoundRect(53, 176, 360, 74, 16, UI_INK);
      uiTextFit(UIF_SMALL, CX, 206 + 14, b, UI_WHITE, 1, 340);
    }
  }

  if (photoPending && uiCurrentScreen() == SCR_MAIN) {
    photoPending = false;
    if (albumSave(gfx->getFramebuffer())) { sfxPlay(SFX_TAP); fpShowToast(S_PHOTO_SAVED, UI_BAR_OK); }
  }
  drawFpToast();
  drawHatPad();
  if (menuOpen) drawMenu();

  gfx->flush();
}

// ---------- minigame: taps with the pokeball ----------

void startGame() {
  if (pet.isEgg() || pet.sleeping || pet.ceremony) return;
  gameOpen = true;
  gameOverUntil = 0;
  gameUntil = millis() + GAME_MS;
  gameScore = 0;
  gameMisses = 0;
  gameNewHi = false;
  hitTime = 0;
  gamePetX = 233;
  respawnBall();
}

void respawnBall() {
  ballX = 150 + random(166);
  ballY = 96;
  float sp = 1.6f + gameScore * 0.05f;  // livelier as you progress
  if (sp > 4.0f) sp = 4.0f;
  ballVX = random(2) ? sp : -sp;
  ballVY = 0;
}

// Leaving a minigame early banks what was actually earned rather than voiding
// it. Quitting used to forfeit everything, which mattered little when the ball
// game trained a stat you could grind back -- but it is now purely about
// happiness, and a pet that just played should be happier for it. The
// gameOver/over guards stop a swipe during the results screen paying twice.
void drawExitBtn() {
  gfx->fillCircle(CX, EXIT_BTN_Y, EXIT_BTN_R, UI_BAR_BAD);
  gfx->drawCircle(CX, EXIT_BTN_Y, EXIT_BTN_R, UI_WHITE);
  for (int t = -1; t <= 1; t++) {        // a thick X, 3 pixels wide
    gfx->drawLine(CX - 6 + t, EXIT_BTN_Y - 6, CX + 6 + t, EXIT_BTN_Y + 6, UI_WHITE);
    gfx->drawLine(CX - 6 + t, EXIT_BTN_Y + 6, CX + 6 + t, EXIT_BTN_Y - 6, UI_WHITE);
  }
}

void leaveGame() {
  if (!gameOverUntil) pet.playResult(gameScore);
  gameOpen = false;
}
void leaveSack() {
  if (!sackOverUntil) pet.trainStrength(sackHits);
  sackOpen = false;
}
void leaveSpeed() {
  if (!spdOverUntil) pet.trainSpeed(spdHits);
  spdOpen = false;
}

void gameTap(int16_t x, int16_t y) {
  if (gameOverUntil) return;
  // The ball is checked BEFORE the X. The ball bounces inside a circle of radius
  // 205 about the centre, so it reaches y=28 -- right where the X sits. Reaching
  // up to hit a high ball must count as a hit, never as leaving.
  float dx = ballX - x, dy = ballY - y;
  bool onBall = (dx * dx + dy * dy < 74 * 74);
  if (!onBall && exitHit(x, y)) {  // the X quits, keeping what was earned
    leaveGame();
    return;
  }
  if (onBall) {  // ball hit!
    gameScore++;
    sfxPlay(SFX_PLAY);
    // softer hit: moderate impulse that grows slowly with the score
    float lift = 6.6f + (gameScore > 16 ? 3.5f : gameScore * 0.22f);
    ballVY = -lift;
    ballVX += dx * 0.12f;
    if (ballVX > 6.5f) ballVX = 6.5f;
    if (ballVX < -6.5f) ballVX = -6.5f;
    hitX = ballX;
    hitY = ballY;
    hitTime = millis();
  }
}

void stepGame() {
  float grav = 0.40f + gameScore * 0.013f;  // falls a little faster each time
  if (grav > 0.80f) grav = 0.80f;
  ballVY += grav;
  ballX += ballVX;
  ballY += ballVY;
  // bounce off the circular wall
  float dx = ballX - CX, dy = ballY - CY;
  float d = sqrtf(dx * dx + dy * dy);
  if (d > 205) {
    float nx = dx / d, ny = dy / d;
    float dot = ballVX * nx + ballVY * ny;
    if (dot > 0) {
      ballVX = (ballVX - 2 * dot * nx) * 0.85f;
      ballVY = (ballVY - 2 * dot * ny) * 0.85f;
    }
    ballX = CX + nx * 205;
    ballY = CY + ny * 205;
  }
  // the clock, or three misses, whichever lands first
  if (gameUntil && timeUp(millis(), gameUntil) && !gameOverUntil) {
    gameNewHi = (gameScore > pet.gameHi);
    pet.playResult(gameScore);
    sfxPlay(gameNewHi && gameScore > 0 ? SFX_MEDAL : SFX_LEVEL);
    gameOverUntil = millis() + 4000;
    return;
  }
  if (ballY > 384) {  // to the ground
    if (++gameMisses >= 3) {
      gameNewHi = (gameScore > pet.gameHi);
      pet.playResult(gameScore);  // updates the record and gives happiness
      sfxPlay(gameNewHi && gameScore > 0 ? SFX_MEDAL : SFX_LEVEL);
      gameOverUntil = millis() + 4000;
    } else {
      respawnBall();
    }
  }
  // the creature follows it along the bottom
  float chase = (ballX - gamePetX) * 0.12f;
  if (chase > 7) chase = 7;
  if (chase < -7) chase = -7;
  gamePetX += chase;
}

// ---------- punching bag (trains strength) ----------

void startSack() {
  if (pet.isEgg() || pet.sleeping || pet.ceremony) return;
  sackOpen = true;
  sackUntil = millis() + 10000;
  sackOverUntil = 0;
  sackHits = 0;
  sackShake = 0;
  sackNewHi = false;
}

void sackTap() {
  if (timeUp(millis(), sackUntil)) return;  // time is already up
  sackHits++;
  sackShake = 16;  // shakes the bag
}

void drawGameScene();  // prototype (defined further below)

void renderSack() {
  uint32_t now = millis();
  drawGameScene();  // habitat background
  bool night = sceneHour() < 6 || sceneHour() >= 20;
  uint16_t ink = night ? UI_INK_NIGHT : UI_INK;

  // result screen
  if (sackOverUntil) {
    if (timeUp(now, sackOverUntil)) { sackOpen = false; return; }
    char b[20];
    snprintf(b, sizeof(b), T(S_HITS_FMT), sackHits);
    uiTextFit(UIF_BIG, CX, 178, b, ink, 1, 340);
    char g[18];
    snprintf(g, sizeof(g), T(S_STR_GAIN_FMT), sackGain);
    uiTextFit(UIF_BIG, CX, 231, g, UI_BAR_BAD, 1, 340);
    if (sackNewHi && sackHits > 0) {
      uiText(UIF_SMALL, CX, 270, T(S_NEW_RECORD), UI_BAR_WARN, 1);
    } else {
      char r[18];
      snprintf(r, sizeof(r), T(S_RECORD_FMT), pet.strHi);
      uiText(UIF_SMALL, CX, 270, r, ink, 1);
    }
    gfx->flush();
    return;
  }

  // the 10 s are over: apply the training
  if (timeUp(now, sackUntil)) {
    sackNewHi = (sackHits > pet.strHi);
    sackGain = pet.trainStrength(sackHits);
    sfxPlay(sackNewHi ? SFX_MEDAL : SFX_PLAY);
    sackOverUntil = now + 3500;
    gfx->flush();
    return;
  }

  // vigorous mashing
  sackShake *= 0.84f;
  int off = (int)(sackShake * sinf(now * 0.05f));
  int sx = CX + off, top = 86, sy = 150;
  gfx->fillRect(CX - 3, 56, 6, top - 56, ink);          // hook/rope
  gfx->fillRect(sx - 4, top - 30, 8, 34, ink);          // chain
  gfx->fillRoundRect(sx - 42, top, 84, 150, 26, C565(0xb5, 0x3a, 0x3a));  // bag
  gfx->fillRoundRect(sx - 42, top, 84, 22, 18, C565(0x7e, 0x28, 0x28));   // lid
  gfx->drawRoundRect(sx - 42, top, 84, 150, 26, ink);
  gfx->fillRect(sx - 42, top + 70, 84, 4, C565(0x7e, 0x28, 0x28));        // seam

  // hit counter
  char buf[8];
  snprintf(buf, sizeof(buf), "%u", sackHits);
  uiText(UIF_HUGE, CX, 310, buf, ink, 1);

  uiTextFit(UIF_SMALL, CX, 336, T(S_HIT_FAST), ink, 1, 330);

  // time bar
  uint32_t left = sackUntil - now;
  int bw = 280, fw = (int)((uint32_t)bw * left / 10000);
  gfx->fillRoundRect(CX - bw / 2, 350, bw, 16, 5, UI_TRACK_TEXT);
  if (fw > 2) gfx->fillRoundRect(CX - bw / 2, 350, fw, 16, 5, UI_BAR_OK);

  drawExitBtn();
  gfx->flush();
}

// minigame background: the creature's habitat (sky by hour + biome ground)
void drawGameScene() {
  int hh = sceneHour();
  bool night = hh < 6 || hh >= 20;
  uint16_t top, bot;
  if (night)       { top = C565(0x0c, 0x12, 0x24); bot = C565(0x1e, 0x26, 0x46); }
  else if (hh < 8) { top = C565(0xd1, 0x6a, 0x86); bot = C565(0xf3, 0xb8, 0x7c); }
  else if (hh < 18){ top = C565(0x8f, 0xc8, 0xea); bot = C565(0xdc, 0xee, 0xe6); }
  else             { top = C565(0xc7, 0x5a, 0x4a); bot = C565(0xf0, 0xae, 0x64); }
  int hor = 376;
  for (int y = 0; y < hor; y += 8)
    gfx->fillRect(0, y, 466, 8, lerp565(top, bot, y, hor));
  if (night)
    drawStars(millis(), top, bot, 225);
  uint8_t bio = sceneBiome();
  uint16_t soil = BIOME_SOIL[bio < BIOME_COUNT ? bio : 0];
  if (night) soil = lerp565(soil, C565(0x16, 0x1c, 0x30), 9, 16);
  gfx->fillRect(0, hor, 466, 466 - hor, soil);
}

void renderGame() {
  // no fillScreen(BLACK): drawGameScene covers the full 466x466. If the
  // DMA of the previous flush is still reading the buffer, it will see valid content (not black
  // half-painted), which was the flicker at 25 fps.
  bool night = sceneHour() < 6 || sceneHour() >= 20;
  uint16_t ink = night ? UI_INK_NIGHT : UI_INK;

  if (gameOverUntil) {
    drawGameScene();
    if (timeUp(millis(), gameOverUntil)) {
      gameOpen = false;
      return;
    }
    char buf[22];
    snprintf(buf, sizeof(buf), T(S_SCORE_FMT), gameScore);
    uiTextFit(UIF_BIG, CX, 188, buf, ink, 1, 340);
    if (gameNewHi && gameScore > 0) {
      uiText(UIF_SMALL, CX, 228, T(S_NEW_RECORD), UI_BAR_WARN, 1);
    } else {
      char rec[20];
      snprintf(rec, sizeof(rec), T(S_RECORD_FMT), pet.gameHi);
      uiText(UIF_SMALL, CX, 228, rec, ink, 1);
    }
    const char *msg = gameScore >= 10 ? T(S_GREAT_JOY) : T(S_PLUS_JOY);
    uiTextFit(UIF_SMALL, CX, 264, msg, ink, 1, 340);
    gfx->flush();
    return;
  }

  drawGameScene();
  stepGame();

  // score, record and lives
  char buf[8];
  snprintf(buf, sizeof(buf), "%u", gameScore);
  uiText(UIF_BIG, CX, 72, buf, ink, 1);
  char rec[12];
  snprintf(rec, sizeof(rec), T(S_REC_FMT), pet.gameHi);
  uiText(UIF_SMALL, CX, 90, rec, ink, 1);
  for (int i = 0; i < 3; i++) {
    if (i < 3 - gameMisses) gfx->fillCircle(180 + i * 28, 104, 6, UI_BAR_BAD);
    else gfx->drawCircle(180 + i * 28, 104, 6, UI_TRACK_TEXT);
  }
  drawExitBtn();
  // The clock, drawn like the bag's and the reaction test's so all three games
  // read the same way. Thin and near the rim: the middle belongs to the ball.
  if (!gameOverUntil) {
    uint32_t now2 = millis();
    uint32_t left = (timeOn(now2, gameUntil)) ? gameUntil - now2 : 0;
    int bw = 200, fw = (int)((uint32_t)bw * left / GAME_MS);
    gfx->fillRoundRect(CX - bw / 2, 124, bw, 10, 4, UI_TRACK_TEXT);
    if (fw > 2)
      gfx->fillRoundRect(CX - bw / 2, 124, fw, 10, 4,
                         left < 5000 ? UI_BAR_WARN : UI_BAR_OK);
  }

  if (pmd.loaded) {
    uint8_t act = (ballX > gamePetX + 4) ? PMD_WALKR : (ballX < gamePetX - 4) ? PMD_WALKL : PMD_IDLE;
    if (!pmd.has(act)) act = PMD_IDLE;
    drawPmdAct(act, (int)gamePetX, 394, millis(), true, false, 3);
  } else if (mon.loaded) {
    int s = (mon.h * 2 > 130) ? 1 : 2;
    int w = mon.w * s, h = mon.h * s;
    uint16_t fm = mon.frameMs ? mon.frameMs : 100;
    uint16_t fi = (millis() / fm) % mon.frames;
    const uint8_t *fr = mon.data + (uint32_t)fi * mon.w * mon.h;
    int px = (int)gamePetX - w / 2, py = 394 - h;
    for (int r = 0; r < mon.h; r++)
      for (int c = 0; c < mon.w; c++) {
        uint8_t idx = fr[r * mon.w + c];
        if (idx == 0xFF) continue;
        gfx->fillRect(px + c * s, py + r * s, s, s, mon.pal[idx]);
      }
  }

  // impact ring that expands and fades (soft hit feedback)
  uint32_t ht = millis() - hitTime;
  if (hitTime && ht < 260) {
    int rad = 22 + (int)(ht / 6);
    gfx->drawCircle((int)hitX, (int)hitY, rad, C565(0xff, 0xe7, 0x9f));
    gfx->drawCircle((int)hitX, (int)hitY, rad - 2, C565(0xff, 0xd9, 0x8a));
  }

  // the pokeball
  drawMap(SPR_ICON_PLAY, 16, (int)ballX - 24, (int)ballY - 24, 3, false);

  gfx->flush();
}

// ---------- creature card (vertical swipe) ----------

// one row of the card: label, bar, value and (if iv != IV_NONE) the individual
// value that sets that stat's ceiling
// (no default argument: Arduino's prototype generator drops them
// and calls that omit it would not compile)
#define IV_NONE 0xFF
void drawCardStat(int y, const char *label, uint16_t val, uint16_t maxBar,
                  uint16_t color, uint8_t iv) {
  uiTextFit(UIF_SMALL, 70, y + 14, label, UI_INK, 0, 56);
  // The bar used to start at 112, which leaves 42px for a label drawn at size 2
  // -- three characters. BOND (EN), LIEN (FR) and LACO (PT) are four, so the
  // label ran under the bar. 132 fits five, with the bar narrowed to keep the
  // number clear of it.
  int bw = 130;
  int fw = (int)val * bw / maxBar;
  if (fw > bw) fw = bw;
  gfx->fillRoundRect(132, y + 2, bw, 11, 3, UI_TRACK_TEXT);
  if (fw > 2) gfx->fillRoundRect(132, y + 2, fw, 11, 3, color);
  char num[8];
  snprintf(num, sizeof(num), "%u", val);
  uiText(UIF_SMALL, 272, y + 14, num, UI_INK, 0);
  if (iv != IV_NONE) {
    char b[10];
    snprintf(b, sizeof(b), T(S_IV_FMT), iv);
    // a perfect IV is highlighted: it is the stroke of luck the player is after
    uiText(UIF_SMALL, 344, y + 14, b, iv >= 31 ? UI_BAR_WARN : UI_TRACK_TEXT, 0);
  }
}

// ---------- on-screen time setting (swipe down) ----------
// The user sets their LOCAL time by eye; the firmware uses it as is, so
// there is no time zone to manage. Preserves the day (does not break streak/age).

void openClock() {
  uint32_t e = rtcEpoch();
  if (!e) e = pet.lastSeenEpoch;
  clockH = (e / 3600) % 24;
  clockM = (e / 60) % 60;
  Pet::civilDate(e / 86400, clockY, clockMo, clockD);
  if (clockY < DATE_YEAR_MIN) { clockY = 2026; clockMo = 1; clockD = 1; }   // a clock that never knew the date
  clockDateMode = false;
  clockDateEdited = false;
  settingsPage = gClassMode ? SET_CLASS : SET_TIME;   // in class mode that page is the only one
  classPad = 0;
  clockOpen = true;
}

void applyClock() {
  uint32_t base = rtcEpoch();
  if (!base) base = pet.lastSeenEpoch;
  const uint32_t day = clockDateEdited ? daysFromCivil(clockY, clockMo, clockD) : base / 86400;
  uint32_t e = day * 86400 + (uint32_t)clockH * 3600 + (uint32_t)clockM * 60;
  rtcSetEpoch(e);
  if (clockDateEdited) pet.setDate(e);
  else pet.setClock(e);
  clockOpen = false;
}

// the narrower - and + of the date: three pairs have to fit across the round screen
#define DATE_BTN_W 52
static const int DATE_BTN_X[6] = { 64, 120, 180, 236, 296, 352 };   // day -+, month -+, year -+
static void drawDateBtn(int x, const char *l) {
  gfx->fillRoundRect(x, 190, DATE_BTN_W, 58, 12, UI_WHITE);
  gfx->drawRoundRect(x, 190, DATE_BTN_W, 58, 12, UI_INK);
  uiText(UIF_BIG, x + DATE_BTN_W / 2, 190 + 42, l, UI_INK, 1);
}
// the three pills under the clock: 12/24 h, C/F, the date
static void drawTimePill(int x, const char *l, bool on) {
  gfx->fillRoundRect(x, 284, 92, 32, 16, on ? UI_BAR_OK : UI_WHITE);
  gfx->drawRoundRect(x, 284, 92, 32, 16, UI_INK);
  uiText(UIF_SMALL, x + 46, uiMidY(UIF_SMALL, 284, 32), l, on ? UI_BG_DAY : UI_INK, 1);
}

void drawClockBtn(int x, int y, const char *l) {
  gfx->fillRoundRect(x, y, 58, 58, 12, UI_WHITE);
  gfx->drawRoundRect(x, y, 58, 58, 12, UI_INK);
  uiText(UIF_BIG, x + 29, y + 42, l, UI_INK, 1);
}

// ---------- settings: four pages, swiped left/right ----------
// TIME / VOLUME / LANGUAGE / ABOUT. Only the time page has anything to
// confirm (OK applies the clock); sound and language take effect as soon as
// they are tapped, so the other pages' OK/cancel simply close the screen.

#define SET_OK_X 133
#define SET_OK_Y 358
#define SET_OK_W 200
#define SET_OK_H 48
#define SET_DOTS_Y 330

// volume page geometry
#define SND_SW_X 84              // sound master switch, left of centre
#define SND_SW_Y 130
#define SND_SW_W 140
#define SND_SW_H 52
#define SND_TEST_X 242           // TEST: beep at the chosen level, right of it
#define VOL_ROW_Y 214
#define VOLS_MINUS_X 36          // volume row: buttons pushed out, bar longer
#define VOLS_PLUS_X 370
#define VOLS_BAR_X 110
#define VOLS_BAR_W 246
#define VOLS_BAR_H 24
#define VOL_STEP 1
#define VOL_MINUS_X 96
#define VOL_PLUS_X 310
#define VOL_BTN_W 60
#define VOL_BTN_H 60
#define VOL_BAR_X 176
#define VOL_BAR_W 114
#define BRI_ROW_Y 214

// language page: a 2-column grid, one pill per language
#define LANG_GRID_X 68
#define LANG_GRID_Y 92
#define LANG_CELL_W 160
#define LANG_CELL_H 48
#define LANG_CELL_GAP 8
// the language's own name, which is never translated; ASCII except zh/ko,
// whose glyphs come from cjkfont.h
static const char *const LANG_NAMES[LANG_COUNT] = {
  "Espanol", "English", "Francais", "Deutsch", "Italiano", "Portugues",
  "中文", "한국어" };
// The order the pills are SHOWN in. The Lang enum is what NVS stores, so it
// must never be reordered; this table is the only place the display order lives.
static const Lang LANG_ORDER[LANG_COUNT] = {
  LANG_EN, LANG_ZH, LANG_ES, LANG_KO, LANG_FR, LANG_DE, LANG_IT, LANG_PT };

static void langCell(int i, int &x, int &y) {
  x = LANG_GRID_X + (i % 2) * (LANG_CELL_W + LANG_CELL_GAP);
  y = LANG_GRID_Y + (i / 2) * (LANG_CELL_H + LANG_CELL_GAP);
}

static void settingsTitle(const char *s) {
  uiTextFit(UIF_BIG, CX, 65, s, UI_INK, 1, 300);
}

// One slider for volume (0..100) and brightness (1..10). The knob centre runs
// inside the track, so the whole circle stays within the bar at both ends, and
// sliderValue() is the exact inverse of sliderKnobX().
static int sliderKnobX(int v, int lo, int hi) {
  return VOLS_BAR_X + VOLS_BAR_H / 2 + (VOLS_BAR_W - VOLS_BAR_H) * (v - lo) / (hi - lo);
}
static int sliderValue(int x, int lo, int hi) {
  int span = VOLS_BAR_W - VOLS_BAR_H;
  int t = x - VOLS_BAR_X - VOLS_BAR_H / 2;
  if (t < 0) t = 0;
  if (t > span) t = span;
  return lo + (t * (hi - lo) + span / 2) / span;
}
static void drawSlider(int v, int lo, int hi) {
  int by = VOL_ROW_Y + 28;
  int kx = sliderKnobX(v, lo, hi);
  gfx->fillRoundRect(VOLS_BAR_X, by, VOLS_BAR_W, VOLS_BAR_H, 12, UI_TRACK_TEXT);
  gfx->fillRoundRect(VOLS_BAR_X, by, kx - VOLS_BAR_X, VOLS_BAR_H, 12, UI_BAR_OK);
  gfx->fillCircle(kx, by + VOLS_BAR_H / 2, VOLS_BAR_H / 2, UI_WHITE);   // the knob
  gfx->drawCircle(kx, by + VOLS_BAR_H / 2, VOLS_BAR_H / 2, UI_INK);
}

// ---------- the standby clock (plugged in and untouched, see standby.h) ----------

// block text: digits and ':' in b-pixel blocks, x = left edge, y = top edge
static void standbyBigText(const char *t, int x, int y, int b, uint16_t col) {
  for (; *t; t++) {
    if (*t == ':') {
      gfx->fillRect(x, y + 2 * b, b, b, col);
      gfx->fillRect(x, y + 4 * b, b, b, col);
      x += 2 * b;
    } else if (*t >= '0' && *t <= '9') {
      const uint8_t *g = STANDBY_DIGIT[*t - '0'];
      for (int r = 0; r < 7; r++)
        for (int c = 0; c < 5; c++)
          if (g[r] & (0x10 >> c)) gfx->fillRect(x + c * b, y + r * b, b, b, col);
      x += 6 * b;
    }
  }
}

// a small weather icon centred on (cx, cy), about 36 px wide, drawn with primitives
static void standbyWxIcon(uint8_t kind, int cx, int cy, uint16_t col) {
  auto cloud = [&](int ox, int oy) {
    gfx->fillCircle(cx - 9 + ox, cy + 2 + oy, 7, col);
    gfx->fillCircle(cx + 2 + ox, cy - 4 + oy, 9, col);
    gfx->fillCircle(cx + 11 + ox, cy + 3 + oy, 6, col);
    gfx->fillRect(cx - 9 + ox, cy + 2 + oy, 21, 8, col);
  };
  switch (kind) {
    case WX_CLEAR:
      gfx->fillCircle(cx, cy, 8, C565(0xff, 0xd9, 0x4a));
      for (int i = 0; i < 8; i++) {
        float a = i * 0.785398f;
        gfx->drawLine(cx + (int)(cosf(a) * 12), cy + (int)(sinf(a) * 12), cx + (int)(cosf(a) * 17), cy + (int)(sinf(a) * 17), C565(0xff, 0xd9, 0x4a));
      }
      break;
    case WX_FOG:
      for (int i = 0; i < 4; i++) gfx->fillRect(cx - 16 + (i & 1) * 4, cy - 10 + i * 7, 28, 3, col);
      break;
    case WX_RAIN:
      cloud(0, -4);
      for (int i = 0; i < 3; i++) gfx->drawLine(cx - 10 + i * 10, cy + 10, cx - 13 + i * 10, cy + 17, C565(0x6a, 0xb4, 0xff));
      break;
    case WX_SNOW:
    case WX_SNOW_NY:
      cloud(0, -4);
      for (int i = 0; i < 3; i++) gfx->fillCircle(cx - 10 + i * 10, cy + 14, 2, C565(0xff, 0xff, 0xff));
      break;
    case WX_STORM:
      cloud(0, -4);
      gfx->fillTriangle(cx + 2, cy + 6, cx - 5, cy + 15, cx, cy + 15, C565(0xff, 0xd9, 0x4a));
      gfx->fillTriangle(cx - 2, cy + 13, cx + 5, cy + 13, cx - 3, cy + 21, C565(0xff, 0xd9, 0x4a));
      break;
    default:   // cloudy
      cloud(0, 0);
      break;
  }
}

void renderStandby() {
  uint32_t now = millis();
  gfx->fillScreen(RGB565_BLACK);
  const uint16_t white = C565(0xf2, 0xf4, 0xf8), dim = C565(0x8a, 0x92, 0xa4);
  const uint32_t e = pet.lastSeenEpoch;          // the local time, in seconds
  int dx = 0, dy = 0;
  standbyShift(e / 60, dx, dy);

  if (e) {
    const int mins = (int)((e / 60) % 1440), hour = mins / 60, minute = mins % 60;
    // the date: weekday and day/month, numbers only so every language reads it
    int yy, mm, dd;
    Pet::civilDate((uint32_t)(e / 86400), yy, mm, dd);
    char dl[24];
    snprintf(dl, sizeof(dl), "%s  %02d/%02d", T((StrId)(S_WD_SUN + weekdayOf((uint32_t)(e / 86400)))), dd, mm);
    uiTextFit(UIF_MID, CX + dx, 112 + dy, dl, dim, 1, 300);

    // the time, in big blocks (centred as a group with AM/PM)
    char tt[8]; bool pm = false;
    standbyTimeText(tt, sizeof(tt), hour, minute, gClock24 != 0, &pm);
    const int b = 9;
    const int tw = standbyTextBlocks(tt) * b;
    const int apw = gClock24 ? 0 : uiTextWidth(UIF_BIG, pm ? "PM" : "AM") + 12;
    const int x0 = CX - (tw + apw) / 2 + dx;
    standbyBigText(tt, x0, 134 + dy, b, white);
    if (!gClock24) uiText(UIF_BIG, x0 + tw + 12, 134 + 7 * b + dy, pm ? "PM" : "AM", dim, 0);
  }

  // the weather outside, when the Wi-Fi sync has fetched it
  const uint8_t wx = weatherShown(now);
  if (wx != WX_NONE) {
    char tc[8];
    snprintf(tc, sizeof(tc), gTempF ? "%dF" : "%dC", tempInUnit(weatherLast().tempC, gTempF != 0));
    const int tw = uiTextWidth(UIF_BIG, tc);
    const int x0 = CX - (40 + tw) / 2 + dx;
    standbyWxIcon(wx, x0 + 18, 244 + dy, dim);
    uiText(UIF_BIG, x0 + 40, 254 + dy, tc, white, 0);
  }

  // the companion, small, at the bottom
  if (pmd.loaded && !pet.atWork()) {
    uint8_t act = (pet.mood() == MOOD_SLEEPING && pmd.has(PMD_SLEEP)) ? PMD_SLEEP : PMD_IDLE;
    drawPmdActZ(pmd, act, CX + dx, 404 + dy, now, true, false, 5, 130, 150);
  }
  gfx->flush();
}

void renderClock() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);

  if (settingsPage == SET_TIME) {
    settingsTitle(T(S_SET_TIME));
    if (clockDateMode) {
      // day / month / year, each over its own - and +
      char p[3][8];
      snprintf(p[0], sizeof(p[0]), "%02d", clockD);
      snprintf(p[1], sizeof(p[1]), "%02d", clockMo);
      snprintf(p[2], sizeof(p[2]), "%d", clockY);
      for (int i = 0; i < 3; i++) uiText(UIF_BIG, 118 + i * 116, 160, p[i], UI_INK, 1);
      uiText(UIF_BIG, 176, 160, "/", UI_TRACK_TEXT, 1);
      uiText(UIF_BIG, 292, 160, "/", UI_TRACK_TEXT, 1);
      for (int i = 0; i < 6; i++) drawDateBtn(DATE_BTN_X[i], (i & 1) ? "+" : "-");
    } else {
      char t[8];
      // 12-hour display; clockH stays 0..23 underneath so the +/- buttons and
      // the stored epoch are unchanged
      if (gClock24) {                       // 24-hour: 13:05, no AM/PM
        snprintf(t, sizeof(t), "%02d:%02d", clockH, clockM);
        uiText(UIF_HUGE, CX, 160, t, UI_INK, 1);
      } else {
        snprintf(t, sizeof(t), "%02d:%02d", clockH % 12 == 0 ? 12 : clockH % 12, clockM);
        // time block (digits + AM/PM) centred as a whole
        const char *ap = clockH < 12 ? "AM" : "PM";
        int tw = uiTextWidth(UIF_HUGE, t), aw = uiTextWidth(UIF_BIG, ap);
        int x0 = CX - (tw + 10 + aw) / 2;
        uiText(UIF_HUGE, x0, 160, t, UI_INK, 0);
        uiText(UIF_BIG, x0 + tw + 10, 160, ap, UI_INK, 0);
      }

      drawClockBtn(104, 190, "-");  // hora -
      drawClockBtn(170, 190, "+");  // hora +
      drawClockBtn(252, 190, "-");  // min -
      drawClockBtn(318, 190, "+");  // min +
      uiTextFit(UIF_SMALL, 166, 270, T(S_HOUR), UI_TRACK_TEXT, 1, 120);
      uiTextFit(UIF_SMALL, 314, 270, T(S_MIN), UI_TRACK_TEXT, 1, 120);
    }
    // 12 h / 24 h, the temperature unit, and the date (which switches the page to it and back)
    char dm[8];
    snprintf(dm, sizeof(dm), "%02d/%02d", clockD, clockMo);
    drawTimePill(CX - 144, gClock24 ? "24 h" : "12 h", gClock24 != 0);
    drawTimePill(CX - 46, gTempF ? "F" : "C", gTempF != 0);
    drawTimePill(CX + 52, dm, clockDateMode);
  } else if (settingsPage == SET_VOLUME) {
    settingsTitle(T(S_SET_VOLUME));
    // the switch is the master; the level below is how loud it is when on,
    // and 0 is silent without turning the system off
    bool snd = audioEnabled();
    const char *sl = snd ? T(S_SND_ON) : T(S_SND_OFF);
    gfx->fillRoundRect(SND_SW_X, SND_SW_Y, SND_SW_W, SND_SW_H, 12, snd ? UI_BAR_OK : UI_WHITE);
    gfx->drawRoundRect(SND_SW_X, SND_SW_Y, SND_SW_W, SND_SW_H, 12, UI_INK);
    uiTextFit(UIF_MID, SND_SW_X + SND_SW_W / 2, uiMidY(UIF_MID, SND_SW_Y, SND_SW_H), sl, snd ? UI_BG_DAY : UI_INK, 1, SND_SW_W - 12);

    // TEST needs the sound on; at volume 0 it is allowed and simply silent
    gfx->fillRoundRect(SND_TEST_X, SND_SW_Y, SND_SW_W, SND_SW_H, 12, snd ? UI_WHITE : UI_TRACK_TEXT);
    gfx->drawRoundRect(SND_TEST_X, SND_SW_Y, SND_SW_W, SND_SW_H, 12, UI_INK);
    uiTextFit(UIF_MID, SND_TEST_X + SND_SW_W / 2, uiMidY(UIF_MID, SND_SW_Y, SND_SW_H), T(S_TEST), snd ? UI_INK : 0x8410, 1, SND_SW_W - 12);

    uint8_t v = audioVolume();
    for (int i = 0; i < 2; i++) {
      int bx = i ? VOLS_PLUS_X : VOLS_MINUS_X;
      bool live = i ? (v < 100) : (v > 0);
      gfx->fillRoundRect(bx, VOL_ROW_Y, VOL_BTN_W, VOL_BTN_H, 12, live ? UI_WHITE : UI_TRACK_TEXT);
      gfx->drawRoundRect(bx, VOL_ROW_Y, VOL_BTN_W, VOL_BTN_H, 12, UI_INK);
      uiText(UIF_BIG, bx + VOL_BTN_W / 2, VOL_ROW_Y + 44, i ? "+" : "-", live ? UI_INK : 0x8410, 1);
    }
    char vl[16];
    snprintf(vl, sizeof(vl), T(S_VOL_FMT), v);
    uiTextFit(UIF_SMALL, VOLS_BAR_X + VOLS_BAR_W / 2, VOL_ROW_Y + 20, vl, v ? UI_INK : UI_TRACK_TEXT, 1, VOLS_BAR_W);
    drawSlider(v, 0, 100);
    // quiet when idle: ON = nothing beeps by itself (hunger warnings and the like) unless it was touched a minute ago
    gfx->fillRoundRect(CX - 110, 286, 220, 30, 15, gIdleQuiet ? UI_BAR_OK : UI_WHITE);
    gfx->drawRoundRect(CX - 110, 286, 220, 30, 15, UI_INK);
    char iql[48]; snprintf(iql, sizeof(iql), "%s: %s", T(S_IDLE_QUIET), T(gIdleQuiet ? S_SND_ON : S_SND_OFF));
    uiTextFit(UIF_SMALL, CX, uiMidY(UIF_SMALL, 286, 30), iql, gIdleQuiet ? UI_BG_DAY : UI_INK, 1, 206);
  } else if (settingsPage == SET_BRIGHT) {
    settingsTitle(T(S_SET_BRIGHT));
    for (int i = 0; i < 2; i++) {
      int bx = i ? VOLS_PLUS_X : VOLS_MINUS_X;
      bool live = i ? (gBright < 10) : (gBright > 1);
      gfx->fillRoundRect(bx, BRI_ROW_Y, VOL_BTN_W, VOL_BTN_H, 12, live ? UI_WHITE : UI_TRACK_TEXT);
      gfx->drawRoundRect(bx, BRI_ROW_Y, VOL_BTN_W, VOL_BTN_H, 12, UI_INK);
      uiText(UIF_BIG, bx + VOL_BTN_W / 2, BRI_ROW_Y + 44, i ? "+" : "-", live ? UI_INK : 0x8410, 1);
    }
    char bl[8];
    snprintf(bl, sizeof(bl), "%u/10", gBright);
    uiText(UIF_BIG, CX, 158, bl, UI_INK, 1);
    drawSlider(gBright, 1, 10);
    // tap to wake: ON = a touch wakes the screen, OFF = only the PWR button does
    gfx->fillRoundRect(CX - 95, 286, 190, 30, 15, gTapWake ? UI_BAR_OK : UI_WHITE);
    gfx->drawRoundRect(CX - 95, 286, 190, 30, 15, UI_INK);
    char twl[40]; snprintf(twl, sizeof(twl), "%s: %s", T(S_TAP_WAKE), T(gTapWake ? S_SND_ON : S_SND_OFF));
    uiTextFit(UIF_SMALL, CX, uiMidY(UIF_SMALL, 286, 30), twl, gTapWake ? UI_BG_DAY : UI_INK, 1, 176);
  } else if (settingsPage == SET_LANG) {
    settingsTitle(T(S_SET_LANG));
    const char *ln[LANG_COUNT]; int lwid[LANG_COUNT];
    for (int i = 0; i < LANG_COUNT; i++) { ln[i] = LANG_NAMES[LANG_ORDER[i]]; lwid[i] = LANG_CELL_W - 12; }
    const UiFont &langFont = uiFitAll(UIF_SMALL, ln, lwid, LANG_COUNT);   // every language name at one size
    for (int i = 0; i < LANG_COUNT; i++) {
      int x, y;
      langCell(i, x, y);
      Lang lg = LANG_ORDER[i];
      bool on = (lg == gLang);
      gfx->fillRoundRect(x, y, LANG_CELL_W, LANG_CELL_H, 12, on ? UI_BAR_OK : UI_WHITE);
      gfx->drawRoundRect(x, y, LANG_CELL_W, LANG_CELL_H, 12, UI_INK);
      uiText(langFont, x + LANG_CELL_W / 2, y + LANG_CELL_H / 2 + 7, LANG_NAMES[lg], on ? UI_BG_DAY : UI_INK, 1);
    }
  } else if (settingsPage == SET_ALARM) {
    renderAlarmPage();
  } else if (settingsPage == SET_PARENT) {
    renderParentPage();
  } else if (settingsPage == SET_CARE) {
    renderCarePage();
  } else if (settingsPage == SET_MODE) {
    renderModePage();
  } else if (settingsPage == SET_REGIONS) {
    renderRegionsPage();
  } else if (settingsPage == SET_DESK) {
    renderDeskPage();
  } else if (settingsPage == SET_CLASS) {
    renderClassPage();
#if defined(TP_BOARD_206) || defined(TP_LAYOUT_206)
  } else if (settingsPage == SET_CHARGE) {
    renderChargePage();
#endif
  } else if (settingsPage == SET_WALK) {
    renderWalkPage();
  } else {
    settingsTitle(T(S_ABOUT));
    drawLogo(196);
    if (pet.ownerName[0]) {
      char own[24];
      snprintf(own, sizeof(own), "%s's", pet.ownerName);
      // just above the logo
      uiTextFit(UIF_BIG, CX, 196 - LOGO_H / 2 - 24 - 10 + 21, own, UI_INK, 1, 300);
    }
    char ver[24];   // 16 cut "funpack.21" to "funpack.2"
    snprintf(ver, sizeof(ver), "v%s", FW_VERSION);
    uiText(UIF_BIG, CX, 262, ver, UI_INK, 1);
    char wl[64];
    uint8_t ws = wifiState();
    if (ws == WIFI_ST_NONE) snprintf(wl, sizeof(wl), "%s", T(S_WIFI_NONE));
    else if (ws == WIFI_ST_BUSY) snprintf(wl, sizeof(wl), "%s", T(S_WIFI_BUSY));
    else if (ws == WIFI_ST_FAIL) snprintf(wl, sizeof(wl), "%s", T(S_WIFI_FAIL));
    else if (wifiLastSync()) snprintf(wl, sizeof(wl), "%s %02u:%02u", T(S_WIFI_OK), (unsigned)(wifiLastSync() / 3600 % 24), (unsigned)(wifiLastSync() / 60 % 60));
    else snprintf(wl, sizeof(wl), "Wi-Fi: %s", wifiNetwork());
    if (timeOn(millis(), aboutSecretUntil)) uiTextFit(UIF_TINY, CX, 284, T(S_SECRET_FOUND), UI_BAR_OK, 1, 320);
    else uiTextFit(UIF_TINY, CX, 284, wl, UI_TRACK_TEXT, 1, 320);
    bool ny = weatherNySnow();                     // the snow-from-New-York switch
    gfx->fillRoundRect(CX - 130, 294, 260, 28, 14, ny ? lerp565(UI_BAR_OK, UI_WHITE, 4, 8) : UI_WHITE);
    gfx->drawRoundRect(CX - 130, 294, 260, 28, 14, UI_INK);
    uiTextFit(UIF_TINY, CX, uiMidY(UIF_TINY, 294, 28), T(ny ? S_NY_SNOW_ON : S_NY_SNOW_OFF), UI_INK, 1, 240);
  }

  // page dots, like the player card's
  for (uint8_t i = 0; i < SET_PAGES; i++) {
    if (gClassMode || classPad) break;
    int dx = CX - (SET_PAGES - 1) * 13 + i * 26;
    if (i == settingsPage) gfx->fillCircle(dx, SET_DOTS_Y, 5, UI_INK);
    else gfx->drawCircle(dx, SET_DOTS_Y, 4, UI_INK);
  }

  gfx->fillRoundRect(SET_OK_X, SET_OK_Y, SET_OK_W, SET_OK_H, 14, UI_BAR_OK);
  uiText(UIF_BIG, CX, SET_OK_Y + 34, "OK", UI_BG_DAY, 1);

  uiTextFit(UIF_SMALL, CX, 434, T(S_CLOCK_CANCEL), UI_TRACK_TEXT, 1, 220);
  gfx->flush();
}

// The volume bar is a slider: touching it sets the level from x, and dragging
// follows the finger. handleTouch keeps a gesture that began on it away from the
// swipe/tap resolver, or a horizontal drag would page the settings screen.
bool clockSliderHit(int16_t x, int16_t y) {
  return clockOpen && (settingsPage == SET_VOLUME || settingsPage == SET_BRIGHT) &&
         y >= VOL_ROW_Y + 20 && y < VOL_ROW_Y + VOL_BTN_H &&
         x >= VOLS_BAR_X - 16 && x <= VOLS_BAR_X + VOLS_BAR_W + 16;
}

void saveBright() {
  Preferences bp;
  bp.begin("tamapoke", false);
  bp.putUChar("bri", gBright);
  bp.end();
}

void saveScreenOffSaver() {
  Preferences bp;
  bp.begin("tamapoke", false);
  bp.putUChar("sos", gScreenOffSaver);
  bp.putUChar("bsm", gSaverMode);
  bp.putUChar("sto", gScreenTimeout);
  bp.putUChar("sbc", gStandbyClock);
  bp.putUChar("dsk", gDesk ? 1 : 0);
  bp.putUChar("trn", gTurn);
  bp.putUChar("chg", gChargeSet);
  bp.putUChar("iqt", gIdleQuiet);
  bp.end();
}

void saveTapWake() {
  Preferences bp;
  bp.begin("tamapoke", false);
  bp.putUChar("twk", gTapWake);
  bp.end();
}

void saveClock24() {
  Preferences bp;
  bp.begin("tamapoke", false);
  bp.putUChar("h24", gClock24);
  bp.end();
}

void saveTempUnit() {
  Preferences bp;
  bp.begin("tamapoke", false);
  bp.putUChar("tmf", gTempF);
  bp.end();
}

void clockSliderSet(int16_t x) {
  if (settingsPage == SET_BRIGHT) gBright = (uint8_t)sliderValue(x, 1, 10);   // applied live
  else audioSetVolume((uint8_t)sliderValue(x, 0, 100));
}

void clockSliderEnd() {   // NVS is written once, on release
  if (settingsPage == SET_BRIGHT) saveBright();
  else audioSaveVolume();
}

void clockTap(int16_t x, int16_t y) {
  // OK is on every page; only the time page has something to apply
  if (y >= SET_OK_Y && y <= SET_OK_Y + SET_OK_H && x >= SET_OK_X && x <= SET_OK_X + SET_OK_W) {
    if (settingsPage == SET_TIME) applyClock();
    else if (classPad) classPadOk();
    else clockOpen = false;
    return;
  }
  if (settingsPage == SET_TIME) {
    if (y >= 190 && y <= 248 && clockDateMode) {
      for (int i = 0; i < 6; i++) {
        if (x < DATE_BTN_X[i] || x >= DATE_BTN_X[i] + DATE_BTN_W) continue;
        dateStep(clockY, clockMo, clockD, i / 2, (i & 1) ? 1 : -1);
        clockDateEdited = true;
        sfxPlay(SFX_TAP);
      }
    } else if (y >= 190 && y <= 248) {  // fila de botones +/-
      if (x >= 104 && x < 162) clockH = (clockH + 23) % 24;
      else if (x >= 170 && x < 228) clockH = (clockH + 1) % 24;
      else if (x >= 252 && x < 310) clockM = (clockM + 59) % 60;
      else if (x >= 318 && x < 376) clockM = (clockM + 1) % 60;
    }
    if (y >= 278 && y <= 322) {                       // the three pills
      if (x >= CX - 150 && x < CX - 49) {             // 12 h / 24 h
        gClock24 = gClock24 ? 0 : 1;
        saveClock24();
        sfxPlay(SFX_TAP);
      } else if (x >= CX - 49 && x < CX + 49) {       // C / F
        gTempF = gTempF ? 0 : 1;
        saveTempUnit();
        sfxPlay(SFX_TAP);
      } else if (x >= CX + 49 && x <= CX + 150) {     // the date
        clockDateMode = !clockDateMode;
        sfxPlay(SFX_TAP);
      }
    }
  } else if (settingsPage == SET_VOLUME) {
    if (y >= 280 && y <= 322 && x >= CX - 115 && x <= CX + 115) {   // the quiet-when-idle pill
      gIdleQuiet = gIdleQuiet ? 0 : 1;
      saveScreenOffSaver();
      sfxPlay(SFX_TAP);
      return;
    }
    if (y >= SND_SW_Y && y < SND_SW_Y + SND_SW_H && x >= SND_SW_X && x < SND_SW_X + SND_SW_W) {
      audioSetEnabled(!audioEnabled());
      if (audioEnabled()) sfxPlay(SFX_TAP);    // confirma al encender
    } else if (y >= SND_SW_Y && y < SND_SW_Y + SND_SW_H && x >= SND_TEST_X && x < SND_TEST_X + SND_SW_W) {
      if (audioEnabled()) sfxPlay(SFX_HATCH);  // the same cue as the serial BEEP
    } else if (y >= VOL_ROW_Y && y < VOL_ROW_Y + VOL_BTN_H) {
      int nv = audioVolume();
      if (x >= VOLS_MINUS_X && x < VOLS_MINUS_X + VOL_BTN_W) nv -= VOL_STEP;
      else if (x >= VOLS_PLUS_X && x < VOLS_PLUS_X + VOL_BTN_W) nv += VOL_STEP;
      else return;
      if (nv < 0) nv = 0;
      if (nv > 100) nv = 100;
      audioSetVolume((uint8_t)nv);
      audioSaveVolume();
      sfxPlay(SFX_TAP);                        // so the new level is audible
    }
  } else if (settingsPage == SET_BRIGHT) {
    if (y >= 280 && y <= 322 && x >= CX - 100 && x <= CX + 100) {   // the tap-to-wake pill
      gTapWake = gTapWake ? 0 : 1;
      saveTapWake();
      sfxPlay(SFX_TAP);
    }
    if (y >= BRI_ROW_Y && y < BRI_ROW_Y + VOL_BTN_H) {
      int nb = gBright;
      if (x >= VOLS_MINUS_X && x < VOLS_MINUS_X + VOL_BTN_W) nb--;
      else if (x >= VOLS_PLUS_X && x < VOLS_PLUS_X + VOL_BTN_W) nb++;
      if (nb < 1) nb = 1;
      if (nb > 10) nb = 10;
      if (nb != gBright) {
        gBright = (uint8_t)nb;
        saveBright();
        sfxPlay(SFX_TAP);
      }
    }
  } else if (settingsPage == SET_LANG) {
    for (int i = 0; i < LANG_COUNT; i++) {
      int cx, cy;
      langCell(i, cx, cy);
      if (x >= cx && x < cx + LANG_CELL_W && y >= cy && y < cy + LANG_CELL_H) {
        setLang(LANG_ORDER[i]);
        sfxPlay(SFX_TAP);
        return;
      }
    }
  } else if (settingsPage == SET_ALARM) {
    alarmPageTap(x, y);
  } else if (settingsPage == SET_PARENT) {
    parentPageTap(x, y);
  } else if (settingsPage == SET_CARE) {
    carePageTap(x, y);
  } else if (settingsPage == SET_MODE) {
    modePageTap(x, y);
  } else if (settingsPage == SET_REGIONS) {
    regionsPageTap(x, y);
  } else if (settingsPage == SET_DESK) {
    deskPageTap(x, y);
  } else if (settingsPage == SET_CLASS) {
    classPageTap(x, y);
#if defined(TP_BOARD_206) || defined(TP_LAYOUT_206)
  } else if (settingsPage == SET_CHARGE) {
    chargePageTap(x, y);
#endif
  } else if (settingsPage == SET_WALK) {
    walkPageTap(x, y);
  } else if (settingsPage == SET_ABOUT) {
    if (y >= 236 && y <= 276 && x >= CX - 100 && x <= CX + 100) {   // five taps on the version wake the secret game
      static uint8_t taps = 0;
      static uint32_t lastTap = 0;
      uint32_t nowT = millis();
      taps = (taps && nowT - lastTap < 2500) ? taps + 1 : 1;
      lastTap = nowT;
      if (taps >= 5) {
        taps = 0;
        pet.secretRun = 1;
        pet.saveNow();
        aboutSecretUntil = nowT + 4000;
        sfxPlay(SFX_MEDAL);
      } else {
        sfxPlay(SFX_TAP);
      }
      return;
    }
    if (y >= 290 && y <= 326 && x >= CX - 130 && x <= CX + 130) { wifiSetNySnow(!weatherNySnow()); sfxPlay(SFX_TAP); }
  }
}

// The band between radii r0 and r1, from a0 to a1 degrees above the panel's
// 9 o'clock point, as a strip of triangles. The panel is round, so a plate that
// follows its edge fits where a rectangle would clip.
static void fillArcBand(int r0, int r1, float a0, float a1, uint16_t col) {
  const float RAD = 3.14159265f / 180.0f, STEP = 2.0f;
  for (float a = a0; a < a1; a += STEP) {
    float b = (a + STEP < a1) ? a + STEP : a1;
    float ca = cosf(a * RAD), sa = sinf(a * RAD), cb = cosf(b * RAD), sb = sinf(b * RAD);
    int ox0 = CX + EDGE_SHIFT - (int)(r1 * ca), oy0 = CY - (int)(r1 * sa);
    int ix0 = CX + EDGE_SHIFT - (int)(r0 * ca), iy0 = CY - (int)(r0 * sa);
    int ox1 = CX + EDGE_SHIFT - (int)(r1 * cb), oy1 = CY - (int)(r1 * sb);
    int ix1 = CX + EDGE_SHIFT - (int)(r0 * cb), iy1 = CY - (int)(r0 * sb);
    gfx->fillTriangle(ox0, oy0, ix0, iy0, ox1, oy1, col);
    gfx->fillTriangle(ix0, iy0, ix1, iy1, ox1, oy1, col);
  }
}

// One shoe print: a rounded sole and a separate heel, x/y is the centre.
static void drawFootprint(int x, int y, uint16_t col) {
  gfx->fillRoundRect(x - 4, y - 8, 8, 10, 3, col);
  gfx->fillRoundRect(x - 3, y + 4, 6, 4, 2, col);
}

// Today's steps, on a quarter-ring plate hugging the left edge above the party
// chevron. The number is the point; the arc along the rim fills toward
// STEP_GOAL and turns gold when it is met. No label text: a footprint says
// "steps" in every language without a row in the string table.
void drawStepPlate() {
#ifdef TP_WATCH_LAYOUT
  {   // the watch: a small chip on the clock row (footprint, count, goal line), not the ball's curved band
    const int PX = 88, PY = 12, PW = 62, PH = 24;   // clear of the glass's rounded corner
    uint32_t steps = pet.stepsToday();
    uint16_t ink = inkColor();
    const bool done = steps >= STEP_GOAL;
    gfx->fillRoundRect(PX, PY, PW, PH, 8, gNight ? C565(0x1c, 0x26, 0x44) : UI_WHITE);
    gfx->drawRoundRect(PX, PY, PW, PH, 8, done ? UI_BAR_WARN : ink);
    drawFootprint(PX + 11, PY + 12, ink);
    char s[12];
    snprintf(s, sizeof(s), "%lu", (unsigned long)steps);
    uiTextFit(UIF_SMALL, PX + 22 + (PW - 26) / 2, PY + 17, s, ink, 1, PW - 28);
    uint32_t capped = steps > STEP_GOAL ? STEP_GOAL : steps;
    if (capped) gfx->fillRect(PX + 6, PY + PH - 4, (int)((PW - 12) * capped / STEP_GOAL), 2, done ? UI_BAR_WARN : UI_BAR_OK);
    return;
  }
#endif
  // phase 28: a slimmer plate, about a third of the old one, clear of the pet
  const float A0 = 12.0f, A1 = 34.0f;    // degrees above 9 o'clock, bottom to top
  const int R_IN = 198, R_OUT = 234;
  uint32_t steps = pet.stepsToday();
  uint16_t ink = inkColor();
  fillArcBand(R_IN, R_OUT, A0, A1, gNight ? C565(0x1c, 0x26, 0x44) : UI_WHITE);

  // outline: the inner arc and the two radial edges (the outer one is the panel's own)
  const float RAD = 3.14159265f / 180.0f;
  int px = 0, py = 0;
  for (float a = A0; a <= A1 + 0.1f; a += 2.0f) {
    int x = CX + EDGE_SHIFT - (int)(R_IN * cosf(a * RAD)), y = CY - (int)(R_IN * sinf(a * RAD));
    if (a > A0) gfx->drawLine(px, py, x, y, ink);
    px = x; py = y;
  }
  const float edges[2] = {A0, A1};
  for (int i = 0; i < 2; i++) {
    float c = cosf(edges[i] * RAD), sn = sinf(edges[i] * RAD);
    gfx->drawLine(CX + EDGE_SHIFT - (int)(R_IN * c), CY - (int)(R_IN * sn),
                  CX + EDGE_SHIFT - (int)(R_OUT * c), CY - (int)(R_OUT * sn), ink);
  }

  // progress along the rim
  const float P0 = A0 + 4.0f, P1 = A1 - 4.0f;
  fillArcBand(224, 232, P0, P1, UI_TRACK_TEXT);
  uint32_t capped = steps > STEP_GOAL ? STEP_GOAL : steps;
  float pe = P0 + (P1 - P0) * capped / STEP_GOAL;
  if (pe > P0 + 0.5f) fillArcBand(224, 232, P0, pe, steps >= STEP_GOAL ? UI_BAR_WARN : UI_BAR_OK);

  // footprints at the top of the band, then the digits stacked down it, most
  // significant first. Each digit sits where the text radius meets its row, so the
  // column bends with the panel's edge and costs ~40 px of width instead of the
  // 60 a flat row of five needs. They stay upright: the font cannot rotate.
  {                                       // one footprint just inside the top edge
    const float a = (A1 - 4.0f) * RAD;
    drawFootprint(CX + EDGE_SHIFT - (int)(212 * cosf(a)), CY - (int)(212 * sinf(a)), ink);
  }
  char s[8];
  int n = snprintf(s, sizeof(s), "%lu", (unsigned long)steps);
  const int PITCH = 13, R_TXT = 213;
  const int MIDY = CY - (int)(R_TXT * sinf((A0 + A1 - 6.0f) / 2 * RAD));   // the band's middle, below the footprint
  for (int i = 0; i < n; i++) {
    int cy = MIDY + (int)((i - (n - 1) / 2.0f) * PITCH);
    int dy = CY - cy;
    int cx = CX + EDGE_SHIFT - (int)sqrtf((float)(R_TXT * R_TXT - dy * dy));
    char c[2] = {s[i], 0};
    uiText(UIF_TINY, cx, cy + 5, c, ink, 1);   // centred on the column
  }
}

// flame + streak number at the top left
void drawStreakBadge() {
  if (pet.streak < 1) return;
#ifdef TP_WATCH_LAYOUT
  int x = 78, y = 42;     // the watch: under the steps chip, clear of the rounded corner
#else
  int x = 26, y = 16;
#endif
  gfx->fillTriangle(x + 8, y, x + 1, y + 17, x + 15, y + 17, UI_BAR_BAD);
  gfx->fillTriangle(x + 8, y + 7, x + 4, y + 17, x + 12, y + 17, UI_BAR_WARN);
  char s[6];
  snprintf(s, sizeof(s), "%u", pet.streak);
  uiText(UIF_SMALL, x + 22, y + 2 + 14, s, inkColor(), 0);
}

// temporary banner: new medal or streak milestone
void drawCelebration() {
  const char *l1 = nullptr, *l2 = nullptr;
  char buf[20];
  if (pet.showMedal()) {
    for (int i = 0; i < MED_COUNT; i++)
      if (pet.newMedal & (1 << i)) { l2 = medalName(i); break; }
    l1 = T(S_MEDAL_BANNER);
  } else if (pet.showMilestone()) {
    snprintf(buf, sizeof(buf), T(S_STREAK_DAYS_FMT), pet.streak);
    l1 = T(S_GREAT);
    l2 = buf;
  }
  if (!l1) return;
  gfx->fillRoundRect(73, 150, 320, 96, 16, UI_BAR_WARN);
  gfx->drawRoundRect(73, 150, 320, 96, 16, UI_INK);
  uiTextFit(UIF_BIG, CX, 176 + 21, l1, UI_INK, 1, 296);
  if (l2) uiTextFit(UIF_SMALL, CX, 212 + 14, l2, UI_INK, 1, 296);
}

// medals on the card: badge with label, coloured if earned
void drawMedalBadge(int x, int y, int i) {
  bool got = pet.hasMedal(1 << i);
  gfx->fillRoundRect(x, y, 100, 24, 6, got ? UI_BAR_OK : UI_TRACK_TEXT);
  if (!got) gfx->drawRoundRect(x, y, 100, 24, 6, UI_TRACK_TEXT);
  uiTextFit(UIF_SMALL, x + 50, y + 18, medalLabel(i), got ? UI_BG_DAY : 0x9492, 1, 92);
}

// page 0: profile (big portrait, identity, streak, bond, berry)
// The Mega Stone button on the profile card, and the time left while it lasts. A first tap arms it (the
// label asks to tap again), the second spends the stone; without the Mega pack on the card nothing is spent.
#define MEGA_BTN_X0 123
#define MEGA_BTN_X1 343
#define MEGA_BTN_Y0 324
#define MEGA_BTN_Y1 360
static uint32_t gMegaArmUntil = 0, gMegaMsgUntil = 0;
static bool megaBtnShown() { return !pet.megaActive() && megaHas(pet.speciesId) && pet.megaStones > 0; }
static bool megaBtnHit(int16_t x, int16_t y) {
  return megaBtnShown() && x >= MEGA_BTN_X0 && x <= MEGA_BTN_X1 && y >= MEGA_BTN_Y0 && y <= MEGA_BTN_Y1;
}
static void megaBtnTap() {
  uint32_t now = millis();
  if (!pet.canMega()) return;
  if (!megaArtOnCard(pet.speciesId)) { gMegaMsgUntil = now + 3000; gMegaArmUntil = 0; sfxPlay(SFX_TAP); return; }
  if ((int32_t)(gMegaArmUntil - now) > 0) { gMegaArmUntil = 0; cardOpen = false; pet.startMega(); return; }
  gMegaArmUntil = now + 4000;
  sfxPlay(SFX_TAP);
}
static void renderMegaArea() {
  const uint16_t violet = C565(0x7a, 0x4f, 0xd0);
  uint32_t now = millis();
  if (pet.megaActive()) {
    uint32_t left = pet.megaLeft();
    char t[24]; snprintf(t, sizeof(t), T(S_MEGA_LEFT_FMT), (unsigned)(left / 3600), (unsigned)(left % 3600 / 60));
    gfx->fillRoundRect(MEGA_BTN_X0 + 30, MEGA_BTN_Y0 + 4, MEGA_BTN_X1 - MEGA_BTN_X0 - 60, 28, 14, violet);
    uiTextFit(UIF_SMALL, CX, MEGA_BTN_Y0 + 25, t, UI_WHITE, 1, 140);
  } else if (megaBtnShown()) {
    bool armed = (int32_t)(gMegaArmUntil - now) > 0, msg = (int32_t)(gMegaMsgUntil - now) > 0;
    gfx->fillRoundRect(MEGA_BTN_X0, MEGA_BTN_Y0, MEGA_BTN_X1 - MEGA_BTN_X0, MEGA_BTN_Y1 - MEGA_BTN_Y0, 16, msg ? UI_BAR_WARN : (armed ? UI_BAR_OK : violet));
    char t[40];
    if (msg) snprintf(t, sizeof(t), "%s", T(S_MEGA_NEEDS));
    else if (armed) snprintf(t, sizeof(t), "%s", T(S_MEGA_CONFIRM));
    else snprintf(t, sizeof(t), T(S_MEGA_BTN_FMT), (unsigned)pet.megaStones);
    uiTextFit(UIF_SMALL, CX, MEGA_BTN_Y0 + 25, t, UI_WHITE, 1, 200);
  } else {
    uiTextFit(UIF_SMALL, CX, 348, T(S_RENAME_HINT), UI_TRACK_TEXT, 1, 260);
  }
}

void renderCardProfile() {
  const DexEntry &d = DEX_TBL[pet.speciesId];
  const char *nm = pet.nick[0] ? pet.nick : d.name;
  char head[26];
  snprintf(head, sizeof(head), T(S_NAME_FMT), pet.shiny ? "*" : "", nm, pet.level());
  // long names do not fit the narrow strip at the top of the round panel, so
  // uiTextFit steps down to the small font
  uiTextFit(UIF_BIG, CX, 56, head, d.accent, 1, 230);
  if (pet.nick[0]) {  // real species under the nickname
    char sp[32];
    snprintf(sp, sizeof(sp), "(%s)", d.name);
    uiText(UIF_SMALL, CX, 82, sp, UI_TRACK_TEXT, 1);
  }

  // large animated portrait
  if (pmd.loaded) drawPmdAct(PMD_IDLE, CX, 206, millis(), true, false, 4);

  // streak with flame
  int sx = 138, sy = 224;
  gfx->fillTriangle(sx + 8, sy, sx + 1, sy + 18, sx + 15, sy + 18, UI_BAR_BAD);
  gfx->fillTriangle(sx + 8, sy + 7, sx + 4, sy + 18, sx + 12, sy + 18, UI_BAR_WARN);
  char rl[30];
  snprintf(rl, sizeof(rl), T(S_STREAK_FMT), pet.streak, pet.bestStreak);
  uiText(UIF_SMALL, sx + 24, sy + 18, rl, UI_INK, 0);

  drawCardStat(258, T(S_VIN), pet.bond, 100, C565(0xd4, 0x52, 0x7e), IV_NONE);

  const char *berry = !pet.berryKnown ? T(S_BERRY_UNK)
                      : pet.lovesBerry(0) ? T(S_BERRY_RED)
                      : pet.lovesBerry(1) ? T(S_BERRY_BLUE)
                                          : T(S_BERRY_GREEN);
  char info[40];
  snprintf(info, sizeof(info), T(S_INFO_FMT), berry,
           (unsigned long)(pet.ageMinutes / 1440));
  uiTextFit(UIF_SMALL, CX, 312, info, UI_INK, 1, 300);

  renderMegaArea();
}

// Antialiased text in the rounded UI font (uifont.h, ASCII only). Each pixel is
// blended against what is already on the canvas, so it sits on any background.
// `align`: 0 = x is the left edge, 1 = centred on x, 2 = right edge. `y` is the
// BASELINE. zh/ko and anything outside ASCII must keep using the 5x7 path.
static int uiFallbackSize(const UiFont &f) {
  return (&f == &UIF_HUGE) ? 6 : (&f == &UIF_BIG || &f == &UIF_MID) ? 3 : (&f == &UIF_TINY) ? 1 : 2;
}

int uiTextWidth(const UiFont &f, const char *s) {
  for (const char *c = s; *c; c++)       // zh/ko run on the 5x7 + CJK path
    if ((uint8_t)*c >= 127) return (int)cjkCols(s) * 6 * uiFallbackSize(f);
  int w = 0;
  for (; *s; s++)
    if (*s >= 32 && *s < 127) w += f.g[*s - 32].adv;
  return w;
}

void uiText(const UiFont &f, int x, int y, const char *s, uint16_t color, int align) {
  for (const char *c = s; *c; c++)
    if ((uint8_t)*c >= 127) {          // zh/ko: stay on the 5x7 + CJK path
      int sz = uiFallbackSize(f);
      int cw = (int)cjkCols(s) * 6 * sz;
      gfx->setTextColor(color);
      gfx->setTextSize(sz);
      gfx->setCursor(align == 1 ? x - cw / 2 : align == 2 ? x - cw : x, y - 7 * sz);
      gfx->print(s);
      return;
    }
  int w = uiTextWidth(f, s);
  if (align == 1) x -= w / 2;
  else if (align == 2) x -= w;
  const uint16_t *fb = gfx->getFramebuffer();
  const int fr = color >> 11, fg = (color >> 5) & 63, fbl = color & 31;
  for (; *s; s++) {
    if (*s < 32 || *s >= 127) continue;
    const UiGlyph &g = f.g[*s - 32];
    for (int j = 0; j < g.h; j++) {
      for (int i = 0; i < g.w; i++) {
        int n = j * g.w + i;
        uint8_t a = (f.bits[g.off + (n >> 1)] >> ((n & 1) ? 0 : 4)) & 15;
        if (!a) continue;
        int px = x + g.xo + i, py = y + g.yo + j;
        if (px < 0 || py < 0 || px >= LCD_WIDTH || py >= LCD_HEIGHT) continue;
        uint16_t bg = fb[(size_t)py * LCD_WIDTH + px];
        uint16_t c = bg;
        if (a == 15) c = color;
        else {
          int r = (bg >> 11) + (fr - (bg >> 11)) * a / 15;
          int gg = ((bg >> 5) & 63) + (fg - ((bg >> 5) & 63)) * a / 15;
          int b = (bg & 31) + (fbl - (bg & 31)) * a / 15;
          c = (uint16_t)(r << 11 | gg << 5 | b);
        }
        gfx->drawPixel(px, py, c);
      }
    }
    x += g.adv;
  }
}

// Baseline that vertically centres a cap-height line of font f in a box of
// height h whose top is y (rows, buttons).
int uiMidY(const UiFont &f, int y, int h) { return y + (h + f.ascent * 7 / 10) / 2; }

// Same as uiText, but steps down to UIF_SMALL when the string would be wider
// than maxW px (long nicknames, translated labels). Returns the width drawn.
int uiTextFit(const UiFont &f, int x, int y, const char *s, uint16_t color, int align, int maxW) {
  const UiFont *use = &f;                    // step down: given font, SMALL, TINY
  if (uiTextWidth(*use, s) > maxW) use = &UIF_SMALL;
  if (uiTextWidth(*use, s) > maxW) use = &UIF_TINY;
  uiText(*use, x, y, s, color, align);
  return uiTextWidth(*use, s);
}

// A creature's name in a small cell, left-aligned on line y: smaller if it must be, then on two lines at
// a space. A word still too wide starts up to CELL_SLACK px further left, over the picture's edge; past
// that it is cut (and it returns false). uiTextFit alone ran CRABOMINABLE out of its box.
#define CELL_SLACK 36
bool drawCellName(int x, int y, const char *s, uint16_t color, int maxW) {
  if (uiTextWidth(UIF_TINY, s) <= maxW) { uiTextFit(UIF_SMALL, x, y, s, color, 0, maxW); return true; }
  bool whole = true;
  char a[2][24] = { "", "" };
  const int n = (int)strlen(s);
  int cut = -1;
  for (int i = 1; i < n - 1; i++)
    if (s[i] == ' ' && (cut < 0 || abs(2 * i - n) < abs(2 * cut - n))) cut = i;   // the space nearest the middle
  snprintf(a[0], sizeof(a[0]), "%.*s", cut < 0 ? n : cut, s);
  if (cut >= 0) snprintf(a[1], sizeof(a[1]), "%s", s + cut + 1);
  for (int k = 0; k < 2; k++) {
    for (int l = (int)strlen(a[k]); l > 1 && uiTextWidth(UIF_TINY, a[k]) > maxW + CELL_SLACK; ) { a[k][--l] = 0; whole = false; }
    const int over = uiTextWidth(UIF_TINY, a[k]) - maxW;
    if (a[k][0]) uiText(UIF_TINY, over > 0 ? x - over : x, cut < 0 ? y : y - 13 + k * 13, a[k], color, 0);
  }
  return whole;
}

// The largest of f / UIF_SMALL / UIF_TINY at which EVERY one of n strings fits its
// own width. Options in one menu must share a size: uiTextFit() shrinks each string
// on its own, so a single long name used to render smaller than its neighbours.
const UiFont &uiFitAll(const UiFont &f, const char *const *s, const int *maxW, int n) {
  const UiFont *c[3] = { &f, &UIF_SMALL, &UIF_TINY };
  for (int k = 0; k < 3; k++) {
    bool ok = true;
    for (int i = 0; i < n && ok; i++)
      if (uiTextWidth(*c[k], s[i]) > maxW[i]) ok = false;
    if (ok) return *c[k];
  }
  return UIF_TINY;
}

// page 1: combat (4 bars + train button)
void renderCardStats() {
  uiText(UIF_BIG, CX, 86, T(S_BATTLE), UI_INK, 1);

  // typing, in the accent colour of the species (English in every language,
  // same as the species names themselves)
  const DexEntry &de = DEX_TBL[pet.speciesId];
  char ty[24];
  if (de.type2 == T_NONE) snprintf(ty, sizeof(ty), "%s", typeName(de.type1));
  else snprintf(ty, sizeof(ty), "%s/%s", typeName(de.type1), typeName(de.type2));
  uiText(UIF_SMALL, CX, 124, ty, de.accent, 1);

  // Hexagon radar of all six combat stats, HP at the top and clockwise from
  // there like the games' summary screen. 300 is the scale cap: a typical
  // creature sits at 100-250, and a stat above it just touches the rim.
  struct Spoke { const char *label; uint16_t val; uint8_t iv; };
  const Spoke sp[6] = {
    {T(S_STAT_VIT), pet.vitStat(), pet.ivHp},
    {T(S_STAT_ATK), pet.atkStat(), pet.ivAtk},
    {T(S_STAT_DEF), pet.defStat(), pet.ivDef},
    {T(S_STAT_SPE), pet.speStat(), pet.ivSpe},
    {"S.DEF",       pet.spdStat(), pet.ivDef},   // special reuses the physical IV
    {"S.ATK",       pet.spaStat(), pet.ivAtk},
  };
  const int hx = CX, hy = 250, hr = 66;
  float ca[6], sa[6];
  for (int i = 0; i < 6; i++) {
    float a = -1.5708f + i * 1.0472f;
    ca[i] = cosf(a); sa[i] = sinf(a);
  }
  int px[6], py[6];
  for (int i = 0; i < 6; i++) {
    float f = sp[i].val / 300.0f;
    if (f > 1.0f) f = 1.0f;
    if (f < 0.15f) f = 0.15f;                           // keep a tiny stat visible
    px[i] = hx + (int)(ca[i] * hr * f);
    py[i] = hy + (int)(sa[i] * hr * f);
  }
  // tint = the accent half-mixed into the page colour, so the shape reads as
  // see-through (RGB565 has no alpha, so blend per channel)
  const uint16_t acc = DEX_TBL[pet.speciesId].accent;
  const uint16_t pg = gNight ? UI_BG_NIGHT : UI_BG_DAY;
  const uint16_t fillc = (uint16_t)((((acc >> 11) + (pg >> 11)) / 2) << 11 |
                                    ((((acc >> 5) & 63) + ((pg >> 5) & 63)) / 2) << 5 |
                                    (((acc & 31) + (pg & 31)) / 2));
  for (int i = 0; i < 6; i++) {
    int j = (i + 1) % 6;
    gfx->fillTriangle(hx, hy, px[i], py[i], px[j], py[j], fillc);
  }
  // grid goes on TOP of the fill, so the web shows through it
  for (int ring = 1; ring <= 3; ring++) {            // grid rings at 1/3, 2/3, full
    int r = hr * ring / 3;
    for (int i = 0; i < 6; i++) {
      int j = (i + 1) % 6;
      gfx->drawLine(hx + (int)(ca[i] * r), hy + (int)(sa[i] * r),
                    hx + (int)(ca[j] * r), hy + (int)(sa[j] * r), UI_TRACK_TEXT);
    }
  }
  for (int i = 0; i < 6; i++)
    gfx->drawLine(hx, hy, hx + (int)(ca[i] * hr), hy + (int)(sa[i] * hr), UI_TRACK_TEXT);
  for (int i = 0; i < 6; i++) {
    int j = (i + 1) % 6;
    gfx->drawLine(px[i], py[i], px[j], py[j], acc);
  }
  // label over value at each vertex; a perfect IV colours the value
  for (int i = 0; i < 6; i++) {
    char num[8];
    snprintf(num, sizeof(num), "%u", sp[i].val);
    bool vert = (i == 0 || i == 3);                   // top and bottom sit closer in
    int cx = hx + (int)(ca[i] * (hr + 38)), cy = hy + (int)(sa[i] * (hr + (vert ? 26 : 18)));
    uiText(UIF_SMALL, cx, cy - 2, sp[i].label, UI_INK, 1);
    uiText(UIF_SMALL, cx, cy + 20, num, sp[i].iv >= 31 ? UI_BAR_WARN : UI_TRACK_TEXT, 1);
  }
}

// Draws one move as a row: name, its type in the type's own colour, and either
// power or a STATUS marker. Shared by the moves page and the picker so a move
// looks the same wherever you meet it.
// A filled chip in the type's own colour, label in whichever of black/white
// reads on it. Returns its width so a caller can lay out beside it.
// Larger chip (19 px high, 16 px label) for the move rows, where there is room.
int drawTypeChipBig(int x, int y, uint8_t type) {
  const char *nm = typeName(type);
  int w = uiTextWidth(UIF_TINY, nm) + 14;
  gfx->fillRoundRect(x, y, w, 19, 5, typeColor(type));
  uiText(UIF_TINY, x + 7, y + 15, nm, typeColorIsLight(type) ? UI_INK : UI_WHITE, 0);
  return w;
}

int drawTypeChip(int x, int y, uint8_t type) {
  const char *nm = typeName(type);
  // same 19 px chip with a 16 px label as the big one
  return drawTypeChipBig(x, y, type);
}

void drawMoveRow(int y, uint8_t mv, bool highlight, int16_t dex) {
  gfx->fillRoundRect(70, y, 326, 50, 12, highlight ? UI_BAR_WARN : UI_BG_DAY);
  gfx->drawRoundRect(70, y, 326, 50, 12, UI_INK);
  if (!mv) {
    uiTextFit(UIF_SMALL, CX, y + 31, T(S_MOVE_EMPTY), UI_TRACK_TEXT, 1, 290);
    return;
  }
  const MoveEntry &m = MOVE_TBL[mv];
  uiTextFit(UIF_SMALL, 82, y + 24, m.name, UI_INK, 0, 300);
  // There is no per-type palette (DexEntry.accent is per species), and inventing
  // one by hand would duplicate what gen_dex.py generates. Colouring same-type
  // moves in the species accent is more useful anyway: STAB is a 1.5x damage
  // bonus, so this marks the moves that actually hit hardest for this creature.
  // The chip carries the TYPE; STAB moved onto the power figure, where it
  // belongs -- STAB is a damage bonus, so saying it next to the damage reads
  // straight, and it leaves the type free to be its own colour.
  bool stab = hasStab(dex, m.type) && m.cat != MC_STATUS;
  int cw = drawTypeChipBig(82, y + 28, m.type);
  if (stab) {
    uiText(UIF_TINY, 82 + cw + 8, y + 43, "STAB", DEX_TBL[dex].accent, 0);
  }
  char pw[16];
  if (m.cat == MC_STATUS) snprintf(pw, sizeof(pw), "%s", T(S_MOVE_STATUS));
  else snprintf(pw, sizeof(pw), T(S_MOVE_PWR), m.power);
  uiText(UIF_TINY, 384, y + 43, pw, stab ? DEX_TBL[dex].accent : UI_INK, 2);
}

// card page 4: the four known moves. Tapping a slot opens the picker.
void renderCardMoves() {
  uiTextFit(UIF_BIG, CX, 66, T(S_MOVES), UI_INK, 1, 220);
  for (int i = 0; i < MOVE_SLOTS; i++) drawMoveRow(MOVE_ROW_Y(i), pet.moves[i], false, pet.speciesId);
  uiTextFit(UIF_SMALL, CX, 354, T(S_MOVE_TAP), UI_TRACK_TEXT, 1, 340);
}

// Every move the species can learn by this level, so a slot can be swapped for
// anything legal -- not just the handful a level-up would have offered.
uint8_t learnableFor(int16_t dex, uint8_t lvl, uint8_t *out, uint8_t max) {
  if (dex < 1 || dex > DEX_COUNT) return 0;
  uint8_t n = learnCount(dex), w = 0;
  for (uint8_t i = 0; i < n && w < max; i++) {
    // moveUnlockLevel(), NOT learnLevel(): a TM is stored as level 0 and would
    // otherwise clear this check at level 1. That is how a level 22 Charmeleon
    // came to be offered FIRE BLAST -- the same class of bug as the level 1
    // Squirtle with SURF, in the one path that fix did not reach.
    if (moveUnlockLevel(dex, i) > lvl) continue;
    uint8_t mv = learnMove(dex, i);
    if (!mv || mv >= MOVE_COUNT) continue;
    bool dup = false;
    for (uint8_t j = 0; j < w; j++)
      if (out[j] == mv) { dup = true; break; }
    if (!dup) out[w++] = mv;
  }
  return w;
}

// The picker targets either the live pet or a banked member. A banked one keeps
// its frozen level, so it can only relearn what it could have known back then.
uint8_t learnableList(uint8_t *out, uint8_t max) {
  if (movePickParty) {
    const PartyMon &m = party.slots[movePickParty - 1];
    return learnableFor(m.dex, (uint8_t)m.level, out, max);
  }
  return pet.isEgg() ? 0 : learnableFor(pet.speciesId, pet.level(), out, max);
}

uint8_t *pickTargetMoves() {
  return movePickParty ? party.slots[movePickParty - 1].moves : pet.moves;
}
int16_t pickTargetDex() {
  return movePickParty ? party.slots[movePickParty - 1].dex : pet.speciesId;
}

void renderMovePick() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  uiTextFit(UIF_SMALL, CX, 56, T(S_MOVE_PICK), UI_INK, 1, 230);

  uint8_t all[64];
  uint8_t n = learnableList(all, sizeof(all));
  uint8_t pages = n ? (n + MOVE_PICK_PER_PAGE - 1) / MOVE_PICK_PER_PAGE : 1;
  if (movePickPage >= pages) movePickPage = 0;
  for (uint8_t i = 0; i < MOVE_PICK_PER_PAGE; i++) {
    uint8_t idx = movePickPage * MOVE_PICK_PER_PAGE + i;
    if (idx >= n) break;
    // the move already in this slot is highlighted, so replacing like for like
    // is obvious rather than a guess
    drawMoveRow(MOVE_PICK_Y(i), all[idx], all[idx] == pickTargetMoves()[movePickSlot], pickTargetDex());
  }
  for (uint8_t i = 0; i < pages && pages > 1; i++) {
    if (i == movePickPage) gfx->fillCircle(CX - (pages - 1) * 13 + i * 26, 380, 5, UI_INK);
    else gfx->drawCircle(CX - (pages - 1) * 13 + i * 26, 380, 4, UI_INK);
  }
  uiText(UIF_SMALL, CX, 416, T(S_BACK), UI_TRACK_TEXT, 1);
  gfx->flush();
}

// ---------- battle ----------

// Draws a battle backdrop scaled 2x. Emitted as runs of identical indices
// rather than a write per pixel: this is flat pixel art with long horizontal
// runs, and 240x112 at 2x would otherwise be 26,880 fillRect calls a frame.
// The round bezel crops the overhang physically, so nothing is clipped here.
static void drawBack(const BackScene &b, int y0) {
  const int SC = 2;
  int x0 = CX - (b.w * SC) / 2;
  for (int r = 0; r < b.h; r++) {
    const uint8_t *row = b.idx + (uint32_t)r * b.w;
    int c = 0;
    while (c < b.w) {
      uint8_t v = row[c];
      int run = 1;
      while (c + run < b.w && row[c + run] == v) run++;
      uint16_t col = b.pal[v];
      gfx->fillRect(x0 + c * SC, y0 + r * SC, run * SC, SC, col);
      c += run;
    }
  }
}

// The arena for each trainer speciality (the design is from tubiana's fork).
static const uint8_t ARENA_OF_TYPE[TYPE_COUNT] = {
  ARENA_ROCK,     // normal
  ARENA_FIRE,     // fire
  ARENA_WATER,    // water
  ARENA_ELECTRIC, // electric
  ARENA_GRASS,    // grass
  ARENA_ICE,      // ice
  ARENA_ROCK,     // fighting
  ARENA_GHOST,    // poison
  ARENA_ROCK,     // ground
  ARENA_GRASS,    // flying
  ARENA_GHOST,    // psychic
  ARENA_GRASS,    // bug
  ARENA_ROCK,     // rock
  ARENA_GHOST,    // ghost
  ARENA_DRAGON,   // dragon
  ARENA_GHOST,    // dark
  ARENA_ELECTRIC, // steel
  ARENA_GHOST,    // fairy
};

// Gym, Elite 4 and Champion fights happen in the trainer's own arena, and every
// Champion in the grand hall. ARENA_COUNT means this fight has no arena.
uint8_t battleArena() {
  if (btlTrainer < 0 || btlTrainer >= TRAINER_COUNT) return ARENA_COUNT;
  if (btlTrainer == TRAINER_COUNT - 1) return ARENA_DRAGON;
  uint8_t t = BTL_TRAINERS[btlTrainer].type;
  return t < TYPE_COUNT ? ARENA_OF_TYPE[t] : ARENA_ROCK;
}

// Which scene: a trainer's arena, otherwise the FOE's biome, since a battle
// happens where it lives, with the same day/night split as the main screen.
static void drawBattleBack() {
  uint8_t arena = battleArena();
  if (arena < ARENA_COUNT) { drawBack(ARENAS[arena], 30); return; }
  int16_t dex = btlFoe.dex;
  if (dex < 1 || dex > DEX_COUNT) { fillPageBg(UI_BG_DAY); return; }
  uint8_t bi = DEX_TBL[dex].biome;
  if (bi >= BACK_BIOMES) bi = (bi == BIOME_GRAVEYARD) ? BIOME_FOREST : BIOME_MEADOW;   // no graveyard battle art yet: ghosts fight in the (dark) forest
  bool night = sceneHour() < 6 || sceneHour() >= 20;
  drawBack(BACKS[bi][night ? 1 : 0], 30);
}

// Streams a side's sprite if it is not already the one loaded. Called whenever
// a creature steps in, never per frame. That is also when it cries, so the cry
// follows the sprite swap: a switch to the SAME species stays silent.
static void btlSyncSprite(uint8_t who, const Combatant &c) {
  int16_t key = c.dex * (c.shiny ? -1 : 1);
  if (btlPmdDex[who] == key && btlPmd[who].loaded) return;
  btlPmd[who].unload();
  btlPmdDex[who] = 0;
  if (c.dex < 1 || c.dex > DEX_COUNT) return;
  audioCry(c.dex);   // a creature just came out: it calls (needs no sprite, so before the load)
  if (btlPmd[who].load(c.dex, c.shiny)) btlPmdDex[who] = key;   // NOT (uint8_t): Hoenn runs past 255
}

static void btlFreeSprites() {
  for (int i = 0; i < 2; i++) { btlPmd[i].unload(); btlPmdDex[i] = 0; }
}

static void btlSay(const char *fmt, ...) {
  if (btlMsgCount >= BTL_MSG_MAX) return;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(btlMsg[btlMsgCount], sizeof(btlMsg[0]), fmt, ap);
  va_end(ap);
  btlMsgCount++;
}

// The tall grass: a win or a catch finds one item, WILD_DROP_PCT of the time --
// a ball or a potion, never food, coins, soap or seeds (Pet::giveGrassFind).
static void btlWildFind() {
  if ((int)random(100) >= WILD_DROP_PCT) return;
  const uint8_t k = pet.giveGrassFind((uint8_t)random(100));
  if (k == FIND_NONE) return;                 // every stack at 99
  char b[48];
  findText(b, sizeof(b), k, 0);
  btlSay("%s", b);
}

// Turns a TurnLog into narration. Everything here was already decided by the
// engine -- nothing is recomputed, so the text can never disagree with the maths.
// Picks the cue for an action from the TurnLog, so the sound can never
// disagree with what actually happened.
static void btlSfxFor(const TurnLog &lg) {
  if (lg.targetFainted) { sfxPlay(SFX_FAINT); return; }
  if (lg.inflicted) { sfxPlay(SFX_STATUS); return; }
  if (lg.damage && lg.effPct > 100) { sfxPlay(SFX_SUPER); return; }
  if (lg.damage) {
    sfxPlay(lg.move && MOVE_TBL[lg.move].cat == MC_SPEC ? SFX_BEAM : SFX_HIT);
    return;
  }
  if (lg.move && MOVE_TBL[lg.move].cat == MC_STATUS && !lg.missed) sfxPlay(SFX_STATUS);
}

static void btlNarrate(const Combatant &actor, const Combatant &target, const TurnLog &lg) {
  if (lg.skipped) return;
  btlSfxFor(lg);
  if (lg.hurtSelf) { btlSay(T(S_BTL_HURTSELF)); return; }
  if (lg.charged) { btlSay(T(S_BTL_USED), actor.name, MOVE_TBL[lg.move].name); return; }
  if (lg.move) btlSay(T(S_BTL_USED), actor.name, MOVE_TBL[lg.move].name);
  if (lg.missed) { btlSay(T(S_BTL_MISS), actor.name); return; }
  if (lg.immune) { btlSay(T(S_BTL_IMMUNE)); return; }
  if (lg.crit) btlSay(T(S_BTL_CRIT));
  if (lg.damage && lg.effPct > 100) btlSay(T(S_BTL_SUPER));
  else if (lg.damage && lg.effPct < 100) btlSay(T(S_BTL_WEAK));
  if (lg.inflicted) {
    static const StrId AIL_STR[] = { S_AIL_PARA, S_AIL_PARA, S_AIL_BURN, S_AIL_POISON,
                                     S_AIL_SLEEP, S_AIL_FREEZE, S_AIL_CONFUSE };
    if (lg.inflicted < 7) btlSay(T(S_BTL_STATUS), target.name, T(AIL_STR[lg.inflicted]));
  }
  if (lg.targetFainted) btlSay(T(S_BTL_FAINT), target.name);
}

// Builds one opponent through Pet, so it gets the same stat formula and the
// same learnset-driven moveset the player's creatures do.
static void foeFromSpecies(Combatant &c, int16_t dex, uint8_t lvl, uint8_t iv) {
  Pet foe;
  foe.dbgHatchAs(dex, false);
  foe.ivAtk = foe.ivDef = foe.ivSpe = foe.ivHp = iv;
  foe.ageMinutes = (uint32_t)(lvl ? lvl - 1 : 0) * MINUTES_PER_LEVEL;
  foe.relearnFromLevel();
  combatantFromPet(c, foe);
}

// Your side: the live pet first, then the banked party.
//
// Both ladders cap your LEVEL to the leader's best, so a gym is always fought
// on its own terms and grinding is never the answer -- the type chart, the
// movesets and the choices are. Hard additionally caps your team SIZE to the
// leader's, so Brock is two-on-two. The caps are applied while BUILDING the
// combatants, so nothing is ever written back to the stored creature, exactly
// like ailments.
// Health that stays (see Pet::hpPct and Party::hpPct). Who each fighter is, and how
// much health it began with, so that what is written back is only what changed.
static uint8_t btlSquadSrc[TRAINER_TEAM_MAX + 1];    // 0 = the live pet, n = party slot n-1
static uint16_t btlSquadHp0[TRAINER_TEAM_MAX + 1];

static void btlApplyHp(Combatant &c, uint8_t pct) {
  if (pct >= 100) return;
  uint16_t hp = hpFromPct(c.maxHp, pct);      // wild.h: the one conversion, shared with the party screen
  c.hp = hp < 1 ? 1 : hp;
}

static uint8_t btlPctOf(const Combatant &c) { return pctFromHp(c.hp, c.maxHp); }

bool fitToFight() {
  if (!pet.isEgg() && pet.hpPct > 0) return true;
  for (int i = 0; i < PARTY_SLOTS; i++)
    if (!party.slots[i].empty() && party.hpPct[i] > 0) return true;
  return false;
}

// Called the moment a fight ends, whichever way, so an unplug cannot undo it.
// Friendly fights over the radio never change anyone's health.
static void btlCommitHp() {
  if (btlLink || !btlSquadN) return;
  if (btlSquadAt < btlSquadN) btlSquad[btlSquadAt] = btlYou;
  bool petChanged = false, partyChanged = false;
  for (uint8_t i = 0; i < btlSquadN; i++) {
    if (btlSquad[i].hp == btlSquadHp0[i]) continue;       // untouched: keep exactly what was stored
    uint8_t pct = btlPctOf(btlSquad[i]);
    uint8_t src = btlSquadSrc[i];
    if (src == 0) { if (pet.hpPct != pct) { pet.hpPct = pct; petChanged = true; } }
    else if (src <= PARTY_SLOTS && party.hpPct[src - 1] != pct) { party.hpPct[src - 1] = pct; partyChanged = true; }
    btlSquadHp0[i] = btlSquad[i].hp;
  }
  if (petChanged) pet.saveNow();
  if (partyChanged) party.save();
}

static void buildSquad(uint8_t maxLvl, uint8_t maxCount, uint16_t mask) {
  btlSquadN = 0;
  btlSquadAt = 0;
  btlPetIn = false;
  if (maxCount > TRAINER_TEAM_MAX) maxCount = TRAINER_TEAM_MAX;
  if (!pet.isEgg() && btlSquadN < maxCount && (mask & 1) && pet.hpPct > 0) {   // a fainted one sits out
    Pet tmp = pet;                       // a copy: the real pet is untouched
    if (maxLvl && tmp.level() > maxLvl)
      tmp.ageMinutes = (uint32_t)(maxLvl - 1) * MINUTES_PER_LEVEL;
    combatantFromPet(btlSquad[btlSquadN], tmp);
    btlApplyHp(btlSquad[btlSquadN], pet.hpPct);
    btlSquadSrc[btlSquadN] = 0;
    btlSquadHp0[btlSquadN] = btlSquad[btlSquadN].hp;
    btlSquadN++;
    btlPetIn = true;      // the training reward goes to whoever fought for it
  }
  for (int i = 0; i < PARTY_SLOTS && btlSquadN < maxCount; i++) {
    if (party.slots[i].empty() || !(mask & (1 << (i + 1))) || party.hpPct[i] == 0) continue;
    PartyMon m = party.slots[i];
    if (maxLvl && m.level > maxLvl) m.level = maxLvl;
    combatantFromParty(btlSquad[btlSquadN], m);
    btlApplyHp(btlSquad[btlSquadN], party.hpPct[i]);
    btlSquadSrc[btlSquadN] = (uint8_t)(i + 1);
    btlSquadHp0[btlSquadN] = btlSquad[btlSquadN].hp;
    btlSquadN++;
  }
  if (btlSquadN) btlYou = btlSquad[0];
}

// How many you may bring: the leader's own count in hard mode, six otherwise.
uint8_t squadCap(uint8_t idx, bool hard) {
  if (idx >= TRAINER_COUNT) return TRAINER_TEAM_MAX;
  return hard ? TRAINERS[idx].count : TRAINER_TEAM_MAX;
}

// A fight against another device. The squads are already exchanged; the host
// owns resolution and the guest renders what it is sent.
void startLinkBattle() {
  if (!lan.mineN || !lan.theirsN) return;
  // Rebuilt from lan.mine, NOT from squadMask. What we fight with has to be
  // exactly what the peer was told we have -- rebuilding from the party would
  // silently diverge if anything changed between offering and starting.
  btlSquadN = 0;
  btlSquadAt = 0;
  for (uint8_t i = 0; i < lan.mineN && i < TRAINER_TEAM_MAX; i++)
    linkMonTo(btlSquad[btlSquadN++], lan.mine[i]);
  if (!btlSquadN) return;
  btlYou = btlSquad[0];
  btlLink = true;
  btlLinkHost = lan.isHost;
  btlTrainer = -1;
  btlWild = false;
  btlHard = false;
  btlFoeAt = 0;
  btlFoeSquadN = 0;
  for (uint8_t i = 0; i < lan.theirsN && i < TRAINER_TEAM_MAX; i++)
    linkMonTo(btlFoeSquad[btlFoeSquadN++], lan.theirs[i]);
  btlFoe = btlFoeSquad[0];
  btlMyAct = 0;
  btlMsgCount = 0;
  btlOver = false;
  btlWon = false;
  btlMenu = 0;
  btlWinUntil = 0;
  btlSwapWho = -1;
  btlFaintUntil[0] = btlFaintUntil[1] = 0;
  btlEnterUntil[0] = btlEnterUntil[1] = 0;
  btlHpShown[0] = btlYou.hp;
  btlHpShown[1] = btlFoe.maxHp;
  btlSyncSprite(0, btlYou);
  btlSyncSprite(1, btlFoe);
  audioMusic(MUS_BATTLE);
  battleOpen = true;
}

void startTrainerBattle(uint8_t idx, bool hard) {
  if (idx >= TRAINER_COUNT || pet.isEgg() || pet.ceremony != CER_NONE) return;
  if (fpBlockedBySick()) return;
  btlRegion = gymRegion;   // latch the ladder: the fight, badge and next foe must all read this one
  const Trainer &tr = TRAINERS[idx];
  uint8_t top = 0;
  for (int k = 0; k < tr.count; k++)
    if (tr.team[k].level > top) top = tr.team[k].level;
  // BOTH ladders cap your level to the leader's best. Without it a L73 team
  // walks every trainer at 100% and the type chart never matters. Hard adds the
  // size cap on top, plus a smarter AI and better opposing IVs.
  buildSquad(top, hard ? tr.count : TRAINER_TEAM_MAX, squadMask);
  if (!btlSquadN) {
    if (!fitToFight()) { sfxPlay(SFX_DENY); fpShowToast(S_NEEDS_CENTER, UI_BAR_WARN); }
    return;
  }
  btlTrainer = (int8_t)idx;
  btlWild = false;
  btlHard = hard;
  btlFoeAt = 0;
  const Trainer &t = TRAINERS[idx];
  foeFromSpecies(btlFoe, t.team[0].dex, t.team[0].level, hard ? HARD_IV : EASY_IV);
  btlMsgCount = 0;
  btlOver = false;
  btlWon = false;
  btlMenu = 0;
  btlWinUntil = 0;
  btlSwapWho = -1;
  btlFaintUntil[0] = btlFaintUntil[1] = 0;
  btlEnterUntil[0] = btlEnterUntil[1] = 0;
  btlHpShown[0] = btlYou.hp;
  btlHpShown[1] = btlFoe.maxHp;
  btlSyncSprite(0, btlYou);
  btlSyncSprite(1, btlFoe);
  audioMusic(MUS_BATTLE);
  btlLungeUntil[0] = btlLungeUntil[1] = 0;
  btlHitUntil[0] = btlHitUntil[1] = 0;
  battleOpen = true;
}

// ivs: the foe's, all four. shiny and ivs come from a wild roll; a plain fight uses 20.
static bool startBattleAs(int16_t dex, uint8_t lvl, bool shiny, const uint8_t *ivs) {
  if (pet.isEgg() || pet.ceremony != CER_NONE) return false;
  if (dex < 1 || dex > DEX_COUNT) return false;
  buildSquad(0, TRAINER_TEAM_MAX, 0xFFFF);
  if (!btlSquadN) return false;
  btlTrainer = -1;    // not a gym fight, even straight after one
  btlWild = false;
  // The opponent is built through Pet so it gets the same stat formula and the
  // same learnset-driven moveset the player's creature does -- no special-cased
  // "enemy" maths that could quietly diverge.
  Pet foe;
  foe.dbgHatchAs(dex, shiny);
  foe.ivAtk = ivs ? ivs[0] : 20;
  foe.ivDef = ivs ? ivs[1] : 20;
  foe.ivSpe = ivs ? ivs[2] : 20;
  foe.ivHp = ivs ? ivs[3] : 20;
  foe.ageMinutes = (uint32_t)(lvl ? lvl - 1 : 0) * MINUTES_PER_LEVEL;
  foe.relearnFromLevel();
  {                                           // a foe that knows no attack would never fight back
    bool attacks = false;
    for (int i = 0; i < MOVE_SLOTS; i++)
      if (foe.moves[i] && foe.moves[i] < MOVE_COUNT && MOVE_TBL[foe.moves[i]].cat != MC_STATUS) attacks = true;
    if (!attacks) {
      int slot = 0;
      for (int i = 0; i < MOVE_SLOTS; i++) if (!foe.moves[i]) { slot = i; break; }
      foe.moves[slot] = MV_TACKLE;
    }
  }
  combatantFromPet(btlFoe, foe);
  btlMsgPage = 0;
  btlWildMon = PartyMon();
  btlWildMon.dex = dex;
  btlWildMon.level = foe.level();
  btlWildMon.ivAtk = foe.ivAtk; btlWildMon.ivDef = foe.ivDef; btlWildMon.ivSpe = foe.ivSpe; btlWildMon.ivHp = foe.ivHp;
  btlWildMon.shiny = shiny ? 1 : 0;
  for (int i = 0; i < MOVE_SLOTS; i++) btlWildMon.moves[i] = foe.moves[i];
  btlMsgCount = 0;
  btlOver = false;
  btlWon = false;
  btlMenu = 0;
  btlWinUntil = 0;
  btlSwapWho = -1;
  btlFaintUntil[0] = btlFaintUntil[1] = 0;
  btlEnterUntil[0] = btlEnterUntil[1] = 0;
  btlHpShown[0] = btlYou.hp;
  btlHpShown[1] = btlFoe.maxHp;
  btlSyncSprite(0, btlYou);
  btlSyncSprite(1, btlFoe);
  audioMusic(MUS_BATTLE);
  btlLungeUntil[0] = btlLungeUntil[1] = 0;
  btlHitUntil[0] = btlHitUntil[1] = 0;
  battleOpen = true;
  return true;
}

void startBattle(int16_t dex, uint8_t lvl) { startBattleAs(dex, lvl, false, nullptr); }

// ---------- wild encounters (phase 44) ----------
// The rules are in wild.h. Only a species with sprites on the card can appear.
static bool wildSpeciesOk(int16_t d) {
  return regionAvailable(regionOfDex(d)) && (!thumbs.loaded || thumbs.get(d));
}

// The Tall Grass tile. Says why and uses nothing if it cannot start.
bool startWildBattle() {
  if (pet.isEgg() || pet.ceremony != CER_NONE || pet.awaitingStarter()) { sfxPlay(SFX_DENY); return false; }
  if (pet.sleeping) { sfxPlay(SFX_DENY); fpShowToast(S_WILD_ASLEEP, UI_BAR_WARN); return false; }
  if (fpBlockedBySick()) return false;
  if (!fitToFight()) { sfxPlay(SFX_DENY); fpShowToast(S_NEEDS_CENTER, UI_BAR_WARN); return false; }
  if (!pet.wildAvailable()) {
    sfxPlay(SFX_DENY);
    fpShowToast(S_WILD_WALK_FMT, UI_BAR_WARN);
    fpToastNum = (int16_t)pet.wildStepsLeft();
    return false;
  }
  uint16_t lo = 1, hi = DEX_COUNT;   // every region with its sprite pack on the card (wildSpeciesOk filters)
  uint8_t tier = wildTierForRoll((uint8_t)random(100));
  int16_t dex = wildPickSpecies(lo, hi, tier, (uint32_t)random(100000), wildSpeciesOk);
  if (!dex) dex = wildPickSpecies(lo, hi, R_COMUN, (uint32_t)random(100000), wildSpeciesOk);
  if (!dex) dex = wildPickSpecies(lo, hi, R_EVO, (uint32_t)random(100000), wildSpeciesOk);
  if (!dex) { sfxPlay(SFX_DENY); fpShowToast(S_WILD_NONE, UI_BAR_WARN); return false; }
  uint8_t lv = pet.level(), lmin = wildLevelMin(lv), lmax = wildLevelMax(lv, MAX_LEVEL);
  uint8_t foeLv = (uint8_t)(lmin + random(lmax - lmin + 1));
  bool shiny = wildShinyForRoll((uint32_t)random(WILD_SHINY_ODDS), pet.walkRank());
  uint8_t ivs[4];
  for (uint8_t &v : ivs) {
    v = (uint8_t)(8 + random(17));              // 8..24
    if (shiny && v < WILD_SHINY_FLOOR) v = WILD_SHINY_FLOOR;
  }
  if (!startBattleAs(dex, foeLv, shiny, ivs)) { sfxPlay(SFX_DENY); return false; }
  pet.wildSpend();
  btlWild = true;
  btlSay(T(S_WILD_APPEARS), btlFoe.name);
  return true;
}

// ---------- the Pokemon trip (phase 45) ----------

static const char *tripPetName() {
  return pet.nick[0] ? pet.nick : DEX_TBL[pet.speciesId].name;
}

// The Trip tile. Says why and starts nothing if it cannot leave.
bool startTripFromMap() {
  if (pet.isEgg() || pet.ceremony != CER_NONE || pet.awaitingStarter()) { sfxPlay(SFX_DENY); return false; }
  if (pet.sleeping) { sfxPlay(SFX_DENY); fpShowToast(S_WILD_ASLEEP, UI_BAR_WARN); return false; }
  if (fpBlockedBySick()) return false;
  if (!pet.tripsLeft()) { sfxPlay(SFX_DENY); fpShowToast(S_TRIP_NONE_LEFT, UI_BAR_WARN); return false; }
  if (Pet::tripTooLate(pet.lastSeenEpoch)) { sfxPlay(SFX_DENY); fpShowToast(S_TRIP_LATE, UI_BAR_WARN); return false; }
  if (!pet.startTrip((uint32_t)random(100000))) { sfxPlay(SFX_DENY); return false; }
  sfxPlay(SFX_HEART);
  fpShowToast(S_TRIP_SET_OFF, UI_BAR_OK);
  snprintf(fpToastText, sizeof(fpToastText), T(S_TRIP_SET_OFF), tripPetName());
  return true;
}

void drawTripCallAsk() {
  gfx->fillRoundRect(94, 168, 278, 152, 16, UI_WHITE);
  gfx->drawRoundRect(94, 168, 278, 152, 16, UI_INK);
  uiTextFit(UIF_SMALL, CX, 210, T(S_TRIP_CALL_Q), UI_INK, 1, 258);
  gfx->fillRoundRect(118, 252, 100, 52, 12, UI_BAR_OK);
  uiTextFit(UIF_SMALL, 118 + 50, 284, T(S_YES), UI_WHITE, 1, 92);
  gfx->fillRoundRect(248, 252, 100, 52, 12, UI_BAR_BAD);
  uiTextFit(UIF_SMALL, 248 + 50, 284, T(S_NO), UI_WHITE, 1, 92);
}

// The story it came home with. It stays until she taps it.
void drawTripTale() {
  static const StrId A[TALE_KINDS] = { S_TALE_COINS_A, S_TALE_COINS_A, S_TALE_BALL_A, S_TALE_FRIEND_A, S_TALE_COOKIE_A, S_TALE_SEED_A, S_TALE_SOAP_A, S_TALE_GRASS_A, S_TALE_GREAT_A };
  static const StrId B[TALE_KINDS] = { S_TALE_COINS_B, S_TALE_COINS_B, S_TALE_BALL_B, S_TALE_FRIEND_B, S_TALE_COOKIE_B, S_TALE_SEED_B, S_TALE_SOAP_B, S_TALE_GRASS_B, S_TALE_GREAT_B };
  uint8_t t = pet.tripTale < TALE_KINDS ? pet.tripTale : TALE_COINS;
  gfx->fillRoundRect(63, 104, 340, 268, 18, UI_WHITE);
  gfx->drawRoundRect(63, 104, 340, 268, 18, UI_INK);
  uiTextFit(UIF_MID, CX, 142, T(S_TRIP_BACK), UI_INK, 1, 300);
  const uint8_t *th = t == TALE_FRIEND && pet.tripFriend > 0 ? thumbs.get(pet.tripFriend) : nullptr;
  if (th) drawThumb(th, CX - 40, 156, 2, false);
  else {
    const char *const *ic = t == TALE_BALL ? SPR_BALLS[0] : t == TALE_GREAT ? SPR_BALLS[1] : t == TALE_COOKIE ? SPR_FOODS[FOOD_COOKIE]
                          : t == TALE_SEED ? SPR_PLACE_SEED : t == TALE_SOAP ? SPR_CARE_SOAP : t == TALE_GRASS ? SPR_PLACE_GRASS
                          : t == TALE_FRIEND ? SPR_ICON_MISSION : SPR_ICON_COIN;
    drawMap(ic, 16, CX - 32, 164, 4, false);
  }
  char line[64];
  if (t == TALE_FRIEND) {
    int16_t f = pet.tripFriend >= 1 && pet.tripFriend <= DEX_COUNT ? pet.tripFriend : pet.speciesId;
    snprintf(line, sizeof(line), T(A[t]), tripPetName(), DEX_TBL[f].name);
  } else {
    snprintf(line, sizeof(line), T(A[t]), tripPetName());
  }
  uiTextFit(UIF_SMALL, CX, 262, line, UI_INK, 1, 306);
  if (t == TALE_COINS) snprintf(line, sizeof(line), T(B[t]), (unsigned)pet.tripCoins);
  else snprintf(line, sizeof(line), "%s", T(B[t]));
  uiTextFit(UIF_SMALL, CX, 292, line, UI_INK, 1, 306);
  uiText(UIF_TINY, CX, 340, "tap...", UI_TRACK_TEXT, 1);
}

// roll is 0..99: below the chance is a catch. Split out so the tests can choose it.
void btlThrowWith(uint8_t kind, uint8_t roll) {
  btlMenu = 0;
  if (kind >= WILD_BALL_KINDS || !pet.wildBalls[kind]) {
    sfxPlay(SFX_DENY);
    btlSay("%s", T(S_WILD_NO_BALLS));
    return;
  }
  if (party.isFull() && party.boxCount() >= BOX_SLOTS) {   // before a ball is spent
    sfxPlay(SFX_DENY);
    btlSay("%s", T(S_WILD_FULL));
    return;
  }
  pet.useBall(kind);
  uint8_t chance = wildCaptureChance(DEX_TBL[btlFoe.dex].rarity, btlFoe.hp, btlFoe.maxHp, WILD_BALL_PCT[kind], pet.walkRank());
  if (roll >= chance) {                         // it costs the turn: the foe acts
    sfxPlay(SFX_DENY);
    btlSay(T(S_WILD_ESCAPED), btlFoe.name);
    btlResolve(0);
    return;
  }
  bool toTeam = party.add(btlWildMon);
  if (!toTeam) party.boxAdd(btlWildMon);
  pet.registerCaught(btlWildMon.dex, btlWildMon.shiny);
  btlOver = true;
  btlWon = true;
  btlCommitHp();
  audioMusic(MUS_VICTORY);
  sfxPlay(SFX_MEDAL);
  btlSay(T(S_WILD_CAUGHT), btlFoe.name);
  if (!toTeam) btlSay("%s", T(S_WILD_TO_BOX));
  btlWildFind();                              // a catch finds something too
}

// The guest's whole turn: copy in what the host resolved and play the same
// animations the host is playing. It runs no battle logic at all -- that is the
// entire point of one side being authoritative (see link.h).
static void btlApplyResult() {
  if (lan.resultN < sizeof(LinkResult)) { lan.resultNew = false; return; }
  LinkResult r;
  memcpy(&r, lan.result, sizeof(r));
  lan.resultNew = false;

  // The wire says "host"/"guest"; here we are always the guest, so their fields
  // are the foe's and ours are ours.
  uint32_t now = millis();
  if (r.guestIdx < btlSquadN && r.guestIdx != btlSquadAt) {
    btlSquad[btlSquadAt] = btlYou;
    btlSquadAt = r.guestIdx;
    btlYou = btlSquad[btlSquadAt];
    btlSyncSprite(0, btlYou);
    btlLungeUntil[0] = btlHitUntil[0] = btlFaintUntil[0] = 0;
    btlEnterUntil[0] = now + BTL_ENTER_MS;
  }
  if (r.hostIdx != btlFoeAt && r.hostIdx < lan.theirsN) {
    btlFoeAt = r.hostIdx;
    linkMonTo(btlFoe, lan.theirs[btlFoeAt]);
    btlHpShown[1] = btlFoe.maxHp;
    btlSyncSprite(1, btlFoe);
    btlLungeUntil[1] = btlHitUntil[1] = btlFaintUntil[1] = 0;
    btlEnterUntil[1] = now + BTL_ENTER_MS;
  }
  btlYou.hp = r.guestHp > btlYou.maxHp ? btlYou.maxHp : r.guestHp;
  btlFoe.hp = r.hostHp > btlFoe.maxHp ? btlFoe.maxHp : r.hostHp;
  btlYou.ailment = r.guestAil;
  btlFoe.ailment = r.hostAil;

  btlMsgCount = 0;
  if (r.hostMove) btlSay(T(S_BTL_USED), btlFoe.name, MOVE_TBL[r.hostMove].name);
  if (r.guestMove) btlSay(T(S_BTL_USED), btlYou.name, MOVE_TBL[r.guestMove].name);
  if (r.guestDmg) { btlHitUntil[0] = now + BTL_HIT_MS; sfxPlay(SFX_HIT); }
  if (r.hostDmg) { btlHitUntil[1] = now + BTL_HIT_MS; sfxPlay(SFX_HIT); }
  if (btlYou.fainted()) {
    btlFaintUntil[0] = now + BTL_FAINT_MS;
    btlSay(T(S_BTL_FAINT), btlYou.name);
  }
  if (btlFoe.fainted()) {
    btlFaintUntil[1] = now + BTL_FAINT_MS;
    btlSay(T(S_BTL_FAINT), btlFoe.name);
  }
}

// Radio packets land on another task, so the guest picks them up here, once a
// frame, rather than rendering from inside an interrupt.
static void btlLinkPoll() {
  if (!btlLink) return;

  // A peer that stopped answering. Ending the fight is the only honest thing to
  // do -- there is no result coming, and pretending otherwise is the hang this
  // whole layer exists to remove.
  if (!lan.live() && !btlOver) {
    btlOver = true;
    btlWon = false;
    audioMusic(MUS_NONE);
    btlMsgCount = 0;
    btlSay("%s", T(S_LAN_GONE));
    return;
  }

  if (btlLinkHost) {
    // Our own action was latched when it was tapped; theirs arrives whenever
    // the radio manages it. Whichever is second sets the turn going.
    if (btlMyAct && lan.hasPeerAct() && !btlOver && !btlMsgCount &&
        btlSwapWho < 0) {
      uint8_t act = btlMyAct;
      btlMyAct = 0;
      if (LINK_ACT_IS_SWITCH(act)) btlSwitchTo(LINK_ACT_SLOT(act));
      else btlResolve(btlYou.moves[LINK_ACT_SLOT(act) % MOVE_SLOTS]);
    }
    return;
  }

  if (lan.resultNew) btlApplyResult();
  if (lan.state == LINK_DONE && !btlOver) {
    btlOver = true;
    btlWon = lan.youWon;
    audioMusic(btlWon ? MUS_VICTORY : MUS_NONE);
    if (btlWon) sfxPlay(SFX_VICTORY);
    btlSay("%s", btlWon ? T(S_BTL_WIN) : T(S_BTL_LOSE));
  }
}

// Packs the outcome for the guest. Only the host ever calls this.
static void btlShipResult(uint8_t yourMove, uint8_t theirMove,
                          uint16_t hp0You, uint16_t hp0Foe) {
  LinkResult r = {};
  r.hostHp = btlYou.hp;   r.guestHp = btlFoe.hp;
  r.hostAil = btlYou.ailment; r.guestAil = btlFoe.ailment;
  r.hostMove = yourMove;  r.guestMove = theirMove;
  r.hostDmg = (hp0You > btlYou.hp) ? hp0You - btlYou.hp : 0;
  r.guestDmg = (hp0Foe > btlFoe.hp) ? hp0Foe - btlFoe.hp : 0;
  r.hostIdx = btlSquadAt; r.guestIdx = btlFoeAt;
  if (btlYou.fainted() || btlFoe.fainted()) r.flags |= 0x04;
  lan.sendResult((const uint8_t *)&r, (uint8_t)sizeof(r));
}

// One exchange: both sides act in speed order, then burn/poison chip.
static void btlResolve(uint8_t yourMove) {
  TurnLog lg;
  // Against another device the opponent's move comes off the wire, never from
  // the AI -- and the host is the only side that runs this at all.
  uint8_t foeMove;
  bool foeSwitched = false;
  uint32_t now = millis();
  if (btlLink) {
    // Off the wire, never from the AI. A switch is carried in the same message
    // as a move, and like our own switch it costs the turn: they change, we act.
    uint8_t act = lan.pendingAct;
    if (LINK_ACT_IS_SWITCH(act)) {
      uint8_t to = LINK_ACT_SLOT(act);
      if (to < btlFoeSquadN && to != btlFoeAt && !btlFoeSquad[to].fainted()) {
        btlFoeSquad[btlFoeAt] = btlFoe;     // remember how battered it was
        btlFoeAt = to;
        btlFoe = btlFoeSquad[to];
        btlHpShown[1] = btlFoe.hp;
        btlSyncSprite(1, btlFoe);
        btlLungeUntil[1] = btlHitUntil[1] = btlFaintUntil[1] = 0;
        btlEnterUntil[1] = now + BTL_ENTER_MS;
        btlSay(T(S_BTL_SENDS), lan.peerName, btlFoe.name);
        foeSwitched = true;
      }
      foeMove = 0;
    } else {
      foeMove = btlFoe.moves[LINK_ACT_SLOT(act) % MOVE_SLOTS];
    }
    lan.pendingAct = 0;
  } else {
    foeMove = aiChooseMove(btlFoe, btlYou, btlHard);
  }
  (void)foeSwitched;

  bool youFirst = battleMovesFirst(btlYou, yourMove, btlFoe, foeMove);
  Combatant *a = youFirst ? &btlYou : &btlFoe;
  Combatant *b = youFirst ? &btlFoe : &btlYou;
  uint8_t ma = youFirst ? yourMove : foeMove;
  uint8_t mb = youFirst ? foeMove : yourMove;

  uint16_t hp0You = btlYou.hp, hp0Foe = btlFoe.hp;
  battleAct(*a, *b, ma, lg);
  btlNarrate(*a, *b, lg);
  if (lg.damage && !lg.hurtSelf) btlLungeUntil[a == &btlYou ? 0 : 1] = now + BTL_LUNGE_MS;
  if (!b->fainted()) {
    battleAct(*b, *a, mb, lg);
    btlNarrate(*b, *a, lg);
    if (lg.damage && !lg.hurtSelf)
      btlLungeUntil[b == &btlYou ? 0 : 1] = now + BTL_LUNGE_MS + BTL_LUNGE_MS;
  }
  // whoever actually lost health flinches, whichever side dealt it
  if (btlYou.hp < hp0You) btlHitUntil[0] = now + BTL_HIT_MS;
  if (btlFoe.hp < hp0Foe) btlHitUntil[1] = now + BTL_HIT_MS;
  if (btlLink && btlLinkHost) btlShipResult(yourMove, foeMove, hp0You, hp0Foe);
  if (!btlYou.fainted() && !btlFoe.fainted()) {
    battleEndTurn(btlYou, lg);
    if (lg.damage) btlNarrate(btlYou, btlYou, lg);
    battleEndTurn(btlFoe, lg);
    if (lg.damage) btlNarrate(btlFoe, btlFoe, lg);
  }
  // Someone went down. The replacement is NOT swapped in here -- that made the
  // change instant and read as a jump cut. Flag it, let the sprite drop out of
  // frame, and swap when the player dismisses the message.
  if (btlFoe.fainted() && btlLink && btlFoeAt + 1 < btlFoeSquadN) {
    btlFaintUntil[1] = millis() + BTL_FAINT_MS;
    btlSwapWho = 1;
    return;
  }
  if (btlFoe.fainted() && btlTrainer >= 0 && btlFoeAt + 1 < BTL_TRAINERS[btlTrainer].count) {
    btlFaintUntil[1] = millis() + BTL_FAINT_MS;
    btlSwapWho = 1;
    return;
  }
  if (btlYou.fainted() && btlSquadAt + 1 < btlSquadN) {
    btlFaintUntil[0] = millis() + BTL_FAINT_MS;
    btlSwapWho = 0;
    return;
  }
  if (btlFoe.fainted() || btlYou.fainted()) {
    btlOver = true;
    btlWon = btlFoe.fainted();
    btlCommitHp();
    btlNewBadge = false;
    btlTrainGain = 0;
    if (btlWon && btlTrainer >= 0 && !pet.hasBadge(btlRegion, btlTrainer, btlHard)) {
      pet.winBadge(btlRegion, btlTrainer, btlHard);
      btlNewBadge = true;
    }
    // A badge and nothing else made the ladder a one-way checklist. A win now
    // trains the creature that fought for it -- so a leader you can already
    // beat is worth returning to. It goes to the LIVE pet only: banked members
    // are frozen at the level and training they were banked with, and battling
    // already costs the live pet energy, which is what rate-limits the grind
    // without needing a cooldown.
    if (btlWon && btlTrainer >= 0 && btlPetIn) {
      // Later leaders are worth more, and hard mode is worth roughly double.
      uint8_t amt = (btlHard ? 6 + random(5) : 3 + random(3)) + btlTrainer / 3;
      btlTrainGain = pet.rewardTraining(amt, btlTrainWhich);
    }
    audioMusic(btlWon ? MUS_VICTORY : MUS_NONE);
    if (btlWon) sfxPlay(SFX_VICTORY);
    // Tell the peer before anything else: if we stop here without sending, the
    // other device sits on a battle that will never take another turn.
    if (btlLink && btlLinkHost) lan.sendEnd(btlWon);
    if (btlLink) { btlSay("%s", btlWon ? T(S_BTL_WIN) : T(S_BTL_LOSE)); return; }
    if (btlWon && btlTrainer >= 0) { btlWinUntil = millis() + 60000; return; }
    btlSay("%s", btlWon ? T(S_BTL_WIN) : T(S_BTL_LOSE));
    if (btlWon && btlWild) btlWildFind();     // won by knocking it out
  }
}

static void btlHpBar(int x, int y, int w, const Combatant &c, uint16_t shown) {
  int fw = c.maxHp ? (w - 4) * shown / c.maxHp : 0;
  uint16_t col = (shown * 2 > c.maxHp) ? UI_BAR_OK
                 : (shown * 4 > c.maxHp) ? UI_BAR_WARN : UI_BAR_BAD;
  gfx->fillRoundRect(x, y, w, 14, 4, UI_TRACK_TEXT);
  if (fw > 0) gfx->fillRoundRect(x + 2, y + 2, fw, 10, 3, col);
  gfx->drawRoundRect(x, y, w, 14, 4, UI_INK);
}

static void btlSide(int tx, int ty, int sx, int sy, const Combatant &c, uint8_t who) {
  // the scenes are busy, so the name and bar sit on their own plate rather
  // than fighting the artwork for contrast
  // Plate is 190 wide; rows: name+level, HP bar, then numbers/status (both
  // sides show numeric HP).
  int ph = 68;
  gfx->fillRoundRect(tx - 8, ty - 8, 190, ph, 8, UI_BG_DAY);
  gfx->drawRoundRect(tx - 8, ty - 8, 190, ph, 8, UI_INK);
  char l[28];
  snprintf(l, sizeof(l), "%s Lv.%u", c.name, c.level);
  uiTextFit(UIF_TINY, tx, ty + 12, l, UI_INK, 0, 174);
  uiText(UIF_TINY, tx, ty + 32, "HP", UI_BAR_WARN, 0);
  btlHpBar(tx + 26, ty + 20, 148, c, btlHpShown[who]);
  char hp[16];
  snprintf(hp, sizeof(hp), "%u/%u", btlHpShown[who], c.maxHp);
  uiText(UIF_TINY, tx + 174, ty + 52, hp, UI_INK, 2);
  if (c.ailment != AIL_NONE) {   // a status is the thing you most need to see
    static const StrId AIL_STR[] = { S_AIL_PARA, S_AIL_PARA, S_AIL_BURN, S_AIL_POISON,
                                     S_AIL_SLEEP, S_AIL_FREEZE, S_AIL_CONFUSE };
    uiText(UIF_TINY, tx, ty + 52, T(AIL_STR[c.ailment]), UI_BAR_BAD, 0);
  }
  // a platform under each creature, so they stand in the scene rather than
  // floating over it
  uint32_t now = millis();
  int ox = 0, oy = 0;
  bool flash = false;
  if (timeOn(now, btlFaintUntil[who])) {          // sinks out of frame as it faints
    uint32_t left = btlFaintUntil[who] - now;
    oy += (int)((BTL_FAINT_MS - left) * 70 / BTL_FAINT_MS);
  } else if (c.fainted() && btlSwapWho == (int8_t)who) {
    return;                                // gone, waiting to be replaced
  }
  if (timeOn(now, btlEnterUntil[who])) {          // and the next one rises into place
    uint32_t left = btlEnterUntil[who] - now;
    oy += (int)(left * 70 / BTL_ENTER_MS);
  }
  if (timeOn(now, btlLungeUntil[who])) {          // lean in, then back out
    uint32_t left = btlLungeUntil[who] - now;
    int amt = (int)(left > BTL_LUNGE_MS / 2 ? BTL_LUNGE_MS - left : left) * 22 / (BTL_LUNGE_MS / 2);
    ox = who == 0 ? amt : -amt;            // you lunge right, the foe lunges left
    oy = who == 0 ? -amt / 2 : amt / 2;
  }
  if (timeOn(now, btlHitUntil[who])) {
    uint32_t left = btlHitUntil[who] - now;
    ox += ((left / 50) % 2) ? 5 : -5;      // jitter
  }

  // Real PMD playback when the sprite streamed: attack while lunging, hurt
  // while flinching, idle otherwise. `has()` guards every one, because not
  // every species ships every action -- falling through to idle, and to the
  // flat thumbnail if the sprite is missing entirely (no SD).
  if (btlPmd[who].loaded) {
    uint8_t act = PMD_IDLE;
    bool loop = true;
    uint32_t t = now;
    if (timeOn(now, btlHitUntil[who]) && btlPmd[who].has(PMD_HURT)) {
      act = PMD_HURT; loop = false; t = now - (btlHitUntil[who] - BTL_HIT_MS);
    } else if (timeOn(now, btlLungeUntil[who]) && btlPmd[who].has(PMD_ATTACK)) {
      act = PMD_ATTACK; loop = false; t = now - (btlLungeUntil[who] - BTL_LUNGE_MS);
    }
    drawPmdActM(btlPmd[who], act, sx + 24 + ox, sy + 78 + oy, t, loop, false, 4);
    return;
  }
  const uint8_t *th = thumbs.get(c.dex);
  if (!th) return;
  if (timeOn(now, btlHitUntil[who])) flash = ((btlHitUntil[who] - now) / 60) % 2 == 0;
  drawThumb(th, sx + ox, sy + oy, 3, flash);
}

// Bars drain rather than snap: a hit that removes half your health should be
// visible as it happens, not as a value that was already different.
static void btlEaseBars() {
  const uint16_t real[2] = { btlYou.hp, btlFoe.hp };
  for (int i = 0; i < 2; i++) {
    int diff = (int)real[i] - (int)btlHpShown[i];
    if (!diff) continue;
    int step = diff / 5;
    if (!step) step = diff > 0 ? 1 : -1;
    btlHpShown[i] = (uint16_t)((int)btlHpShown[i] + step);
  }
}

// The moment the ladder builds toward. It used to be one more line in the same
// message box as "It's super effective!", with the badge awarded silently.
void renderWin() {
  const Trainer &t = BTL_TRAINERS[btlTrainer];
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);

  uiTextFit(UIF_BIG, CX, 75, T(S_BTL_WIN), UI_BAR_WARN, 1, 300);

  char l[40];
  snprintf(l, sizeof(l), T(S_BTL_BEAT), t.name);
  uiTextFit(UIF_SMALL, CX, 110, l, UI_INK, 1, 330);

  // the badge, large, with the hard-mode halo if that is how it was won
  if (btlTrainer < TRAINER_GYMS) {
    int by = 190;
    if (btlHard) {
      for (int r = 62; r >= 56; r--) gfx->drawCircle(CX, by, r, r % 2 ? 0xFEA0 : 0xFF60);
    }
    const BadgeArt *a = badgeArtFor(btlRegion, btlTrainer);
    if (a) {
      for (int r = 0; r < BADGE_PX; r++)
        for (int c = 0; c < BADGE_PX; c++) {
          uint8_t v = a->idx[r * BADGE_PX + c];
          if (v == 0xFF) continue;
          // 3x, so it reads as a prize rather than a list entry
          gfx->fillRect(CX - BADGE_PX * 3 / 2 + c * 3, by - BADGE_PX * 3 / 2 + r * 3,
                        3, 3, a->pal[v]);
        }
    } else {
      // This region has no badge art. Say so with a plain medal in the leader's
      // type colour rather than borrowing another region's badge.
      const Trainer &tr = TRAINER_SETS[btlRegion % GYM_REGIONS].list[btlTrainer];
      gfx->fillCircle(CX, by, 26, typeColor(tr.type));
      gfx->drawCircle(CX, by, 26, UI_INK);
      char n[4];
      snprintf(n, sizeof(n), "%u", (unsigned)(btlTrainer + 1));
      uiText(UIF_BIG, CX, by + 10, n, typeColorIsLight(tr.type) ? UI_INK : UI_WHITE, 1);
    }
    if (btlNewBadge) {
      uiTextFit(UIF_SMALL, CX, 300, T(S_BTL_NEWBADGE), UI_BAR_OK, 1, 300);
    }
  }
  snprintf(l, sizeof(l), T(S_BADGES_FMT), pet.badgeCountIn(btlRegion, btlHard));
  uiTextFit(UIF_SMALL, CX, 330, l, UI_INK, 1, 300);

  // what the win was worth beyond the badge
  if (btlTrainGain) {
    static const StrId NAMES[3] = { S_TR_ATK, S_TR_DEF, S_TR_SPE };
    snprintf(l, sizeof(l), T(S_WIN_TRAIN_FMT),
             T(NAMES[btlTrainWhich % 3]), btlTrainGain);
    uiTextFit(UIF_SMALL, CX, 358, l, UI_BAR_OK, 1, 280);
  } else if (btlPetIn && btlTrainer >= 0) {
    uiTextFit(UIF_TINY, CX, 358, T(S_WIN_MAXED), UI_TRACK_TEXT, 1, 300);
  }

  uiText(UIF_SMALL, CX, 394, T(S_BACK), UI_TRACK_TEXT, 1);
  gfx->flush();
}

void renderBattle() {
  if (btlWinUntil) { renderWin(); return; }
  if (btlMenu == 5) {                     // waiting for a swing: no ball is spent if it never comes
    if (gMotion.takeSwing()) btlThrowWith(btlSwingKind, (uint8_t)random(100));
    else if (timeUp(millis(), btlSwingUntil)) btlMenu = 4;
  }
  btlEaseBars();
  gfx->fillScreen(RGB565_BLACK);
  drawBattleBack();
  // the lower band stays flat so the move grid and the HP text keep their
  // contrast against it
  gfx->fillRect(0, 254, 466, 212, UI_BG_DAY);

  // x=82 not 58: at y=60 the round bezel starts around x=77, and a longer
  // name like BLASTOISE was losing its first characters off the edge
  btlSide(82, 82, 300, 62, btlFoe, 1);    // foe reads top-left, sprite top-right
  btlSide(250, 190, 76, 168, btlYou, 0);  // you read bottom-right, sprite bottom-left

  // Waiting on the other device. Without this the screen is identical to the
  // one where it is your turn, so a tap that has been sent and a tap that was
  // never registered look exactly the same.
  bool lanWait = btlLink && !btlOver &&
                 (btlLinkHost ? (btlMyAct && !lan.hasPeerAct())
                              : (lan.state == LINK_WAITING));
  if (lanWait && !btlMsgCount) {
    gfx->fillRoundRect(BTL_GRID_X, BTL_GRID_Y, 328, BTL_CELL_H * 2 + 14, 12, UI_WHITE);
    gfx->drawRoundRect(BTL_GRID_X, BTL_GRID_Y, 328, BTL_CELL_H * 2 + 14, 12, UI_INK);
    uiTextFit(UIF_SMALL, CX, BTL_GRID_Y + 56, T(S_LAN_WAITFOE), UI_TRACK_TEXT, 1, 300);
  } else if (btlMsgCount) {            // narration takes over the menu area
    // box is 6 px taller than the move grid so four 16 px lines plus "tap..." fit
    gfx->fillRoundRect(BTL_GRID_X, BTL_GRID_Y, 328, BTL_CELL_H * 2 + 14, 12, UI_WHITE);
    gfx->drawRoundRect(BTL_GRID_X, BTL_GRID_Y, 328, BTL_CELL_H * 2 + 14, 12, UI_INK);
    // Up to 4 lines a page. A turn can say more than that (your move, the foe's reply,
    // effects), and the lines past the 4th used to be dropped, so a foe's whole turn
    // could go unseen. A tap now turns the page before it clears the narration.
    uint8_t pages = (uint8_t)((btlMsgCount + 3) / 4);
    uint8_t pg = btlMsgPage < pages ? btlMsgPage : (uint8_t)(pages - 1);
    for (uint8_t i = 0; i < 4 && pg * 4 + i < btlMsgCount; i++)
      uiTextFit(UIF_TINY, CX, BTL_GRID_Y + 20 + i * 18, btlMsg[pg * 4 + i], UI_INK, 1, 310);
    if (pages > 1) {
      char pn[12];
      snprintf(pn, sizeof(pn), "tap... %u/%u", (unsigned)(pg + 1), (unsigned)pages);
      uiText(UIF_TINY, CX, BTL_GRID_Y + 92, pn, UI_TRACK_TEXT, 1);
    } else {
      uiText(UIF_TINY, CX, BTL_GRID_Y + 92, "tap...", UI_TRACK_TEXT, 1);
    }
  } else if (btlMenu == 0) {
    // FIGHT across the top, then POKEMON and RUN side by side. Three full-width
    // rows do not fit: the panel is round, and at that depth the chord is only
    // ~250 px. The lower two reuse the move grid's cells, so they inherit its
    // padded hit areas -- which is what made POKEMON hard to press before.
    if (btlWild) {                        // a wild fight: the top row is shared with the balls
      const char *top[2] = { T(S_FIGHT), T(S_BTL_BALLS) };
      for (int i = 0; i < 2; i++) {
        int x = BTL_CELL_X(i), y = BTL_CELL_Y(i);
        gfx->fillRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, UI_BG_DAY);
        gfx->drawRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, UI_INK);
        uiTextFit(UIF_SMALL, x + BTL_CELL_W / 2, y + 28, top[i], UI_INK, 1, BTL_CELL_W - 12);
      }
    } else {                              // a trainer or a link: FIGHT and ITEM (the potions)
      const char *top[2] = { T(S_FIGHT), T(S_BTL_ITEM) };
      for (int i = 0; i < 2; i++) {
        const bool off = i == 1 && btlLink;  // not over the link: the protocol carries moves and switches only
        int x = BTL_CELL_X(i), y = BTL_CELL_Y(i);
        gfx->fillRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, off ? UI_TRACK_TEXT : UI_BG_DAY);
        gfx->drawRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, off ? 0x8410 : UI_INK);
        uiTextFit(UIF_SMALL, x + BTL_CELL_W / 2, y + 28, top[i], off ? 0x8410 : UI_INK, 1, BTL_CELL_W - 12);
      }
    }
    const char *low[2] = { T(S_BTL_SWITCH), T(S_BTL_RUN) };
    for (int i = 0; i < 2; i++) {
      int x = BTL_CELL_X(i + 2), y = BTL_CELL_Y(i + 2);
      gfx->fillRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, UI_TRACK_TEXT);
      gfx->drawRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, UI_INK);
      uiTextFit(UIF_SMALL, x + BTL_CELL_W / 2, y + 28, low[i], UI_INK, 1, BTL_CELL_W - 12);
    }
  } else if (btlMenu == 6) {             // which potion
    if (btlWild) drawBtlBar2(T(S_BTL_BALLS)); else drawBtlBack();
    static const StrId POT_NAME[POTION_KINDS] = { S_POTION, S_POTION_SUPER, S_POTION_HYPER };
    for (uint8_t i = 0; i < POTION_KINDS; i++) {
      int x = BTL_CELL_X(i), y = BTL_CELL_Y(i);
      bool have = pet.potions[i] > 0;
      gfx->fillRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, have ? UI_BG_DAY : UI_TRACK_TEXT);
      gfx->drawRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, have ? UI_INK : 0x8410);
      drawMap(SPR_POTIONS[i], 16, x + 4, y + 6, 2, false);
      char c[12];
      snprintf(c, sizeof(c), "x%u  +%u", (unsigned)pet.potions[i], (unsigned)POTION_HEAL[i]);
      uiTextFit(UIF_TINY, x + 40, y + 19, T(POT_NAME[i]), have ? UI_INK : 0x8410, 0, BTL_CELL_W - 46);
      uiText(UIF_TINY, x + 40, y + 37, c, have ? UI_INK : 0x8410, 0);
    }
  } else if (btlMenu == 4) {             // which ball
    drawBtlBar2(T(S_BTL_POTIONS));
    static const StrId BALL_NAME[WILD_BALL_KINDS] = { S_BALL_POKE, S_BALL_GREAT, S_BALL_ULTRA, S_BALL_MASTER };
    for (uint8_t i = 0; i < WILD_BALL_KINDS; i++) {
      int x = BTL_CELL_X(i), y = BTL_CELL_Y(i);
      bool have = pet.wildBalls[i] > 0;
      gfx->fillRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, have ? UI_BG_DAY : UI_TRACK_TEXT);
      gfx->drawRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, have ? UI_INK : 0x8410);
      drawMap(SPR_BALLS[i], 16, x + 4, y + 6, 2, false);
      char c[8];
      snprintf(c, sizeof(c), "x%u", (unsigned)pet.wildBalls[i]);
      uiTextFit(UIF_TINY, x + 40, y + 19, T(BALL_NAME[i]), have ? UI_INK : 0x8410, 0, BTL_CELL_W - 46);
      uiText(UIF_TINY, x + 40, y + 37, c, have ? UI_INK : 0x8410, 0);
    }
  } else if (btlMenu == 5) {             // the swing window
    gfx->fillRoundRect(BTL_GRID_X, BTL_GRID_Y, 328, BTL_CELL_H * 2 + 14, 12, UI_WHITE);
    gfx->drawRoundRect(BTL_GRID_X, BTL_GRID_Y, 328, BTL_CELL_H * 2 + 14, 12, UI_INK);
    drawMap(SPR_BALLS[btlSwingKind < WILD_BALL_KINDS ? btlSwingKind : 0], 16, BTL_GRID_X + 18, BTL_GRID_Y + 12, 3, false);
    uiTextFit(UIF_SMALL, BTL_GRID_X + 200, BTL_GRID_Y + 38, T(S_SWING_THROW), UI_INK, 1, 230);
    uiTextFit(UIF_SMALL, BTL_GRID_X + 200, BTL_GRID_Y + 64, T(S_SWING_OR_TAP), UI_TRACK_TEXT, 1, 230);
    uint32_t nowS = millis(), leftS = timeOn(nowS, btlSwingUntil) ? btlSwingUntil - nowS : 0;
    gfx->fillRoundRect(BTL_GRID_X + 24, BTL_GRID_Y + 86, 280, 8, 4, UI_TRACK_TEXT);
    if (leftS > 60) gfx->fillRoundRect(BTL_GRID_X + 24, BTL_GRID_Y + 86, (int)(280UL * (leftS > 3000 ? 3000 : leftS) / 3000), 8, 4, UI_BAR_OK);
  } else if (btlMenu == 3) {
    gfx->fillRoundRect(BTL_GRID_X, BTL_GRID_Y, 328, BTL_CELL_H, 10, UI_BG_DAY);
    gfx->drawRoundRect(BTL_GRID_X, BTL_GRID_Y, 328, BTL_CELL_H, 10, UI_INK);
    char q[24];
    snprintf(q, sizeof(q), "%s?", T(S_BTL_RUN));
    uiText(UIF_SMALL, CX, BTL_GRID_Y + 28, q, UI_INK, 1);
    const char *yn[2] = { T(S_YES), T(S_NO) };
    for (int i = 0; i < 2; i++) {
      int x = BTL_CELL_X(i + 2), y = BTL_CELL_Y(i + 2);
      gfx->fillRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, i ? UI_BAR_OK : UI_BAR_BAD);
      gfx->drawRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, UI_INK);
      uiTextFit(UIF_SMALL, x + BTL_CELL_W / 2, y + 28, yn[i], UI_INK, 1, BTL_CELL_W - 12);
    }
  } else if (btlMenu == 2) {
    // who to bring on instead: the whole bench (not the one already out); a fainted one is inert.
    // No back bar here: its space is the third row, and BACK is the sixth cell.
    uint8_t bench[BTL_BENCH_MAX];
    const uint8_t nb = btlBench(bench);
    const char *sn[BTL_BENCH_MAX]; int sw[BTL_BENCH_MAX];
    for (uint8_t c = 0; c < nb; c++) { sn[c] = btlSquad[bench[c]].name; sw[c] = BTL_BENCH_W - 20; }
    const UiFont &swFont = uiFitAll(UIF_SMALL, sn, sw, nb);   // one size for every name in the grid
    for (uint8_t c = 0; c < nb; c++) {
      int x = BTL_BENCH_X(c), y = BTL_BENCH_Y(c);
      const Combatant &m = btlSquad[bench[c]];
      bool usable = !m.fainted();
      gfx->fillRoundRect(x, y, BTL_BENCH_W, BTL_BENCH_H, 10, usable ? UI_BG_DAY : UI_TRACK_TEXT);
      gfx->drawRoundRect(x, y, BTL_BENCH_W, BTL_BENCH_H, 10, usable ? UI_INK : 0x8410);
      uint16_t tc = usable ? UI_INK : 0x8410;
      uiText(swFont, x + 10, y + 19, m.name, tc, 0);
      char hp[20];
      snprintf(hp, sizeof(hp), "%u/%u", m.hp, m.maxHp);
      uiText(UIF_TINY, x + 10, y + 38, hp, tc, 0);
    }
    {
      const int x = BTL_BENCH_X(BTL_BENCH_BACK), y = BTL_BENCH_Y(BTL_BENCH_BACK);
      gfx->fillRoundRect(x, y, BTL_BENCH_W, BTL_BENCH_H, 10, UI_TRACK_TEXT);
      gfx->drawRoundRect(x, y, BTL_BENCH_W, BTL_BENCH_H, 10, UI_INK);
      uiTextFit(UIF_SMALL, x + BTL_BENCH_W / 2, y + 28, T(S_BTL_BACK), UI_INK, 1, BTL_BENCH_W - 12);
    }
  } else {
    drawBtlBack();
    const char *mn[MOVE_SLOTS]; int mw[MOVE_SLOTS]; int mnN = 0;
    for (int i = 0; i < MOVE_SLOTS; i++)
      if (btlYou.moves[i]) { mn[mnN] = MOVE_TBL[btlYou.moves[i]].name; mw[mnN++] = BTL_CELL_W - 20; }
    const UiFont &mvFont = uiFitAll(UIF_SMALL, mn, mw, mnN);   // one size for every move in the grid
    for (int i = 0; i < MOVE_SLOTS; i++) {
      int x = BTL_CELL_X(i), y = BTL_CELL_Y(i);
      uint8_t mv = btlYou.moves[i];
      gfx->fillRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, mv ? UI_BG_DAY : UI_TRACK_TEXT);
      gfx->drawRoundRect(x, y, BTL_CELL_W, BTL_CELL_H, 10, UI_INK);
      if (!mv) continue;
      uiText(mvFont, x + 10, y + 19, MOVE_TBL[mv].name, UI_INK, 0);
      // Same chip as the move list: in a fight the type IS the decision.
      int cw = drawTypeChip(x + 10, y + 23, MOVE_TBL[mv].type);
      if (hasStab(btlYou.dex, MOVE_TBL[mv].type) &&
          MOVE_TBL[mv].cat != MC_STATUS) {
        uiText(UIF_TINY, x + 10 + cw + 4, y + 38, "+", DEX_TBL[btlYou.dex].accent, 0);
      }
    }
  }
  gfx->flush();
}

// Brings on the flagged replacement and starts its entrance.
static void btlDoSwap() {
  uint32_t now = millis();
  if (btlSwapWho == 1 && btlLink) {
    btlFoeSquad[btlFoeAt] = btlFoe;
    // the next one still standing, not simply the next index
    uint8_t nxt = btlFoeAt;
    while (++nxt < btlFoeSquadN && btlFoeSquad[nxt].fainted()) {}
    if (nxt >= btlFoeSquadN) { btlSwapWho = -1; return; }
    btlFoeAt = nxt;
    btlFoe = btlFoeSquad[btlFoeAt];
    btlHpShown[1] = btlFoe.hp;
    btlSyncSprite(1, btlFoe);
    btlLungeUntil[1] = btlHitUntil[1] = btlFaintUntil[1] = 0;
    btlEnterUntil[1] = now + BTL_ENTER_MS;
    btlSay(T(S_BTL_SENDS), lan.peerName, btlFoe.name);
  } else if (btlSwapWho == 1) {
    const Trainer &t = BTL_TRAINERS[btlTrainer];
    btlFoeAt++;
    foeFromSpecies(btlFoe, t.team[btlFoeAt].dex, t.team[btlFoeAt].level,
                   btlHard ? HARD_IV : EASY_IV);
    btlHpShown[1] = btlFoe.maxHp;
    btlSyncSprite(1, btlFoe);
    btlLungeUntil[1] = btlHitUntil[1] = btlFaintUntil[1] = 0;
    btlEnterUntil[1] = now + BTL_ENTER_MS;
    btlSay(T(S_BTL_SENDS), t.name, btlFoe.name);
  } else if (btlSwapWho == 0) {
    btlSquad[btlSquadAt] = btlYou;     // remember how battered it was
    btlSquadAt++;
    btlYou = btlSquad[btlSquadAt];
    btlHpShown[0] = btlYou.hp;
    btlSyncSprite(0, btlYou);
    btlLungeUntil[0] = btlHitUntil[0] = btlFaintUntil[0] = 0;
    btlEnterUntil[0] = now + BTL_ENTER_MS;
    btlSay(T(S_BTL_GO), btlYou.name);
  }
  btlSwapWho = -1;
}

// Switching spends your turn: the opponent still acts. That is what stops it
// being a free look at the matchup every round.
static void btlSwitchTo(uint8_t i) {
  if (i >= btlSquadN || i == btlSquadAt) return;
  btlSquad[btlSquadAt] = btlYou;
  btlSquadAt = i;
  btlYou = btlSquad[i];
  btlHpShown[0] = btlYou.hp;
  btlSyncSprite(0, btlYou);
  btlLungeUntil[0] = btlHitUntil[0] = btlFaintUntil[0] = 0;
  btlEnterUntil[0] = millis() + BTL_ENTER_MS;
  btlMenu = 0;
  btlSay(T(S_BTL_GO), btlYou.name);
  btlResolve(0);          // move 0 = no attack, so only the foe acts
}

int btlCellIndexAt(int16_t x, int16_t y) {
  for (int i = 0; i < 4; i++)
    if (btlCellHit(i, x, y)) return i;
  return -1;
}

// The way out of the move and switch screens. Without it the only exits were
// choosing something or leaving the fight entirely.
static void drawBtlBack() {
  gfx->fillRoundRect(BTL_BACK_X, BTL_BACK_Y, BTL_BACK_W, BTL_BACK_H, 11, UI_TRACK_TEXT);
  gfx->drawRoundRect(BTL_BACK_X, BTL_BACK_Y, BTL_BACK_W, BTL_BACK_H, 11, UI_INK);
  uiText(UIF_SMALL, CX, BTL_BACK_Y + 28, T(S_BACK), UI_INK, 1);
}

// The back bar split in two: [left][BACK], for flipping between the balls and the
// potions in a wild fight. Wider than BACK alone (the chord at y 428 allows ~254 px).
#define BTL_BAR2_W 121
#define BTL_BAR2_GAP 8
#define BTL_BAR2_X (233 - BTL_BAR2_W - BTL_BAR2_GAP / 2)
static void drawBtlBar2(const char *left) {
  const int rx = BTL_BAR2_X + BTL_BAR2_W + BTL_BAR2_GAP;
  gfx->fillRoundRect(BTL_BAR2_X, BTL_BACK_Y, BTL_BAR2_W, BTL_BACK_H, 11, UI_BG_DAY);
  gfx->drawRoundRect(BTL_BAR2_X, BTL_BACK_Y, BTL_BAR2_W, BTL_BACK_H, 11, UI_INK);
  uiTextFit(UIF_SMALL, BTL_BAR2_X + BTL_BAR2_W / 2, BTL_BACK_Y + 28, left, UI_INK, 1, BTL_BAR2_W - 10);
  gfx->fillRoundRect(rx, BTL_BACK_Y, BTL_BAR2_W, BTL_BACK_H, 11, UI_TRACK_TEXT);
  gfx->drawRoundRect(rx, BTL_BACK_Y, BTL_BAR2_W, BTL_BACK_H, 11, UI_INK);
  uiTextFit(UIF_SMALL, rx + BTL_BAR2_W / 2, BTL_BACK_Y + 28, T(S_BTL_BACK), UI_INK, 1, BTL_BAR2_W - 10);   // "BACK", not "tap: back": it is a button here
}
// 1 the left button, 2 BACK, 0 neither
static uint8_t btlBar2Tap(int16_t x, int16_t y) {
  if (y < BTL_BACK_Y - BTL_HIT_PAD || y > BTL_BACK_Y + BTL_BACK_H + BTL_HIT_PAD) return 0;
  if (x >= BTL_BAR2_X - BTL_HIT_PAD && x < BTL_BAR2_X + BTL_BAR2_W + BTL_BAR2_GAP / 2) return 1;
  if (x >= BTL_BAR2_X + BTL_BAR2_W + BTL_BAR2_GAP / 2 && x <= BTL_BAR2_X + 2 * BTL_BAR2_W + BTL_BAR2_GAP + BTL_HIT_PAD) return 2;
  return 0;
}

// A potion on whoever is fighting. It costs the turn, like a ball: the foe acts.
void btlUsePotion(uint8_t kind) {
  if (kind >= POTION_KINDS || !pet.potions[kind] || btlLink) { sfxPlay(SFX_DENY); return; }
  if (btlYou.fainted() || btlYou.hp >= btlYou.maxHp) {
    sfxPlay(SFX_DENY);
    btlSay(T(S_POTION_FULL_FMT), btlYou.name);
    btlMenu = 0;
    return;
  }
  const uint16_t before = btlYou.hp;
  uint32_t hp = (uint32_t)btlYou.hp + POTION_HEAL[kind];
  btlYou.hp = (uint16_t)(hp > btlYou.maxHp ? btlYou.maxHp : hp);   // the bar eases up to it
  pet.usePotion(kind);
  sfxPlay(SFX_HEART);
  btlMenu = 0;
  btlSay(T(S_POTION_HEALED_FMT), btlYou.name, (unsigned)(btlYou.hp - before));
  btlResolve(0);                              // move 0: only the foe acts
}

static bool btlBackTap(int16_t x, int16_t y) {
  if (x < BTL_BACK_X || x > BTL_BACK_X + BTL_BACK_W ||
      y < BTL_BACK_Y || y > BTL_BACK_Y + BTL_BACK_H) return false;
  btlMenu = 0;
  sfxPlay(SFX_TAP);
  return true;
}

// Running. A gym leader keeps their badge and the fight simply ends; against
// another device the peer is told, so it does not sit waiting for a move that
// will never come.
static void btlRun() {
  btlCommitHp();
  sfxPlay(SFX_DENY);
  btlFreeSprites();
  audioMusic(MUS_NONE);
  if (btlLink) { lanLeave(); btlLink = false; lanOpen = true; }
  battleOpen = false;
  btlMenu = 0;
}

void battleTap(int16_t x, int16_t y) {
  if (btlWinUntil) {          // dismiss the win screen and leave the fight
    btlWinUntil = 0;
    btlFreeSprites();
    audioMusic(MUS_NONE);
    battleOpen = false;
    if (btlLink) { btlLink = false; lanOpen = true; }
    return;
  }
  if (btlMsgCount) {          // a tap shows the next page, and on the last one clears the narration
    if ((btlMsgPage + 1) * 4 < btlMsgCount) { btlMsgPage++; sfxPlay(SFX_TAP); return; }
    btlMsgPage = 0;
    btlMsgCount = 0;
    if (btlOver) {
      btlFreeSprites();
      audioMusic(MUS_NONE);   // the win tune used to play on over the main screen, with no way to stop it
      battleOpen = false;
      // Back to the LAN screen rather than all the way out: that is where a
      // rematch is offered, and re-pairing for every fight would be tedious.
      if (btlLink) { btlLink = false; lanOpen = true; }
      return;
    }
    if (btlSwapWho >= 0) btlDoSwap();   // the replacement arrives on this beat
    return;
  }
  if (btlMenu == 0) {
    if (btlWild && btlCellHit(1, x, y)) { sfxPlay(SFX_TAP); btlMenu = 4; return; }   // BALLS
    if (!btlWild && btlCellHit(1, x, y)) {                                          // ITEM: the potions
      if (btlLink) { sfxPlay(SFX_DENY); return; }
      sfxPlay(SFX_TAP); btlMenu = 6; return;
    }
    if (x >= BTL_GRID_X - BTL_HIT_PAD && x <= BTL_GRID_X + 328 + BTL_HIT_PAD &&
        y >= BTL_HIT_Y0(0) && y <= BTL_HIT_Y1(0)) {
      sfxPlay(SFX_TAP);
      btlMenu = 1;                       // FIGHT
      return;
    }
    if (btlCellHit(2, x, y)) { sfxPlay(SFX_TAP); btlMenu = 2; return; }
    if (btlCellHit(3, x, y)) { sfxPlay(SFX_TAP); btlMenu = 3; return; }
    return;
  }
  if (btlMenu == 5) {                    // a tap throws as well as a swing
    btlThrowWith(btlSwingKind, (uint8_t)random(100));
    return;
  }
  if (btlMenu == 6) {
    if (btlWild) {
      const uint8_t b = btlBar2Tap(x, y);
      if (b == 1) { sfxPlay(SFX_TAP); btlMenu = 4; return; }   // back to the balls
      if (b == 2) { sfxPlay(SFX_TAP); btlMenu = 0; return; }
    } else if (btlBackTap(x, y)) return;
    for (uint8_t i = 0; i < POTION_KINDS; i++) {
      if (!btlCellHit(i, x, y)) continue;
      btlUsePotion(i);
      return;
    }
    if (btlCellHit(3, x, y)) return;     // the empty fourth cell: nothing, and no backing out by accident
    btlMenu = 0;
    return;
  }
  if (btlMenu == 4) {
    {
      const uint8_t b = btlBar2Tap(x, y);
      if (b == 1) { sfxPlay(SFX_TAP); btlMenu = 6; return; }   // the potions
      if (b == 2) { sfxPlay(SFX_TAP); btlMenu = 0; return; }
    }
    for (uint8_t i = 0; i < WILD_BALL_KINDS; i++) {
      if (!btlCellHit(i, x, y)) continue;
      if (!pet.wildBalls[i]) { sfxPlay(SFX_DENY); return; }
      sfxPlay(SFX_TAP);
      if (gAccFresh) {                   // the sensor is there: swing to throw (or tap, or let it go by)
        btlSwingKind = i;
        btlSwingUntil = millis() + 3000;
        gMotion.clear();
        btlMenu = 5;
      } else {
        btlThrowWith(i, (uint8_t)random(100));   // no sensor: a tap throws, as before
      }
      return;
    }
    btlMenu = 0;      // anywhere else backs out
    return;
  }
  if (btlMenu == 3) {
    // Run confirmation. YES sits where POKEMON is and NO where RUN was, so a
    // second tap on the same spot cancels rather than confirms; anywhere else
    // backs out too. Only an explicit YES leaves the fight.
    if (btlCellHit(2, x, y)) { btlRun(); return; }
    sfxPlay(SFX_TAP);
    btlMenu = 0;
    return;
  }
  if (btlMenu == 2) {
    if (btlBenchHit(BTL_BENCH_BACK, x, y)) { sfxPlay(SFX_TAP); btlMenu = 0; return; }   // BACK, the sixth cell
    uint8_t bench[BTL_BENCH_MAX];
    const uint8_t nb = btlBench(bench);
    for (uint8_t c = 0; c < nb; c++) {
      if (!btlBenchHit(c, x, y)) continue;
      const uint8_t i = bench[c];                 // the squad index from here on, as before
      const Combatant &m = btlSquad[i];
      if (i == btlSquadAt || m.fainted()) { sfxPlay(SFX_DENY); return; }
      sfxPlay(SFX_TAP);
      if (btlLink && !btlLinkHost) {
        // The guest asks; it never switches on its own. A switch rides the same
        // message as a move, so the host spends the turn on it exactly as it
        // would for us.
        lan.sendAct(LINK_ACT_SWITCH_TO(i));
        btlMenu = 0;
        return;
      }
      if (btlLink) {            // host: latched like a move, see btlLinkPoll
        btlMyAct = LINK_ACT_SWITCH_TO(i);
        btlMenu = 0;
        if (!lan.hasPeerAct()) return;
        btlMyAct = 0;
      }
      btlSwitchTo(i);
      return;
    }
    btlMenu = 0;      // anywhere else backs out
    return;
  }
  if (btlBackTap(x, y)) return;
  for (int i = 0; i < MOVE_SLOTS; i++) {
    if (!btlYou.moves[i]) continue;
    if (!btlCellHit(i, x, y)) continue;
    sfxPlay(SFX_TAP);
    btlMenu = 0;
    if (btlLink && !btlLinkHost) {
      lan.sendAct(LINK_ACT_MOVE(i));   // the guest asks; the host decides
      return;
    }
    if (btlLink) {
      // Latched, not discarded. The host used to throw the tap away when the
      // rival had not chosen yet, so you had to keep jabbing at the move until
      // the timing happened to line up.
      btlMyAct = LINK_ACT_MOVE(i);
      if (!lan.hasPeerAct()) return;   // resolved by btlLinkPoll when it lands
      btlMyAct = 0;
    }
    btlResolve(btlYou.moves[i]);
    return;
  }
  btlMenu = 0;        // a tap off the grid goes back to FIGHT/POKEMON
}

// ---------- player card (swipe down) ----------
// Everything here is player-wide and outlives the creature: badges, the daily
// streak, the Pokedex and the party. No player sprite yet -- the SD carries
// PMD creature sprites only, so a trainer portrait needs new art.
// Page 1: who you are -- avatar, badges, totals. Tap the avatar to cycle it;
// the four sprites are hand-drawn (see species.h) because SpriteCollab has no
// trainer art and ripped sprites would be unlicensed.
static void renderPlayerBadges() {
  // the player's name if they have set one, the generic title if not; either
  // way tapping it opens the keyboard
  const char *tn = pet.trainerName[0] ? pet.trainerName : T(S_TRAINER);
  uiTextFit(UIF_BIG, CX, 61, tn, UI_INK, 1, 260);

  // Pages 1 and 2 are the other regions' ladders: name them, and drop the
  // avatar so the badges have the room. Only page 0 is "you".
  if (playerBadgeRegion != 0) {
    const char *rn = TRAINER_SETS[playerBadgeRegion].region;
    uiText(UIF_SMALL, CX, 134, rn, UI_INK, 1);
  } else if (gShowAllAvatars) {          // emulator only: every avatar at once
    for (uint8_t i = 0; i < AVATAR_COUNT; i++)
      drawAvatar(i, 60 + (i % 4) * 88, 60 + (i / 4) * 60, 3);
  } else {
    drawAvatar(pet.avatar, CX - AVATAR_PX * 2, 72, 4);
    // the sprite alone is not always obvious at 16x16, so it is named
    const char *an = AVATARS[pet.avatar % AVATAR_COUNT].name;
    uiTextFit(UIF_TINY, CX, 148, an, UI_INK, 1, 200);
    uiTextFit(UIF_TINY, CX, 166, T(S_AVATAR_HINT), UI_TRACK_TEXT, 1, 260);
  }

  // The real badges, 2x4. Unearned ones draw as a faint outline so the shape
  // of what is missing is still visible.
  for (int i = 0; i < TRAINER_GYMS; i++) {
    int bx = 140 + (i % 4) * 62, by = 202 + (i / 4) * 60;
    bool hard = pet.hasBadge(playerBadgeRegion, i, true);
    // The hard ladder is separate: a leader beaten only on hard has no easy
    // badge, and used to draw as an empty outline inside its gold halo.
    bool got = hard || pet.hasBadge(playerBadgeRegion, i, false);
    if (hard) {
      // Beaten on hard: a golden halo. Concentric rings, not a filled disc --
      // a disc sat behind the art and read as a gold coin rather than a glow.
      gfx->drawCircle(bx, by, 25, 0xFDE0);
      gfx->drawCircle(bx, by, 24, 0xFEA0);
      gfx->drawCircle(bx, by, 23, 0xFF60);
      gfx->drawCircle(bx, by, 22, 0xFEA0);
      gfx->drawCircle(bx, by, 21, 0xFDE0);
    }
    if (!got) {
      gfx->drawCircle(bx, by, 20, UI_TRACK_TEXT);
      continue;
    }
    const BadgeArt *a = badgeArtFor(playerBadgeRegion, i);
    if (!a) {                 // no art for this region: a filled disc, won is won
      gfx->fillCircle(bx, by, 14, typeColor(TRAINER_SETS[playerBadgeRegion % GYM_REGIONS].list[i].type));
      gfx->drawCircle(bx, by, 14, UI_INK);
      continue;
    }
    for (int r = 0; r < BADGE_PX; r++)
      for (int c = 0; c < BADGE_PX; c++) {
        uint8_t v = a->idx[r * BADGE_PX + c];
        if (v == 0xFF) continue;
        gfx->fillRect(bx - BADGE_PX / 2 + c, by - BADGE_PX / 2 + r, 1, 1, a->pal[v]);
      }
  }
  char l[32];
  snprintf(l, sizeof(l), T(S_STREAK_FMT), pet.streak, pet.bestStreak);
  uiText(UIF_SMALL, CX, 312, l, UI_INK, 1);
  snprintf(l, sizeof(l), T(S_POKEDEX_FMT), pet.registeredCount(), DEX_COUNT);
  uiText(UIF_SMALL, CX, 336, l, UI_INK, 1);
  snprintf(l, sizeof(l), T(S_PARTY_FMT), party.count());
  uiText(UIF_SMALL, CX, 360, l, UI_INK, 1);
}

// Page 2: the medals. They used to sit on the creature's card; they belong with
// the player, since totalMedals accumulates across every pet you raise.
static void renderPlayerMedals() {
  int got = 0;
  for (int i = 0; i < MED_COUNT; i++)
    if (pet.hasMedal(1 << i)) got++;
  char head[24];
  snprintf(head, sizeof(head), T(S_MEDALS_FMT), got, MED_COUNT);
  uiTextFit(UIF_BIG, CX, 65, head, UI_INK, 1, 300);

  for (int i = 0; i < MED_COUNT; i++) {
    int x = 46 + (i % 2) * 190, y = 96 + (i / 2) * 58;
    bool g = pet.hasMedal(1 << i);
    gfx->fillRoundRect(x, y, 180, 48, 10, g ? UI_BAR_OK : UI_TRACK_TEXT);
    gfx->drawRoundRect(x, y, 180, 48, 10, UI_INK);
    uiTextFit(UIF_SMALL, x + 90, y + 20, medalLabel(i), g ? UI_BG_DAY : UI_INK, 1, 170);
    uiTextFit(UIF_TINY, x + 90, y + 40, medalDesc(i), g ? UI_BG_DAY : UI_INK, 1, 172);
  }
  char tot[28];
  snprintf(tot, sizeof(tot), T(S_MEDALS_TOTAL_FMT), pet.totalMedals);
  uiTextFit(UIF_SMALL, CX, 350, tot, UI_TRACK_TEXT, 1, 300);
}

void renderPlayer() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  if (playerPage < GYM_REGIONS) renderPlayerBadges();
  else renderPlayerMedals();

  for (uint8_t i = 0; i < PLAYER_PAGES; i++) {
    int dx = CX - (PLAYER_PAGES - 1) * 13 + i * 26;
    if (i == playerPage) gfx->fillCircle(dx, 394, 5, UI_INK);
    else gfx->drawCircle(dx, 394, 4, UI_INK);
  }
  uiText(UIF_SMALL, CX, 430, T(S_BACK), UI_TRACK_TEXT, 1);
  gfx->flush();
}

// ---------- reaction test (trains SPEED) ----------
// The third training verb. The bag is a masher and the ball is a juggler, so
// this one is a reaction: a target appears somewhere on the panel and you tap
// it before it expires. The window shrinks as you go, which is what makes it
// read as speed rather than as endurance.
#define SPD_MS 15000UL       // session length
#define SPD_LIFE0 1100       // first target's window, ms
#define SPD_LIFE_MIN 380
#define SPD_R 46             // target radius

void spdSpawn() {
  // Keep the whole target inside the bezel: pick an angle and a radius that
  // leave SPD_R of margin, rather than a square that clips at the corners.
  int ang = random(360);
  int rad = random(150);
  float a = ang * 3.14159f / 180.0f;
  spdX = CX + (int)(cosf(a) * rad);
  spdY = CY + (int)(sinf(a) * rad);
  spdBorn = millis();
}

void startSpeedGame() {
  if (pet.isEgg() || pet.sleeping || pet.ceremony) return;
  spdOpen = true;
  spdUntil = millis() + SPD_MS;
  spdOverUntil = 0;
  spdHits = 0;
  spdMisses = 0;
  spdGain = 0;
  spdNewHi = false;
  spdSpawn();
}

static uint16_t spdLife() {
  int life = SPD_LIFE0 - spdHits * 32;
  return life < SPD_LIFE_MIN ? SPD_LIFE_MIN : life;
}

void spdTap(int16_t x, int16_t y) {
  if (spdOverUntil) return;
  int dx = x - spdX, dy = y - spdY;
  if (dx * dx + dy * dy <= (SPD_R + 14) * (SPD_R + 14)) {
    spdHits++;
    sfxPlay(SFX_TAP);
    spdSpawn();
    return;
  }
  if (exitHit(x, y)) leaveSpeed();   // the target can reach up here, so it goes first
}

void renderSpeed() {
  uint32_t now = millis();
  drawGameScene();
  bool night = sceneHour() < 6 || sceneHour() >= 20;
  uint16_t ink = night ? UI_INK_NIGHT : UI_INK;

  if (spdOverUntil) {
    if (timeUp(now, spdOverUntil)) { spdOpen = false; return; }
    char b[24];
    snprintf(b, sizeof(b), T(S_SCORE_FMT), spdHits);
    uiTextFit(UIF_BIG, CX, 178, b, ink, 1, 340);
    char g[20];
    snprintf(g, sizeof(g), T(S_SPD_GAIN_FMT), spdGain);
    uiTextFit(UIF_BIG, CX, 231, g, UI_BAR_WARN, 1, 340);
    if (spdNewHi && spdHits > 0) {
      uiText(UIF_SMALL, CX, 270, T(S_NEW_RECORD), UI_BAR_WARN, 1);
    } else {
      char r[20];
      snprintf(r, sizeof(r), T(S_RECORD_FMT), pet.spdHi);
      uiText(UIF_SMALL, CX, 270, r, ink, 1);
    }
    gfx->flush();
    return;
  }

  // session over?
  if (timeUp(now, spdUntil)) {
    spdNewHi = (spdHits > pet.spdHi);
    spdGain = pet.trainSpeed(spdHits);
    sfxPlay(spdNewHi ? SFX_MEDAL : SFX_PLAY);
    spdOverUntil = now + 3500;
    gfx->flush();
    return;
  }
  // target expired?
  if (now - spdBorn > spdLife()) {
    spdMisses++;
    spdSpawn();
  }

  // the target, shrinking as its window runs out so the urgency is visible
  uint32_t age = now - spdBorn;
  int life = spdLife();
  int r = SPD_R - (int)((uint32_t)SPD_R * age / (life ? life : 1) / 2);
  if (r < 8) r = 8;
  gfx->fillCircle(spdX, spdY, r, UI_BAR_BAD);
  gfx->fillCircle(spdX, spdY, r * 2 / 3, UI_WHITE);
  gfx->fillCircle(spdX, spdY, r / 3, UI_BAR_BAD);

  char b[12];
  snprintf(b, sizeof(b), "%u", spdHits);
  uiText(UIF_BIG, CX, 72, b, ink, 1);
  // seconds left
  uint32_t left = (timeOn(now, spdUntil)) ? (spdUntil - now + 999) / 1000 : 0;
  snprintf(b, sizeof(b), "%us", (unsigned)left);
  uiText(UIF_SMALL, CX, 94, b, ink, 1);
  drawExitBtn();
  gfx->flush();
}

// ---------- team select ----------
// Which creatures come to this fight. It exists because hard mode caps your
// team to the leader's size, so the difference between a sweep and a wipe is
// bringing the right type -- and the squad used to be simply whoever sat first
// in the party.

// candidate n: 0 = the live pet, 1..PARTY_SLOTS = banked members
bool pickExists(uint8_t n) {
  bool lan = pickTrainer == PICK_LAN;          // a friendly fight does not care about health
  if (n == 0) return !pet.isEgg() && (lan || pet.hpPct > 0);
  return n <= PARTY_SLOTS && !party.slots[n - 1].empty() && (lan || party.hpPct[n - 1] > 0);
}
uint8_t pickChosen() {
  uint8_t c = 0;
  for (uint8_t n = 0; n <= PARTY_SLOTS; n++)
    if (pickExists(n) && (squadMask & (1 << n))) c++;
  return c;
}
uint8_t pickCandidates() {
  uint8_t c = 0;
  for (uint8_t n = 0; n <= PARTY_SLOTS; n++)
    if (pickExists(n)) c++;
  return c;
}
// Trims the selection to the first `cap` candidates. The default used to be
// "everything", which with a live pet plus six banked is seven against a cap of
// six -- so the screen opened already invalid.
void pickDefault(uint8_t cap) {
  squadMask = 0;
  uint8_t taken = 0;
  for (uint8_t n = 0; n <= PARTY_SLOTS && taken < cap; n++)
    if (pickExists(n)) { squadMask |= (1 << n); taken++; }
}

static void drawPickCell(uint8_t n, int x, int y, uint8_t capLvl) {
  bool on = (squadMask & (1 << n)) != 0;
  int16_t dex; uint16_t lvl; const char *nm; bool shiny;
  if (n == 0) {
    dex = pet.speciesId; lvl = pet.level(); shiny = pet.shiny;
    nm = pet.nick[0] ? pet.nick : DEX_TBL[dex].name;
  } else {
    const PartyMon &m = party.slots[n - 1];
    dex = m.dex; lvl = m.level; shiny = m.shiny;
    nm = m.nick[0] ? m.nick : DEX_TBL[dex].name;
  }
  if (capLvl && lvl > capLvl) lvl = capLvl;   // show the level it will FIGHT at
  gfx->fillRoundRect(x, y, PICK_CELL_W, PICK_CELL_H, 10, on ? UI_BG_DAY : UI_TRACK_TEXT);
  gfx->drawRoundRect(x, y, PICK_CELL_W, PICK_CELL_H, 10, on ? UI_INK : 0x8410);
  const uint8_t *th = thumbs.get(dex);
  if (th) drawThumb(th, x - 12, y - 6, 2, !on);
  uint16_t tc = on ? UI_INK : 0x8410;
  uiTextFit(UIF_TINY, x + 54, y + 18, nm, tc, 0, PICK_CELL_W - 54 - 6);
  char l[16];
  snprintf(l, sizeof(l), "Lv.%u%s", (unsigned)lvl, shiny ? " *" : "");
  uiText(UIF_TINY, x + 54, y + 35, l, tc, 0);
  // its typing is the whole reason you are on this screen
  const DexEntry &d = DEX_TBL[dex];
  uint16_t ac = on ? d.accent : 0x8410;
  uiText(UIF_TINY, x + 54, y + 52, typeName(d.type1), ac, 0);
  if (d.type2 != T_NONE)
    uiText(UIF_TINY, x + 54, y + 69, typeName(d.type2), ac, 0);
  if (on) {                       // a tick in a green disc
    int cx = x + PICK_CELL_W - 18, cy = y + 30;     // beside the level line, clear of the name
    gfx->fillCircle(cx, cy, 10, UI_BAR_OK);
    gfx->drawLine(cx - 5, cy, cx - 2, cy + 4, UI_BG_DAY);
    gfx->drawLine(cx - 5, cy + 1, cx - 2, cy + 5, UI_BG_DAY);
    gfx->drawLine(cx - 2, cy + 4, cx + 5, cy - 4, UI_BG_DAY);
    gfx->drawLine(cx - 2, cy + 5, cx + 5, cy - 3, UI_BG_DAY);
  }
}

void renderPick() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  uint8_t cap = squadCap(pickTrainer, pickHard);
  uint8_t top = 0;          // the level cap shown on each cell; 0 = uncapped
  char head[40];
  if (pickTrainer == PICK_LAN) {
    snprintf(head, sizeof(head), "%s: %s", T(S_LAN),
             lanWantHost ? T(S_LAN_HOST) : T(S_LAN_JOIN));
  } else {
    const Trainer &t = TRAINERS[pickTrainer];
    for (int k = 0; k < t.count; k++)
      if (t.team[k].level > top) top = t.team[k].level;
    snprintf(head, sizeof(head), "%s  Lv.%u x%u", t.name, top, t.count);
  }
  uiTextFit(UIF_SMALL, CX, 54, head, UI_INK, 1, 260);
  char sub[28];
  snprintf(sub, sizeof(sub), T(S_PICK_FMT), pickChosen(), cap);
  uiTextFit(UIF_TINY, CX, 78, sub, pickChosen() > cap ? UI_BAR_BAD : UI_TRACK_TEXT, 1, 280);

  uint8_t seen = 0, drawn = 0;
  for (uint8_t n = 0; n <= PARTY_SLOTS; n++) {
    if (!pickExists(n)) continue;
    if (seen++ < pickPage * PICK_PER_PAGE) continue;
    if (drawn >= PICK_PER_PAGE) break;
    drawPickCell(n, PICK_X(drawn), PICK_Y(drawn), top);
    drawn++;
  }
  uint8_t pages = (pickCandidates() + PICK_PER_PAGE - 1) / PICK_PER_PAGE;
  if (!pages) pages = 1;
  for (uint8_t i = 0; i < pages && pages > 1; i++) {
    int dx = CX - (pages - 1) * 13 + i * 26;
    if (i == pickPage) gfx->fillCircle(dx, 332, 5, UI_INK);
    else gfx->drawCircle(dx, 332, 4, UI_INK);
  }

  bool ok = pickChosen() > 0 && pickChosen() <= cap;
  gfx->fillRoundRect(PICK_BACK_X, PICK_GO_Y, PICK_BTN_W, PICK_BTN_H, 12, UI_TRACK_TEXT);
  gfx->drawRoundRect(PICK_BACK_X, PICK_GO_Y, PICK_BTN_W, PICK_BTN_H, 12, UI_INK);
  uiTextFit(UIF_SMALL, PICK_BACK_X + PICK_BTN_W / 2, PICK_GO_Y + 28, T(S_BACK), UI_INK, 1,
            PICK_BTN_W - 12);
  gfx->fillRoundRect(PICK_GO_X, PICK_GO_Y, PICK_BTN_W, PICK_BTN_H, 12,
                     ok ? UI_BAR_OK : UI_TRACK_TEXT);
  gfx->drawRoundRect(PICK_GO_X, PICK_GO_Y, PICK_BTN_W, PICK_BTN_H, 12, UI_INK);
  uiTextFit(UIF_SMALL, PICK_GO_X + PICK_BTN_W / 2, PICK_GO_Y + 28, T(S_FIGHT),
            ok ? UI_BG_DAY : 0x8410, 1, PICK_BTN_W - 12);
  gfx->flush();
}

void pickTap(int16_t x, int16_t y) {
  if (y >= PICK_GO_Y && y <= PICK_GO_Y + PICK_BTN_H &&
      x >= PICK_BACK_X && x <= PICK_BACK_X + PICK_BTN_W) {   // BACK
    sfxPlay(SFX_TAP);
    pickOpen = false;
    if (pickTrainer == PICK_LAN) { lanOpen = true; }
    else { gymOpen = true; }
    return;
  }
  if (y >= PICK_GO_Y && y <= PICK_GO_Y + PICK_BTN_H &&
      x >= PICK_GO_X && x <= PICK_GO_X + PICK_BTN_W) {
    uint8_t cap = squadCap(pickTrainer, pickHard);
    if (pickChosen() == 0 || pickChosen() > cap) return;   // GO stays inert
    sfxPlay(SFX_TAP);
    pickOpen = false;
    if (pickTrainer == PICK_LAN) {
      // The squad is chosen BEFORE the radio comes up, so what gets offered to
      // the peer is what the player picked -- lanOffer() builds lan.mine from
      // squadMask, and the fight is then rebuilt from lan.mine rather than from
      // the party (see startLinkBattle).
      lanOffer(lanWantHost);
      lanOpen = true;
      return;
    }
    startTrainerBattle(pickTrainer, pickHard);
    return;
  }
  uint8_t seen = 0, drawn = 0;
  for (uint8_t n = 0; n <= PARTY_SLOTS; n++) {
    if (!pickExists(n)) continue;
    if (seen++ < pickPage * PICK_PER_PAGE) continue;
    if (drawn >= PICK_PER_PAGE) break;
    int cx0 = PICK_X(drawn), cy0 = PICK_Y(drawn);
    drawn++;
    if (x < cx0 || x > cx0 + PICK_CELL_W || y < cy0 || y > cy0 + PICK_CELL_H) continue;
    squadMask ^= (1 << n);
    sfxPlay(SFX_TAP);
    return;
  }
}

// ---------- LAN battle ----------
// Pairing on a touch-only screen: one device hosts, the other joins, and the
// protocol does the rest. There is no MAC entry because there is no keyboard
// worth typing one on.
void renderLan() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  uiText(UIF_SMALL, CX, 58, T(S_LAN), UI_INK, 1);

  const char *msg = T(S_LAN_PICK);
  switch (lan.state) {
    case LINK_HANDSHAKE:
    case LINK_LISTENING: msg = T(S_LAN_WAIT); break;
    case LINK_SQUADS:    msg = T(S_LAN_WAIT); break;
    case LINK_READY:     msg = T(S_LAN_READY); break;
    case LINK_REFUSED:   msg = T(S_LAN_REFUSED); break;
    case LINK_LOST:      msg = T(S_LAN_GONE); break;
    case LINK_DONE:      msg = lan.youWon ? T(S_BTL_WIN) : T(S_BTL_LOSE); break;
    default: break;
  }
  uiTextFit(UIF_TINY, CX, 86, msg,
            (lan.state == LINK_REFUSED || lan.state == LINK_LOST) ? UI_BAR_BAD : UI_TRACK_TEXT,
            1, 300);

  if (lan.state == LINK_OFF || lan.state == LINK_REFUSED ||
      lan.state == LINK_LOST) {
    const char *lab[2] = { T(S_LAN_HOST), T(S_LAN_JOIN) };
    for (int i = 0; i < 2; i++) {
      int y = 120 + i * 70;
      gfx->fillRoundRect(90, y, 286, 56, 12, UI_BG_DAY);
      gfx->drawRoundRect(90, y, 286, 56, 12, UI_INK);
      uiTextFit(UIF_SMALL, CX, y + 35, lab[i], UI_INK, 1, 260);
    }
  } else if (lan.state == LINK_READY) {
    char l[40];
    if (lan.peerName[0]) {
      uiTextFit(UIF_SMALL, CX, 144, lan.peerName, UI_INK, 1, 300);
    }
    snprintf(l, sizeof(l), T(S_LAN_VS), lan.theirsN);
    uiTextFit(UIF_SMALL, CX, 174, l, UI_INK, 1, 300);
    gfx->fillRoundRect(120, 220, 226, 56, 12, UI_BAR_OK);
    gfx->drawRoundRect(120, 220, 226, 56, 12, UI_INK);
    uiTextFit(UIF_SMALL, CX, 255, T(S_FIGHT), UI_BG_DAY, 1, 206);
  } else if (lan.state == LINK_DONE) {
    // Both squads are still in hand on both devices, so going again costs one
    // packet -- there is nothing to re-exchange.
    if (lan.peerName[0]) {
      uiTextFit(UIF_SMALL, CX, 154, lan.peerName, UI_INK, 1, 300);
    }
    gfx->fillRoundRect(120, 220, 226, 56, 12, UI_BG_DAY);
    gfx->drawRoundRect(120, 220, 226, 56, 12, UI_INK);
    uiTextFit(UIF_SMALL, CX, 255, T(S_LAN_REMATCH), UI_INK, 1, 206);
  }
  uiText(UIF_SMALL, CX, 406, T(S_BACK), UI_TRACK_TEXT, 1);
  gfx->flush();
}

// Hands our chosen squad to the link, then announces.
// Leaving deliberately: tell the peer so it reports at once instead of sitting
// out the timeout, then free the radio -- it costs real current.
void lanLeave() {
  if (lan.live()) lan.sendBye();
  linkNowEnd();
  lan.state = LINK_OFF;
}

static void lanOffer(bool host) {
  // The squad is built BEFORE the radio is touched. What we advertise has to be
  // exactly what the player just chose in the picker, and that does not depend
  // on whether the radio comes up -- doing it the other way round meant a
  // failed radio skipped the squad entirely and left nothing to inspect.
  lan.begin(host, pet.trainerName);
  snprintf(lan.peerName, sizeof(lan.peerName), "%s", pet.trainerName);
  buildSquad(0, TRAINER_TEAM_MAX, squadMask);
  for (uint8_t i = 0; i < btlSquadN; i++) {
    LinkMon m;
    linkMonFrom(m, btlSquad[i]);
    lan.addMon(m);
  }
  if (wifiBusy() || !linkNowBegin(&lan)) {   // no radio (or a Wi-Fi sync has it): say so rather than hanging
    lan.state = LINK_REFUSED;
    return;
  }
  // BOTH sides announce. Which of them ends up hosting is settled by id inside
  // the hello, so the buttons are only a preference -- two players who both tap
  // HOST still get a working fight instead of two authorities, and two who both
  // tap JOIN still get one instead of mutual silence.
  lan.start();
}

void lanTap(int16_t x, int16_t y) {
  if (lan.state == LINK_OFF || lan.state == LINK_REFUSED ||
      lan.state == LINK_LOST) {
    for (int i = 0; i < 2; i++) {
      int by = 120 + i * 70;
      if (x < 90 || x > 376 || y < by || y > by + 56) continue;
      sfxPlay(SFX_TAP);
      lanWantHost = (i == 0);
      lanOpen = false;
      pickTrainer = PICK_LAN;
      pickHard = false;
      pickPage = 0;
      pickDefault(squadCap(PICK_LAN, false));
      pickOpen = true;
      return;
    }
  } else if (lan.state == LINK_READY) {
    if (x >= 120 && x <= 346 && y >= 220 && y <= 276) {
      sfxPlay(SFX_TAP);
      lanOpen = false;
      startLinkBattle();
      return;
    }
  } else if (lan.state == LINK_DONE) {
    if (x >= 120 && x <= 346 && y >= 220 && y <= 276) {
      sfxPlay(SFX_TAP);
      lan.sendRematch();      // both sides go back to READY and tap FIGHT
      return;
    }
  }
  if (y > 370) { lanLeave(); lanOpen = false; }   // back
}

// ---------- gym list ----------
void renderGyms() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  // The ladder's own region in the title, since a vertical swipe moves between
  // three of them and "GYMS" alone would not say which you are looking at.
  char title[28];
  snprintf(title, sizeof(title), "%s %s", TRAINER_SETS[gymRegion % GYM_REGIONS].region,
           T(S_GYMS));
  uiTextFit(UIF_MID, CX, 54, title, UI_INK, 1, 280);
  // The badge count used to sit here, directly behind the difficulty pill. The
  // region chooser already shows it per region, which is where you are choosing
  // from, so it was both redundant and in the way.
  // difficulty pill: hard caps YOUR team to the leader's size and level, so it
  // is a different ladder with its own badges rather than a damage multiplier
  const char *dif = T(gymHard ? S_HARD : S_EASY);
  int dw = uiTextWidth(UIF_SMALL, dif) + 48;      // wider as well as taller
  if (dw < 120) dw = 120;
  gfx->fillRoundRect(CX - dw / 2, GYMDIF_Y, dw, GYMDIF_H, 12,
                     gymHard ? UI_BAR_BAD : UI_TRACK_TEXT);
  uiText(UIF_SMALL, CX, GYMDIF_Y + 28, dif, gymHard ? UI_BG_DAY : UI_INK, 1);

  for (int i = 0; i < GYM_ROWS; i++) {
    uint8_t idx = gymPage * GYM_ROWS + i;
    if (idx >= TRAINER_COUNT) break;
    const Trainer &t = TRAINERS[idx];
    int y = GYM_ROW_Y(i);
    bool done = pet.hasBadge(gymRegion, idx, gymHard);
    bool open_ = gymUnlocked(idx, gymHard);
    gfx->fillRoundRect(70, y, 326, 44, 10, done ? UI_TRACK_TEXT : UI_BG_DAY);
    gfx->drawRoundRect(70, y, 326, 44, 10, open_ ? UI_INK : UI_TRACK_TEXT);
    uiTextFit(UIF_TINY, 84, y + 19, t.name, open_ ? UI_INK : UI_TRACK_TEXT, 0, 270);
    if (open_ && !pet.gymStepsOk(gymRegion, idx, gymHard)) {   // phase 34: the steps still to walk
      char st[48];
      if (pet.gymSteps >= pet.gymStepsNeed(idx)) {          // phase 36: walked, waiting (the short form fits the row)
        uint8_t wd = pet.gymWaitDays();
        if (wd <= 1) snprintf(st, sizeof(st), "%s", T(S_GYM_WAIT_SHORT_1));
        else snprintf(st, sizeof(st), T(S_GYM_WAIT_SHORT_FMT), (unsigned)wd);
      }
      else snprintf(st, sizeof(st), T(S_STEPS_TO_FMT), (unsigned)(pet.gymStepsNeed(idx) - pet.gymSteps));
      uiTextFit(UIF_TINY, 84, y + 38, st, UI_BAR_WARN, 0, 220);
      gfx->fillRect(306, y + 24, 86, 18, UI_BG_DAY);         // the level stays readable beside a long wait text
    } else uiTextFit(UIF_TINY, 84, y + 38, open_ ? t.place : T(S_LOCKED), UI_TRACK_TEXT, 0, 180);
    // the level of the strongest creature: the honest measure of the wall
    uint8_t top = 0;
    for (int k = 0; k < t.count; k++)
      if (t.team[k].level > top) top = t.team[k].level;
    char lv[16];
    snprintf(lv, sizeof(lv), "Lv.%u x%u", top, t.count);
    uiText(UIF_TINY, 384, y + 38, lv, done ? UI_BAR_OK : (open_ ? UI_INK : UI_TRACK_TEXT), 2);
    if (done) uiText(UIF_TINY, 384, y + 19, "*", UI_BAR_OK, 2);
  }
  uint8_t pages = (TRAINER_COUNT + GYM_ROWS - 1) / GYM_ROWS;
  for (uint8_t i = 0; i < pages; i++) {
    int dx = CX - (pages - 1) * 13 + i * 26;
    if (i == gymPage) gfx->fillCircle(dx, 394, 5, UI_INK);
    else gfx->drawCircle(dx, 394, 4, UI_INK);
  }
  // LAN battle is reached from the region chooser, not from a ladder
  uiText(UIF_SMALL, CX, 430, T(S_BACK), UI_TRACK_TEXT, 1);   // a tap off the rows goes back
  gfx->flush();
}

// The region pill under a waiting egg. Tapping it cycles; Pet::setRegion swaps
// the egg to that region's creature, keeping the rarity it was granted and
// remembering each region's answer so flipping back and forth is not a re-roll.
#define EGGREG_X 133
#define EGGREG_Y 374
#define EGGREG_W 200
#define EGGREG_H 34
// The hit area is BIGGER than the pill, like the BOX button and the battle
// grid, and for the same reason: a 34 px target is under UI_TAP_MIN and a
// finger is not a stylus.
//
// The guard band matters more than the padding. Missing this pill fell through
// to pet.eggTap(), and THREE taps hatch the egg -- so fumbling at the region
// selector hatched the very egg you were trying to re-aim. A near miss now
// does nothing at all, which is the correct answer for a control whose
// neighbour is irreversible.
#define EGGREG_PAD 16
#define EGGREG_GUARD 14

static void drawEggRegion() {
  return;   // no region pill any more: eggs come from every pack on the card
  char l[24];
  snprintf(l, sizeof(l), "%s >", pet.regionName());
  gfx->fillRoundRect(EGGREG_X, EGGREG_Y, EGGREG_W, EGGREG_H, 10, UI_WHITE);
  gfx->drawRoundRect(EGGREG_X, EGGREG_Y, EGGREG_W, EGGREG_H, 10, UI_INK);
  uiTextFit(UIF_SMALL, EGGREG_X + EGGREG_W / 2, EGGREG_Y + 9 + 14, l, UI_INK, 1, EGGREG_W - 16);
  uiTextFit(UIF_TINY, CX, EGGREG_Y + EGGREG_H + 20, T(S_EGG_REGION), UI_TRACK_TEXT, 1, 230);
}

// True if the tap was on the region pill, so the egg does not also get cracked.
// The egg's region pill: its graphic, and the area that actually accepts a tap.
// Exposed so a test can prove the second is bigger than the first and that a
// near miss does not reach pet.eggTap().
void uiEggPillRect(int *x, int *y, int *w, int *h, bool hitArea) {
  int pad = hitArea ? EGGREG_PAD : 0;
  if (x) *x = EGGREG_X - pad;
  if (y) *y = EGGREG_Y - pad;
  if (w) *w = EGGREG_W + 2 * pad;
  if (h) *h = EGGREG_H + 2 * pad;
}

// 1 = cycled the region, -1 = a near miss that must NOT reach the egg, 0 = not
// ours at all.
static int eggRegionTap(int16_t x, int16_t y) {
  return 0;   // no region pill any more
  if (!pet.isEgg()) return 0;
  if (pet.eggBred) return 0;   // no chooser: the parents decided
  int inset = EGGREG_PAD, guard = EGGREG_PAD + EGGREG_GUARD;
  bool hit = x >= EGGREG_X - inset && x <= EGGREG_X + EGGREG_W + inset &&
             y >= EGGREG_Y - inset && y <= EGGREG_Y + EGGREG_H + inset;
  if (hit) {
    pet.setRegion(nextAvailableRegion(pet.region));
    sfxPlay(SFX_TAP);
    return 1;
  }
  bool near = x >= EGGREG_X - guard && x <= EGGREG_X + EGGREG_W + guard &&
              y >= EGGREG_Y - guard && y <= EGGREG_Y + EGGREG_H + guard;
  if (near) { sfxPlay(SFX_DENY); return -1; }
  return 0;
}

// The region chooser used by the Pokedex and the gym ladder. Each row carries
// its own progress, so the screen answers "where am I up to" as well as "where
// do I want to go".
#define RPICK_X 74
#define RPICK_W 318
#define RPICK_H 62
#define RPICK_Y(i) (108 + (i) * 72)
// Rows per page, and where a row sits, for a chooser. Three rows on the round ball;
// on the watch the starter and Pokedex choosers take four, tighter, the gym one keeps three.
static inline uint8_t rpickPer(uint8_t mode) {
#ifdef TP_WATCH_LAYOUT
  return mode == RPICK_FOR_GYMS ? 3 : 4;
#else
  (void)mode; return 3;
#endif
}
static inline bool rpickFour(uint8_t mode) { return rpickPer(mode) == 4; }
static inline int rpickRowY(uint8_t mode, int i) { return rpickFour(mode) ? 100 + i * 66 : RPICK_Y(i); }
static inline int rpickRowH(uint8_t mode) { return rpickFour(mode) ? 58 : RPICK_H; }
// The page dots sit BETWEEN the last row and the LAN button, not over it.
// They used to be at y=366, which is inside the LAN button (336..380) and on
// top of its label -- invisible until a region chooser had more than one page,
// so it appeared the moment Sinnoh made GYM_REGIONS 4 and went unnoticed
// because swipe_test drives the paging and never looks at the pixels.
#define RPICK_DOTS_Y 325
#define RPICK_DOT_R 5
static inline int rpickDotsY(uint8_t mode) { return rpickFour(mode) ? 372 : RPICK_DOTS_Y; }
// Guards, not decoration: both of these are the collision that shipped, and a
// static_assert is the only check that cannot be forgotten when somebody moves
// a button. The dots must clear the LAN button below and the last row above.
static_assert(RPICK_DOTS_Y + RPICK_DOT_R < LANBTN_Y,
              "the region-chooser page dots overlap the LAN button");
static_assert(RPICK_DOTS_Y - RPICK_DOT_R > RPICK_Y(2) + RPICK_H,
              "the region-chooser page dots overlap the last region row");

// How many regions this mode lists. Gyms genuinely only exist for three
// (GYM_REGIONS); the Pokedex and the starter screen list every REAL region,
// which is GAL_REGIONS -- REGION_COUNT minus the ALL pseudo-region.
//
// This used to be GYM_REGIONS for ALL THREE MODES, with the names read out of
// TRAINER_SETS -- a trainer table driving the Pokedex chooser. So the moment
// Sinnoh landed it had no row, while the gallery's vertical swipe cycled it
// happily: built, reachable, and looking absent. That is the exact failure the
// chooser was added to prevent.
uint8_t rpickRegions(uint8_t mode) {
  return (mode == RPICK_FOR_GYMS) ? (uint8_t)GYM_REGIONS : (uint8_t)GAL_REGIONS;
}

uint8_t rpickPageCount(uint8_t mode) {
  uint8_t n = rpickRegions(mode);
  uint8_t p = (uint8_t)((n + rpickPer(mode) - 1) / rpickPer(mode));
  return p ? p : 1;
}

// The chooser WRAPS rather than closing off the end, unlike the other paged
// screens. It is the root of its own screen, and at first boot there is
// nowhere to go back to at all -- exiting would strand the player before they
// have chosen anything.
// Which chooser is on the panel, or 0xFF for none. THE single answer: the
// swipe handler and swipe_test both ask this rather than each deciding.
uint8_t rpickModeNow() {
  switch (uiCurrentScreen()) {
    case SCR_REGION:  return RPICK_FOR_START;
    case SCR_DEXPICK: return RPICK_FOR_DEX;
    case SCR_GYMPICK: return RPICK_FOR_GYMS;
    default: return 0xFF;
  }
}

static bool rpickSwipe(int dir) {
  uint8_t mode = rpickModeNow();
  if (mode == 0xFF) return false;
  uint8_t pages = rpickPageCount(mode);
  int p = (int)rpickPage + (dir > 0 ? -1 : 1);
  if (p < 0) p = pages - 1;
  if (p >= pages) p = 0;
  rpickPage = (uint8_t)p;
  sfxPlay(SFX_TAP);
  return true;
}

static void renderRegionPick(uint8_t mode) {
  bool forGyms = (mode == RPICK_FOR_GYMS);
  uint8_t nreg = rpickRegions(mode);
  uint8_t pages = rpickPageCount(mode);
  if (rpickPage >= pages) rpickPage = 0;
  uint8_t first = (uint8_t)(rpickPage * rpickPer(mode));
  const int rh = rpickRowH(mode);
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  char ttl[40];
  if (mode == RPICK_FOR_START) snprintf(ttl, sizeof(ttl), "%s", T(S_CHOOSE_REGION));
  else if (forGyms) snprintf(ttl, sizeof(ttl), "%s", T(S_GYMS));
  else snprintf(ttl, sizeof(ttl), T(S_POKEDEX_FMT), pet.registeredCount(), DEX_COUNT);
  uiTextFit(UIF_MID, CX, 70, ttl, UI_INK, 1, 280);
  if (mode == RPICK_FOR_DEX) drawExitBtn();     // the Pokedex: the same marked X as the games

  // The subtitle a row shows. At first boot there is none: naming the starter here
  // would give away the next screen, and the counts the other two modes show would
  // all read zero on a new save anyway.
  auto subFor = [&](uint8_t i, bool open, char *sub, size_t n) {
    sub[0] = 0;
    if (mode == RPICK_FOR_START && open) return;
    if (!open)
      snprintf(sub, n, "%s", T(S_NEED_PACK));
    else if (mode == RPICK_FOR_GYMS)
      snprintf(sub, n, T(S_BADGES_FMT), pet.badgeCountIn(i, gymHard));
    else if (mode == RPICK_FOR_DEX)
      snprintf(sub, n, "%u/%u", pet.registeredCountIn(REGIONS[i].lo, REGIONS[i].hi),
               (unsigned)(REGIONS[i].hi - REGIONS[i].lo + 1));
  };
  // every region name on the page at one size: the tightest row decides it
  const char *rn[RPICK_PER_PAGE]; int rw[RPICK_PER_PAGE]; int rnN = 0;
  for (uint8_t row = 0; row < rpickPer(mode) && first + row < nreg; row++) {
    uint8_t i = (uint8_t)(first + row);
    char sub[28];
    subFor(i, forGyms || regionHasPack(i), sub, sizeof(sub));
    int subW = sub[0] ? uiTextWidth(UIF_SMALL, sub) : 0;
    rn[rnN] = forGyms ? TRAINER_SETS[i].region : REGIONS[i].name;
    rw[rnN++] = RPICK_W - 36 - subW - (subW ? 8 : 0);
  }
  const UiFont &regFont = uiFitAll(UIF_MID, rn, rw, rnN);

  for (uint8_t row = 0; row < rpickPer(mode); row++) {
    uint8_t i = (uint8_t)(first + row);
    if (i >= nreg) break;
    int y = rpickRowY(mode, row);
    // The sprite pack is the gate. A region without it is drawn GREYED with a
    // reason rather than dropped from the list: hiding it would say "this
    // region does not exist" when what we mean is "download its pack".
    bool open = forGyms || regionHasPack(i);
    gfx->fillRoundRect(RPICK_X, y, RPICK_W, rh, 12, open ? UI_WHITE : UI_BG_DAY);
    gfx->drawRoundRect(RPICK_X, y, RPICK_W, rh, 12, open ? UI_INK : UI_TRACK_TEXT);
    const char *nm = forGyms ? TRAINER_SETS[i].region : REGIONS[i].name;
    char sub[28];
    subFor(i, open, sub, sizeof(sub));
    if (sub[0])
      uiText(UIF_SMALL, RPICK_X + RPICK_W - 18, uiMidY(UIF_SMALL, y, rh), sub, UI_TRACK_TEXT, 2);
    uiText(regFont, RPICK_X + 18, uiMidY(regFont, y, rh), nm, open ? UI_INK : UI_TRACK_TEXT, 0);
  }
  if (forGyms) {
    gfx->fillRoundRect(LANBTN_X, LANBTN_Y, LANBTN_W, LANBTN_H, 11, UI_BG_DAY);
    gfx->drawRoundRect(LANBTN_X, LANBTN_Y, LANBTN_W, LANBTN_H, 11, UI_INK);
    uiTextFit(UIF_SMALL, CX, LANBTN_Y + 28, T(S_LAN), UI_INK, 1, LANBTN_W - 12);
  }
  if (pages > 1) {                        // dots: which page of regions this is
    // on the gym chooser the dots sit BELOW the LAN BATTLE button
    const int dotsY = forGyms ? LANBTN_Y + LANBTN_H + 20 : rpickDotsY(mode);
    int total = pages * 16 - 8;
    for (uint8_t d = 0; d < pages; d++) {
      int cx = CX - total / 2 + d * 16;
      if (d == rpickPage) gfx->fillCircle(cx, dotsY, RPICK_DOT_R, UI_INK);
      else gfx->drawCircle(cx, dotsY, RPICK_DOT_R, UI_TRACK_TEXT);
    }
  }
  if (mode != RPICK_FOR_START)            // first boot has nowhere to go back to
    uiText(UIF_SMALL, CX, forGyms ? 436 : 406, T(S_BACK), UI_TRACK_TEXT, 1);
  gfx->flush();
}

// Returns the region tapped, or -1. Takes the mode because the row on screen is
// an offset into the current page, not the region index -- and because a region
// whose sprite pack is missing must not be selectable, which is the whole point
// of the gate. The chooser still SHOWS it, greyed, saying why.
static int regionPickTap(int16_t x, int16_t y, uint8_t mode) {
  if (x < RPICK_X || x > RPICK_X + RPICK_W) return -1;
  uint8_t nreg = rpickRegions(mode);
  for (uint8_t row = 0; row < rpickPer(mode); row++) {
    uint8_t i = (uint8_t)(rpickPage * rpickPer(mode) + row);
    if (i >= nreg) break;
    if (y >= rpickRowY(mode, row) && y <= rpickRowY(mode, row) + rpickRowH(mode)) {
      if (mode != RPICK_FOR_GYMS && !regionHasPack(i)) {
        sfxPlay(SFX_DENY);      // locked: say no out loud rather than do nothing
        return -1;
      }
      return i;
    }
  }
  return -1;
}

// ---------- level-up learn prompt ----------
void renderLearn() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  uint8_t mv = pet.learnOffer();
  char head[40];
  const char *nm = pet.nick[0] ? pet.nick : DEX_TBL[pet.speciesId].name;
  snprintf(head, sizeof(head), T(S_LEARN_Q), nm);
  uiTextFit(UIF_SMALL, CX, 56, head, UI_INK, 1, 250);
  uiTextFit(UIF_BIG, CX, 90, MOVE_TBL[mv].name, DEX_TBL[pet.speciesId].accent, 1, 250);

  for (int i = 0; i < MOVE_SLOTS; i++) drawMoveRow(LEARN_ROW_Y(i), pet.moves[i], false, pet.speciesId);

  gfx->fillRoundRect(70, LEARN_SKIP_Y, 326, 44, 12, UI_TRACK_TEXT);
  gfx->drawRoundRect(70, LEARN_SKIP_Y, 326, 44, 12, UI_INK);
  uiTextFit(UIF_SMALL, CX, LEARN_SKIP_Y + 29, T(S_LEARN_SKIP), UI_INK, 1, 300);
  gfx->flush();
}

// page 2: medals with a descriptive label
void renderCardMedals() {
  int got = 0;
  for (int i = 0; i < MED_COUNT; i++)
    if (pet.hasMedal(1 << i)) got++;
  char head[20];
  snprintf(head, sizeof(head), T(S_MEDALS_FMT), got, MED_COUNT);
  uiTextFit(UIF_BIG, CX, 70, head, UI_INK, 1, 220);

  for (int i = 0; i < MED_COUNT; i++) {
    int x = 28 + (i % 2) * 206, y = 104 + (i / 2) * 54;
    bool g = pet.hasMedal(1 << i);
    gfx->fillRoundRect(x, y, 196, 44, 10, g ? UI_BAR_OK : UI_TRACK_TEXT);
    if (g) {  // earned marker
      gfx->fillCircle(x + 22, y + 22, 11, UI_BG_DAY);
      uiText(UIF_SMALL, x + 22, y + 29, "v", UI_BAR_OK, 1);
    }
    uiTextFit(UIF_SMALL, x + 44, y + 29, medalDesc(i), g ? UI_BG_DAY : 0x8410, 0, 148);
  }
}

// page 3: progress (level, evolution, mistakes) -- brings to light mechanics
// that used to be invisible (how long until levelling up/evolving and why)
void renderCardProgress() {
  const DexEntry &d = DEX_TBL[pet.speciesId];
  uiTextFit(UIF_BIG, CX, 66, T(S_PROGRESS), UI_INK, 1, 220);

  // big level
  char lv[10];
  snprintf(lv, sizeof(lv), T(S_LVL_FMT), pet.level());
  uiText(UIF_HUGE, CX, 140, lv, UI_INK, 1);

  // progress bar to the next level (1 level = 60 min of play)
  uint8_t into = pet.ageMinutes % MINUTES_PER_LEVEL;
  int bx = 93, bw = 280, by = 158, bh = 22;
  gfx->fillRoundRect(bx, by, bw, bh, 6, UI_TRACK_TEXT);
  int fw = (bw - 4) * into / MINUTES_PER_LEVEL;
  if (fw > 0) gfx->fillRoundRect(bx + 2, by + 2, fw, bh - 4, 5, UI_BAR_OK);
  char nx[26];
  snprintf(nx, sizeof(nx), T(S_NEXT_LVL_FMT), MINUTES_PER_LEVEL - into, pet.level() + 1);
  uiTextFit(UIF_SMALL, CX, by + 46, nx, UI_INK, 1, 300);

  // evolution status
  uiTextFit(UIF_SMALL, CX, 244, T(S_EVO_LABEL), UI_TRACK_TEXT, 1, 300);
  char evoBuf[28];
  const char *evo;
  uint16_t evoCol = UI_INK;
  if (d.evolvesTo == 0) {
    evo = T(S_FINAL_FORM);
  } else {
    // The SAME sum canEvolveNow() uses -- including the day owed for retiring
    // the previous creature early. A card that left evoPenalty() out would
    // promise an evolution that then does not happen.
    int needed = d.evolveLevel + pet.careMistakes + pet.evoPenalty();
    if (pet.level() >= needed) {
      if (pet.lowestStat() >= 40) { evo = T(S_EVO_READY); evoCol = UI_BAR_OK; }
      else { evo = T(S_EVO_BLOCKED); evoCol = UI_BAR_BAD; }
    } else {
      snprintf(evoBuf, sizeof(evoBuf), T(S_EVO_IN_FMT), needed - pet.level());
      evo = evoBuf;
    }
  }
  uiTextFit(UIF_SMALL, CX, 270, evo, evoCol, 1, 300);

  // the day inherited from an early retire, said out loud -- otherwise this
  // creature simply evolves late and the player has no way to know why
  if (pet.evoPenalty()) {
    uiTextFit(UIF_TINY, CX, 296, T(S_EVO_SLOW), UI_BAR_WARN, 1, 330);
  }

  // mistakes (they delay evolution)
  char ms[24];
  snprintf(ms, sizeof(ms), T(S_MISTAKES_FMT), pet.careMistakes);
  uiTextFit(UIF_SMALL, CX, 326, ms, pet.careMistakes > 0 ? UI_BAR_BAD : UI_INK, 1, 300);
}

void renderCard() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  if (cardPage == 0) renderCardProfile();
  else if (cardPage == 1) renderCardStats();
  else if (cardPage == 2) renderCardMoves();
  else renderCardProgress();

  // page indicator + help
  for (int i = 0; i < CARD_PAGES; i++) {
    int dx = CX - (CARD_PAGES - 1) * 13 + i * 26;
    if (i == cardPage) gfx->fillCircle(dx, 394, 5, UI_INK);
    else gfx->drawCircle(dx, 394, 4, UI_INK);
  }
  uiText(UIF_SMALL, CX, 430, T(S_BACK), UI_TRACK_TEXT, 1);
  gfx->flush();
}

// ---------- menu overlay ----------

// Row labels are built fresh each frame because two of them carry live counts.
static void menuRowLabel(int i, char *out, size_t n) {
  switch (i) {
    case 0: snprintf(out, n, "%s", T(S_STATS)); break;
    case 1: snprintf(out, n, T(S_POKEDEX_FMT), pet.registeredCount(), DEX_COUNT); break;
    case 2: snprintf(out, n, "%s", T(S_SETTINGS)); break;
    case 3: snprintf(out, n, "%s", T(S_RETIRE)); break;
    default: snprintf(out, n, "%s", T(S_CLOSE)); break;
  }
}

void drawMenu() {
  // dim the game behind the panel so the overlay reads as modal, and so it is
  // obvious that tapping the darkened area is a way out
  for (int y = 0; y < 466; y += 2)
    gfx->drawFastHLine(0, y, 466, gNight ? 0x0000 : 0x2104);

  gfx->fillRoundRect(MENU_X, MENU_Y, MENU_W, MENU_H, 18, UI_WHITE);
  gfx->drawRoundRect(MENU_X, MENU_Y, MENU_W, MENU_H, 18, UI_INK);

  char lbls[MENU_ROWS][28];
  const char *lp[MENU_ROWS]; int lw[MENU_ROWS];
  for (int i = 0; i < MENU_ROWS; i++) {
    menuRowLabel(i, lbls[i], sizeof(lbls[i]));
    lp[i] = lbls[i]; lw[i] = MENU_W - 60;
  }
  const UiFont &rowFont = uiFitAll(UIF_SMALL, lp, lw, MENU_ROWS);   // one size for every row
  for (int i = 0; i < MENU_ROWS; i++) {
    int y = MENU_ROW_Y(i);
    bool close = (i == MENU_ROWS - 1);
    bool dead = (i == 3 && !pet.canRetireNow());   // an egg or a companion
    bool retire = (i == 3 && !dead);               // destructive: red, white text
    gfx->fillRoundRect(MENU_X + 18, y, MENU_W - 36, MENU_ROW_H, 12,
                       retire ? UI_BAR_BAD : close || dead ? UI_TRACK_TEXT : UI_BG_DAY);
    gfx->drawRoundRect(MENU_X + 18, y, MENU_W - 36, MENU_ROW_H, 12, UI_INK);
    uiText(rowFont, CX, uiMidY(rowFont, y, MENU_ROW_H), lbls[i], retire ? UI_WHITE : UI_INK, 1);
  }
}

// ---------- training submenu (5th icon) ----------

// Bars here show progress toward the IV-capped ceiling, not a raw stat: 100%
// means this individual cannot train the stat any higher, which is the whole
// point of trMaxFor() gating training by IV.
static uint8_t trainPct(uint8_t cur, uint8_t cap) {
  return cap ? (uint8_t)((uint16_t)cur * 100 / cap) : 0;
}

void renderTrain() { renderGamesGrid(); }   // six category tiles: see the phase 15 code

// ---------- the box ----------
// Storage past the six that fight. A creature is moved by picking a party slot
// and then a box slot, which swaps them -- so one gesture covers deposit,
// withdraw and exchange rather than needing three.
void renderBox() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  char head[32];
  snprintf(head, sizeof(head), T(S_BOX_FMT), party.boxCount(), BOX_SLOTS);
  uiTextFit(UIF_SMALL, CX, 54, head, UI_INK, 1, 260);
  if (boxSwapFrom) {
    const PartyMon &p = party.slots[boxSwapFrom - 1];
    char sub[40];
    snprintf(sub, sizeof(sub), T(S_BOX_SWAP),
             p.empty() ? "-" : (p.nick[0] ? p.nick : DEX_TBL[p.dex].name));
    uiTextFit(UIF_TINY, CX, 76, sub, UI_BAR_WARN, 1, 300);
  }
  for (uint8_t i = 0; i < BOX_PER_PAGE; i++) {
    uint16_t idx = boxPage * BOX_PER_PAGE + i;
    if (idx >= BOX_SLOTS) break;
    const PartyMon &m = party.box[idx];
    int x = PARTY_GRID_X + (i % 2) * (PARTY_CELL_W + 10);
    int y = 88 + (i / 2) * (PARTY_CELL_H + 8);
    gfx->fillRoundRect(x, y, PARTY_CELL_W, PARTY_CELL_H, 10,
                       m.empty() ? UI_TRACK_TEXT : UI_WHITE);
    gfx->drawRoundRect(x, y, PARTY_CELL_W, PARTY_CELL_H, 10, UI_INK);
    if (m.empty()) {
      uiTextFit(UIF_SMALL, x + PARTY_CELL_W / 2, y + PARTY_CELL_H / 2 + 7,
                T(S_PARTY_EMPTY), 0x8410, 1, PARTY_CELL_W - 8);
      continue;
    }
    const uint8_t *th = thumbs.get(m.dex);
    if (th) drawThumb(th, x - 16, y - 1, 1, false);   // as in the party: twice as big covered the text
    drawCellName(x + 48, y + 28, m.nick[0] ? m.nick : DEX_TBL[m.dex].name, UI_INK, PARTY_CELL_W - 48 - 6);
    char l[16];
    snprintf(l, sizeof(l), "Lv.%u%s", (unsigned)m.level, m.shiny ? " *" : "");
    uiText(UIF_TINY, x + 50, y + 52, l, m.shiny ? UI_BAR_WARN : UI_INK, 0);
  }
  static const char *const NAV[4] = { "<<", "<", ">", ">>" };
  for (uint8_t i = 0; i < 4; i++) {
    gfx->fillRoundRect(CX + BOX_NAV_DX[i] - 26, BOX_NAV_Y - 16, 52, 32, 10, UI_WHITE);
    gfx->drawRoundRect(CX + BOX_NAV_DX[i] - 26, BOX_NAV_Y - 16, 52, 32, 10, UI_INK);
    uiText(UIF_SMALL, CX + BOX_NAV_DX[i], BOX_NAV_Y + 7, NAV[i], UI_INK, 1);
  }
  char pg[12];
  snprintf(pg, sizeof(pg), "%u/%u", (unsigned)boxPage + 1, (unsigned)BOX_PAGES);
  uiText(UIF_SMALL, CX, BOX_NAV_Y + 7, pg, UI_INK, 1);
  uiText(UIF_SMALL, CX, 406, T(S_BACK), UI_TRACK_TEXT, 1);
  gfx->flush();
}

void boxTap(int16_t x, int16_t y) {
  // The sheet is checked first and is modal in the same way the party's is.
  if (boxDetail) {
    if (releaseConfirm) { monSheetConfirmTap(x, y, true); return; }
    if (monSheetBtn(x, y, true)) {          // TO PARTY
      int free = party.firstFree();
      if (free < 0) { sfxPlay(SFX_DENY); return; }
      party.swapPartyBox((uint8_t)free, boxDetail - 1);
      boxDetail = 0;
      boxSel = 0;
      sfxPlay(SFX_MEDAL);
      return;
    }
    if (monSheetBtn(x, y, false)) {         // RELEASE -- ask first, always
      if (gClassMode) { fpShowToast(S_CLASS_LOCKED, UI_BAR_BAD); return; }
      releaseConfirm = true;
      sfxPlay(SFX_TAP);
      return;
    }
    boxDetail = 0;                          // anywhere else backs out
    releaseConfirm = false;
    sfxPlay(SFX_TAP);
    return;
  }
  for (uint8_t i = 0; i < BOX_PER_PAGE; i++) {
    uint16_t idx = boxPage * BOX_PER_PAGE + i;
    if (idx >= BOX_SLOTS) break;
    int cx0 = PARTY_GRID_X + (i % 2) * (PARTY_CELL_W + 10);
    int cy0 = 88 + (i / 2) * (PARTY_CELL_H + 8);
    if (x < cx0 || x > cx0 + PARTY_CELL_W || y < cy0 || y > cy0 + PARTY_CELL_H) continue;
    if (boxSwapFrom) {           // a party slot is waiting: complete the trade
      if (party.slots[boxSwapFrom - 1].empty() && party.box[idx].empty()) {
        sfxPlay(SFX_DENY);
        return;
      }
      party.swapPartyBox(boxSwapFrom - 1, idx);
      boxSwapFrom = 0;
      boxSel = 0;
      sfxPlay(SFX_MEDAL);
      return;
    }
    // Otherwise open its SHEET. It used to go straight to the party, which is a
    // lot to happen from one tap and left nowhere to put RELEASE; the sheet
    // offers TO PARTY explicitly and shows what you are about to move.
    if (party.box[idx].empty()) { sfxPlay(SFX_DENY); return; }
    if (party.firstFree() < 0) {
      boxSel = idx + 1;          // party is full: go choose who steps out
      boxOpen = false;
      sfxPlay(SFX_TAP);
      return;
    }
    boxDetail = idx + 1;
    releaseConfirm = false;
    sfxPlay(SFX_TAP);
    return;
  }
  if (abs(y - BOX_NAV_Y) <= 22) {
    for (uint8_t i = 0; i < 4; i++) {
      if (abs(x - (CX + BOX_NAV_DX[i])) > 31) continue;
      boxPage = (uint8_t)((boxPage + BOX_NAV_STEP[i] + BOX_PAGES) % BOX_PAGES);   // round the ends
      sfxPlay(SFX_TAP);
    }
    return;                      // a near miss on this row does not close the box
  }
  boxOpen = false;               // anywhere else backs out
  boxSwapFrom = 0;
  boxDetail = 0;
  releaseConfirm = false;
}

// ---------- party ----------

void drawPartySlot(int i, int x, int y) {
  const PartyMon &m = party.slots[i];
  gfx->fillRoundRect(x, y, PARTY_CELL_W, PARTY_CELL_H, 10,
                     m.empty() ? UI_TRACK_TEXT : UI_WHITE);
  gfx->drawRoundRect(x, y, PARTY_CELL_W, PARTY_CELL_H, 10, UI_INK);
  if (m.empty()) {
    uiTextFit(UIF_SMALL, x + PARTY_CELL_W / 2, y + PARTY_CELL_H / 2 + 7,
              T(S_PARTY_EMPTY), 0x8410, 1, PARTY_CELL_W - 8);
    return;
  }
  const uint8_t *th = thumbs.get(m.dex);
  if (th) drawThumb(th, x - 16, y - 1, 1, false);
  const DexEntry &d = DEX_TBL[m.dex];
  const char *nm = m.nick[0] ? m.nick : d.name;
  drawCellName(x + 48, y + 28, nm, d.accent, PARTY_CELL_W - 48 - 6);
  char lv[12];
  snprintf(lv, sizeof(lv), T(S_LVL_FMT), (unsigned)m.level);
  uiText(UIF_SMALL, x + 50, y + 50, lv, UI_INK, 0);
  if (m.shiny) uiText(UIF_SMALL, x + 50 + uiTextWidth(UIF_SMALL, lv) + 6, y + 50, "*", UI_BAR_WARN, 0);
  {                                          // how much health it has left; empty means fainted
    uint8_t pct = party.hpPct[i];
    int bw = PARTY_CELL_W - 28;
    gfx->fillRoundRect(x + 14, y + PARTY_CELL_H - 11, bw, 6, 3, UI_TRACK_TEXT);
    int fw = bw * pct / 100;
    if (pct && fw < 3) fw = 3;
    if (fw) gfx->fillRoundRect(x + 14, y + PARTY_CELL_H - 11, fw, 6, 3, pct > 50 ? UI_BAR_OK : pct > 25 ? UI_BAR_WARN : UI_BAR_BAD);
  }
}

void renderParty() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);

  char head[24];
  snprintf(head, sizeof(head), T(S_PARTY_FMT), party.count());
  uiTextFit(UIF_BIG, CX, 63, head, UI_INK, 1, 250);

  // the box lives behind this button; it also shows how full it is, so the
  // player knows there is anything in there without opening it
  if (!partyPick) {
    char bl[24];
    snprintf(bl, sizeof(bl), T(S_BOX_FMT), party.boxCount(), BOX_SLOTS);
    bool armed = boxSwapFrom != 0;
    gfx->fillRoundRect(BOXBTN_X, BOXBTN_Y, BOXBTN_W, BOXBTN_H, 10,
                       armed ? UI_BAR_WARN : UI_BG_DAY);
    gfx->drawRoundRect(BOXBTN_X, BOXBTN_Y, BOXBTN_W, BOXBTN_H, 10, UI_INK);
    uiTextFit(UIF_SMALL, 233, BOXBTN_Y + 26, bl, UI_INK, 1, BOXBTN_W - 12);
  }

  if (boxSel) {
    const PartyMon &b = party.box[boxSel - 1];
    char sw[44];
    snprintf(sw, sizeof(sw), T(S_BOX_SWAP),
             b.nick[0] ? b.nick : DEX_TBL[b.dex].name);
    uiTextFit(UIF_TINY, CX, 80, sw, UI_BAR_WARN, 1, 300);
  }

  // when a newcomer is waiting, say so instead of the usual hint
  if (partyPick) {
    uiTextFit(UIF_TINY, CX, 82, T(S_PARTY_FULL), UI_BAR_BAD, 1, 300);
  }

  for (int i = 0; i < PARTY_SLOTS; i++) {
    int x = PARTY_GRID_X + (i % 2) * (PARTY_CELL_W + 10);
    int y = PARTY_GRID_Y + (i / 2) * (PARTY_CELL_H + 8);
    drawPartySlot(i, x, y);
  }

  // exit: an explicit button, always in the same place
  const char *ex = partyPick ? T(S_PARTY_LETGO) : T(S_CLOSE);
  gfx->fillRoundRect(PARTYCLOSE_X, PARTYCLOSE_Y, PARTYCLOSE_W, PARTYCLOSE_H, 12,
                     partyPick ? UI_BAR_BAD : UI_TRACK_TEXT);
  gfx->drawRoundRect(PARTYCLOSE_X, PARTYCLOSE_Y, PARTYCLOSE_W, PARTYCLOSE_H, 12, UI_INK);
  uiTextFit(UIF_SMALL, CX, PARTYCLOSE_Y + 28, ex, partyPick ? UI_WHITE : UI_INK, 1,
            PARTYCLOSE_W - 12);
  gfx->flush();
}

// ---------- keyboard for renaming ----------

static const char KB_KEYS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ.-";  // 28 + DEL + OK = 30
#define KB_COLS 6
#define KB_X 40
#define KB_Y 150
#define KB_W 64
#define KB_H 52

// The keyboard is shared, so it has to be told what it is naming. It used to
// hardcode pet.rename() on commit, which is why a second caller needed this.
void openKeyboardFor(uint8_t target) {
  kbTarget = target;
  kbOpen = true;
  const char *cur = (target == KB_TRAINER) ? pet.trainerName : pet.nick;
  strncpy(nameBuf, cur, sizeof(nameBuf) - 1);
  nameBuf[sizeof(nameBuf) - 1] = 0;
  nameLen = strlen(nameBuf);
}
void openKeyboard() { openKeyboardFor(KB_PET); }

void renderKeyboard() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  uiTextFit(UIF_SMALL, CX, 70, T(S_NAME), UI_INK, 1, 240);
  // current buffer
  gfx->fillRoundRect(83, 84, 300, 40, 8, UI_WHITE);
  gfx->drawRoundRect(83, 84, 300, 40, 8, UI_INK);
  uiTextFit(UIF_BIG, 95, 112, nameLen ? nameBuf : "_", UI_INK, 0, 276);

  for (int i = 0; i < 30; i++) {
    int x = KB_X + (i % KB_COLS) * KB_W, y = KB_Y + (i / KB_COLS) * KB_H;
    bool special = (i >= 28);
    gfx->fillRoundRect(x, y, KB_W - 6, KB_H - 6, 6, special ? UI_BAR_WARN : UI_WHITE);
    gfx->drawRoundRect(x, y, KB_W - 6, KB_H - 6, 6, UI_INK);
    char kl[3] = { 0, 0, 0 };
    if (i < 28) kl[0] = KB_KEYS[i];
    else strcpy(kl, (i == 28) ? "<-" : "OK");
    uiText(UIF_SMALL, x + (KB_W - 6) / 2, y + (KB_H - 6) / 2 + 8, kl, UI_INK, 1);
  }
  gfx->flush();
}

void keyboardTap(int16_t x, int16_t y) {
  // Filter before dividing: a tap just left of the grid would round to column 0.
  if (x < KB_X || y < KB_Y) return;
  int col = (x - KB_X) / KB_W, row = (y - KB_Y) / KB_H;
  if (col >= KB_COLS || row >= 5) return;
  int i = row * KB_COLS + col;
  if (i >= 30) return;
  if (i == 28) {  // delete
    if (nameLen) nameBuf[--nameLen] = 0;
  } else if (i == 29) {  // OK
    if (kbTarget == KB_TRAINER) pet.renameTrainer(nameBuf);
    else pet.rename(nameBuf);
    kbOpen = false;
  } else if (nameLen < sizeof(nameBuf) - 1) {
    nameBuf[nameLen++] = KB_KEYS[i];
    nameBuf[nameLen] = 0;
  }
}

// ---------- pokedex gallery ----------

#define GAL_X 73
#define GAL_Y 84
#define GAL_CELL 80

// draws a thumbnail centred in its cell; sil=true paints it in ink
void drawThumb(const uint8_t *b, int x, int y, int s, bool sil) {
  uint8_t w = b[0], h = b[1], n = b[2];
  const uint8_t *pal = b + 3;
  const uint8_t *d = pal + n * 2;
  int ox = x + (GAL_CELL - w * s) / 2;
  int oy = y + (GAL_CELL - h * s) / 2;
  for (int r = 0; r < h; r++) {
    for (int c = 0; c < w; c++) {
      uint8_t idx = d[r * w + c];
      if (idx == 0xFF) continue;
      uint16_t col = sil ? INK_K : (uint16_t)(pal[idx * 2] | (pal[idx * 2 + 1] << 8));
      gfx->fillRect(ox + c * s, oy + r * s, s, s, col);
    }
  }
}

void renderGallery() {
  if (galleryDetail) {  // detail view: always redrawn (animated)
    gfx->fillScreen(RGB565_BLACK);
    fillPageBg(UI_BG_DAY);
    const DexEntry &d = DEX_TBL[galleryDetail];
    bool reg = pet.isRegistered(galleryDetail);
    char head[24];
    snprintf(head, sizeof(head), "N.%03d %s%s", galleryDetail,
             pet.isShinyRegistered(galleryDetail) ? "*" : "", reg ? d.name : "???");
    uiTextFit(UIF_BIG, CX, 77, head, reg ? d.accent : UI_INK, 1, 260);  // long names step down
    if (reg && pet.megaWasSeen(galleryDetail)) {   // it has been Mega: a violet badge under the name
      gfx->fillRoundRect(CX - 30, 88, 60, 20, 10, C565(0x7a, 0x4f, 0xd0));
      uiText(UIF_TINY, CX, 103, "MEGA", UI_WHITE, 1);
    }
    if (galleryPmd.loaded) {
      // animated and in colour if registered; static silhouette if not ("?" style)
      drawPmdActM(galleryPmd, PMD_IDLE, CX, 300, reg ? millis() : 0, true, !reg, 6);
    } else {
      const uint8_t *t = thumbs.get(galleryDetail);
      if (t) drawThumb(t, CX - GAL_CELL, 135, 4, !reg);
    }
    uiText(UIF_SMALL, CX, 422, T(S_DETAIL_BACK), UI_INK, 1);
    gfx->flush();
    return;
  }

  if (!galleryDirty) return;  // the grid is static
  galleryDirty = false;

  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  // the region's own name and its own tally: "how much of Johto have I seen"
  // is the question you are actually asking here
  char head[32];
  const RegionInfo &grg = REGIONS[galleryRegion % GAL_REGIONS];
  snprintf(head, sizeof(head), "%s %u/%u", grg.name,
           pet.registeredCountIn(grg.lo, grg.hi), (unsigned)GAL_SPAN);
  uiTextFit(UIF_BIG, CX, 68, head, UI_INK, 1, 250);

  for (int r = 0; r < 4; r++) {
    for (int c = 0; c < 4; c++) {
      int16_t dex = GAL_LO + galleryPage * GAL_PER_PAGE + r * 4 + c;
      if (dex > GAL_HI || dex > DEX_COUNT) break;
      int x = GAL_X + c * GAL_CELL, y = GAL_Y + r * GAL_CELL;
      const uint8_t *t = thumbs.get(dex);
      if (t) {
        drawThumb(t, x, y, 2, !pet.isRegistered(dex));
        if (pet.isShinyRegistered(dex)) {
          uiText(UIF_SMALL, x + 62, y + 20, "*", UI_BAR_WARN, 0);
        }
        if (pet.megaWasSeen(dex)) uiText(UIF_TINY, x + 4, y + 14, "M", C565(0x7a, 0x4f, 0xd0), 0);   // has been Mega
      } else {
        char num[6];
        snprintf(num, sizeof(num), "%d", dex);
        uiText(UIF_SMALL, x + 40, y + 46, num, UI_TRACK_TEXT, 1);
      }
    }
  }
  // A page number, not a row of dots. 25 dots do not fit across the bottom of
  // a round panel -- the chord at that height is only ~228 px -- and counting
  // them to find where you are is worse than reading the number.
  char pg[12];
  snprintf(pg, sizeof(pg), "%d/%d", galleryPage + 1, (int)GAL_PAGES);
  uiText(UIF_SMALL, CX, 442, pg, UI_TRACK_TEXT, 1);
  drawExitBtn();                                // the way out was a tap on the title, with nothing to show it
  gfx->flush();
}

void galleryTap(int16_t x, int16_t y) {
  if (galleryDetail) {  // back to the grid
    galleryDetail = 0;
    galleryPmd.unload();
    galleryDirty = true;
    return;
  }
  if (y < 72 || exitHit(x, y)) {  // the X, or the header = quit
    galleryOpen = false;
    galleryPmd.unload();
    return;
  }
  // Filter before dividing: a tap just outside the grid would round to cell 0.
  if (x < GAL_X || y < GAL_Y) return;
  int c = (x - GAL_X) / GAL_CELL, r = (y - GAL_Y) / GAL_CELL;
  if (c > 3 || r > 3) return;
  int16_t dex = GAL_LO + galleryPage * GAL_PER_PAGE + r * 4 + c;
  if (dex > GAL_HI || dex > DEX_COUNT) return;
  galleryDetail = dex;
  galleryPmd.load(dex, pet.isShinyRegistered(dex));
}

// The RTC chip counts live; this just reads it (an I2C transaction) at most
// every 250 ms, since the main screen redraws at 10 fps. Minutes are the finest
// the header shows, so a 250 ms cache can lag a minute rollover by a fraction
// of a second at most.
static const char *headerTimeText(char *t, size_t n) {
  static uint32_t cachedE = 0, cachedAt = 0;
  uint32_t ms = millis();
  if (!cachedAt || ms - cachedAt >= 250) { cachedE = rtcEpoch(); cachedAt = ms ? ms : 1; }
  if (!cachedE) return nullptr;   // RTC not valid: show nothing rather than a wrong time
  int h = (cachedE / 3600) % 24;
  if (gClock24) snprintf(t, n, "%02d:%02d", h, (int)((cachedE / 60) % 60));
  else snprintf(t, n, "%d:%02d %s", h % 12 == 0 ? 12 : h % 12,
           (int)((cachedE / 60) % 60), h < 12 ? "AM" : "PM");
  return t;
}

// The time and the battery share one row, centred as a group, so neither
// needs its own band under the other.
static bool gHeaderTemp = false;   // the header shows a temperature: the row is lower (round screen)
void drawBattery() {
  gHeaderTemp = false;
  int pc = batPercent();
  char tbuf[16];
  const char *ts = headerTimeText(tbuf, sizeof(tbuf));
  int GAP = 8, PCG = 5;
  const int BW = 27;                // battery body 24 + 3 terminal
  char pcs[8] = "";                 // the percentage, right of the icon
  int tw = ts ? uiTextWidth(UIF_SMALL, ts) : 0;
  char tc[8] = "";                  // the temperature outside, left of the clock (the menu is on the right)
  int deg = 0, tcw = 0;
  const bool wx = weatherShown(millis()) != WX_NONE;
  if (wx) {
    deg = tempInUnit(weatherLast().tempC, gTempF != 0);
    snprintf(tc, sizeof(tc), gTempF ? "%dF" : "%dC", deg);
    tcw = uiTextWidth(UIF_SMALL, tc) + HEADER_TEMP_GAP;
  }
  // The row must fit between the left edge (the watch's coin pill, the round edge on the ball) and
  // the menu icon. A tight row gives up the % sign first, then some spacing, and last the number
  // itself: the icon alone is how it always was.
#ifdef TP_WATCH_LAYOUT
  const int ROW_L = 154, ROW_R = 360;
#else
  const int ROW_L = wx ? 126 : 134, ROW_R = 307;   // the row without a temperature sits higher, where the round edge is nearer
#endif
  int pcw = 0, total = 0, x0 = CX;
  for (int step = 0; step < 5; step++) {   // 3: the temperature loses its unit; 4: no number at all
    GAP = step == 2 || step == 3 ? 6 : 8; PCG = step == 2 || step == 3 ? 3 : 5;
    if (wx) {
      snprintf(tc, sizeof(tc), step == 3 ? "%d" : gTempF ? "%dF" : "%dC", deg);
      tcw = uiTextWidth(UIF_SMALL, tc) + HEADER_TEMP_GAP;
    }
    pcs[0] = 0;
    if (pc >= 0 && step < 4) snprintf(pcs, sizeof(pcs), step ? "%d" : "%d%%", pc);
    pcw = pcs[0] ? uiTextWidth(UIF_SMALL, pcs) : 0;
    total = tw + (ts && pc >= 0 ? GAP : 0) + (pc >= 0 ? BW + (pcs[0] ? PCG + pcw : 0) : 0);
#ifdef TP_WATCH_LAYOUT
    // the watch: the time stays centred on the glass, the battery and its number hang to the right
    x0 = CX - tw / 2;
    if (x0 < ROW_L + tcw) x0 = ROW_L + tcw;
    if (x0 + total <= ROW_R) break;
#else
    if (tcw + total <= ROW_R - ROW_L) break;
#endif
  }
  if (!total) return;               // no clock and no battery
#ifndef TP_WATCH_LAYOUT
  x0 = CX - total / 2;
  {
    const int lo = ROW_L + tcw, hi = ROW_R - total;
    if (lo <= hi) { if (x0 < lo) x0 = lo; if (x0 > hi) x0 = hi; }
  }
#endif
  if (wx) {
    int shift = headerShiftFor(x0, total, uiTextWidth(UIF_SMALL, tc));
    if (shift < 0) {                         // too wide for the round edge: the number alone
      snprintf(tc, sizeof(tc), "%d", deg);
      shift = headerShiftFor(x0, total, uiTextWidth(UIF_SMALL, tc));
      if (shift < 0) shift = HEADER_MAX_X - (x0 + total);
    }
    x0 += shift;
    gHeaderTemp = true;
  }
  const int dy = gHeaderTemp ? HEADER_DROP : 0;
  if (ts) {
    uiText(UIF_SMALL, x0, 19 + 14 + dy, ts, inkColor(), 0);
  }
  if (tc[0]) uiText(UIF_SMALL, x0 - HEADER_TEMP_GAP, 19 + 14 + dy, tc, inkColor(), 2);
  if (pc < 0) return;               // no battery connected
  int x = x0 + tw + (ts ? GAP : 0), y = 22 + dy, w = 24, h = 11;
  bool charging = batCharging();
  uint16_t col = charging ? UI_BAR_OK
                 : (pc >= 40) ? inkColor()
                 : (pc >= 15) ? UI_BAR_WARN
                              : UI_BAR_BAD;
  gfx->drawRoundRect(x, y, w, h, 2, col);
  gfx->fillRect(x + w, y + 3, 3, 5, col);  // borne
  if (charging) {
    // charging bolt (zigzag) instead of the level bar
    uint16_t bolt = C565(0xff, 0xd9, 0x4a);
    int bx = x + w / 2;
    gfx->fillTriangle(bx + 3, y + 1, bx - 4, y + 6, bx + 1, y + 6, bolt);
    gfx->fillTriangle(bx - 1, y + 5, bx + 4, y + 5, bx - 3, y + 10, bolt);
  } else {
    int fw = (w - 4) * pc / 100;
    if (fw > 0) gfx->fillRect(x + 2, y + 2, fw, h - 4, col);
  }
  if (pcs[0]) uiText(UIF_SMALL, x + BW + PCG, 19 + 14 + dy, pcs, inkColor(), 0);
}

// Edge hints for the two horizontal swipes off the main screen: right opens the
// party (pokeball), left opens the gym ladder (badge). Shown only while the
// swipe is actually allowed -- onSwipe() refuses it during a ceremony, a
// pending confirm and the starter choice -- and nudged back and forth so they
// read as a gesture rather than decoration.
#define TEAMBTN_X (40 + EDGE_SHIFT * 4 / 5)
#define TEAMBTN_Y 224
#define TEAMBTN_R 20

// ---------- phase 34: the road to the gym ----------

#define GYMBTN_X (424 - EDGE_SHIFT - 10)
#ifdef TP_WATCH_LAYOUT
#define GYMBTN_Y 168    // the watch: higher, clear of the winter snowman and the edge decor below it
#else
#define GYMBTN_Y 233
#endif
#define GYMBTN_R 28

// how far she has walked towards the next leader, 0..1000
static uint16_t gymWalkPermille() {
  int8_t i = pet.gymChallengeIdx();
  if (i < 0) return 0;
  uint32_t need = pet.gymStepsNeed((uint8_t)i);
  return (uint16_t)(pet.gymSteps >= need ? 1000 : (uint32_t)pet.gymSteps * 1000 / need);
}

// the way to the next leader: a dial at the right edge whose gold arc fills as
// she walks, the badge in the middle. A tap opens the steps panel.
#define GYMDIAL_R 22
bool drawGymDial(uint16_t ink) {
  if (pet.gymChallengeIdx() < 0) return false;
  uint16_t pm = gymWalkPermille();
  const uint16_t gold = C565(0xff, 0xcb, 0x05);
  gfx->fillCircle(GYMBTN_X, GYMBTN_Y, GYMDIAL_R + 3, gNight ? C565(0x1c, 0x26, 0x44) : UI_WHITE);
  gfx->drawCircle(GYMBTN_X, GYMBTN_Y, GYMDIAL_R + 3, ink);
  for (int k = 0; k < 40; k++) {                       // the track, then the walked part over it
    float a = -1.5708f + k * 0.15708f;
    int x = GYMBTN_X + (int)(cosf(a) * (GYMDIAL_R - 3)), y = GYMBTN_Y + (int)(sinf(a) * (GYMDIAL_R - 3));
    bool on = k * 25 < pm;
    gfx->fillCircle(x, y, 3, on ? gold : UI_TRACK_TEXT);
  }
  int bx = GYMBTN_X, by = GYMBTN_Y;                     // the badge
  gfx->fillTriangle(bx, by - 9, bx - 8, by, bx + 8, by, UI_BAR_WARN);
  gfx->fillTriangle(bx, by + 9, bx - 8, by, bx + 8, by, UI_BAR_WARN);
  gfx->drawLine(bx, by - 9, bx + 8, by, ink); gfx->drawLine(bx + 8, by, bx, by + 9, ink);
  gfx->drawLine(bx, by + 9, bx - 8, by, ink); gfx->drawLine(bx - 8, by, bx, by - 9, ink);
  if (pet.gymWalked() && pet.gymWaitDays()) {          // phase 36: walked, the week still running
    int cx = GYMBTN_X + 16, cy = GYMBTN_Y - 16;
    gfx->fillCircle(cx, cy, 9, UI_WHITE);
    gfx->drawCircle(cx, cy, 9, ink);
    gfx->drawLine(cx, cy, cx, cy - 6, ink);
    gfx->drawLine(cx, cy, cx + 4, cy + 2, ink);
  }
  return true;
}

// "Steps done! The challenge comes in N days" -- or tomorrow
void gymWaitText(char *b, size_t n) {
  uint8_t d = pet.gymWaitDays();
  if (d <= 1) snprintf(b, n, "%s", T(S_GYM_WAIT_1));
  else snprintf(b, n, T(S_GYM_WAIT_FMT), (unsigned)d);
}

bool gymDialHit(int16_t x, int16_t y) {
  if (pet.gymChallengeIdx() < 0) return false;
  int dx = x - GYMBTN_X, dy = y - GYMBTN_Y;
  return dx * dx + dy * dy <= (GYMBTN_R + 14) * (GYMBTN_R + 14);
}

// the step plate at the upper left, with room to spare for a small finger
#ifdef TP_WATCH_LAYOUT
bool stepPlateHit(int16_t x, int16_t y) { return x >= 82 && x <= 156 && y <= 42; }   // the chip at the top left
#else
bool stepPlateHit(int16_t x, int16_t y) { return x < 100 && y > 90 && y < 200; }
#endif   // the team button is below

bool teamButtonHit(int16_t x, int16_t y) {
  int dx = x - TEAMBTN_X, dy = y - TEAMBTN_Y;
  return dx * dx + dy * dy <= (TEAMBTN_R + 12) * (TEAMBTN_R + 12);
}

// the next leader is waiting: a big pulsing badge at the right edge, with a "!"
bool drawGymEdge(uint16_t ink) {
  if (!pet.gymChallengeReady()) return false;
  int r = GYMBTN_R + (int)(sinf(millis() * 0.006f) * 3);
  const uint16_t gold = C565(0xff, 0xcb, 0x05);
  gfx->fillCircle(GYMBTN_X, GYMBTN_Y, r + 4, lerp565(gold, UI_WHITE, 5, 8));
  gfx->fillCircle(GYMBTN_X, GYMBTN_Y, r, gold);
  gfx->drawCircle(GYMBTN_X, GYMBTN_Y, r, ink);
  int bx = GYMBTN_X, by = GYMBTN_Y;
  gfx->fillTriangle(bx, by - 15, bx - 13, by, bx + 13, by, UI_BAR_WARN);
  gfx->fillTriangle(bx, by + 15, bx - 13, by, bx + 13, by, UI_BAR_WARN);
  gfx->drawLine(bx, by - 15, bx + 13, by, UI_INK); gfx->drawLine(bx + 13, by, bx, by + 15, UI_INK);
  gfx->drawLine(bx, by + 15, bx - 13, by, UI_INK); gfx->drawLine(bx - 13, by, bx, by - 15, UI_INK);
  gfx->fillCircle(bx + r - 4, by - r + 4, 9, UI_BAR_BAD);                    // the "!"
  gfx->fillRect(bx + r - 5, by - r - 1, 3, 7, UI_WHITE);
  gfx->fillRect(bx + r - 5, by - r + 8, 3, 2, UI_WHITE);
  return true;
}

bool gymButtonHit(int16_t x, int16_t y) {
  if (!pet.gymChallengeReady()) return false;
  int dx = x - GYMBTN_X, dy = y - GYMBTN_Y;
  return dx * dx + dy * dy <= (GYMBTN_R + 14) * (GYMBTN_R + 14);
}

// announced once a boot, when the challenge is ready and the main screen is up
void gymReadyToast() {
  if (!pet.gymChallengeReady() || uiCurrentScreen() != SCR_MAIN || fpToastUntil) return;
  uint8_t rg = pet.gymChallengeRegion();
  int8_t i = pet.gymChallengeIdx();
  int8_t key = (int8_t)(rg * 16 + i);
  if (gymToastFor == key) return;
  gymToastFor = key;
  fpShowToast(S_GYM_CHALLENGE_FMT, UI_BAR_OK);
  snprintf(fpToastText, sizeof(fpToastText), T(S_GYM_CHALLENGE_FMT), TRAINER_SETS[rg].list[i].name);
  sfxPlay(SFX_VICTORY);
}

static void drawSwipeHints() {
  if (pet.ceremony || confirmUntil || pet.awaitingStarter()) return;
  const int cy = 233;
  const int nudge = ((millis() / 500) % 2) ? 3 : 0;
  uint16_t ink = inkColor();
  {                                          // phase 38: the team, a real button (the swipe still works)
    const int r = TEAMBTN_R, bx = TEAMBTN_X, by = TEAMBTN_Y;
    for (int dy = -r; dy <= r; dy++) {
      int hw = (int)sqrtf((float)(r * r - dy * dy));
      gfx->drawFastHLine(bx - hw, by + dy, 2 * hw + 1, dy < 0 ? UI_BAR_BAD : UI_WHITE);
    }
    gfx->fillRect(bx - r, by - 2, 2 * r + 1, 4, ink);
    gfx->fillCircle(bx, by, 6, UI_WHITE);
    gfx->drawCircle(bx, by, 6, ink);
    gfx->drawCircle(bx, by, r, ink);
  }
  if (drawGymEdge(ink)) return;              // phase 34: the next leader is ready
  if (drawGymDial(ink)) return;              // phase 35: the way there, as a dial
  int rx = 454 - nudge;                      // gym: swipe LEFT, chevron points left
  for (int k = 0; k < 2; k++) {
    gfx->drawLine(rx - k, cy - 10, rx - 8 - k, cy, ink);
    gfx->drawLine(rx - 8 - k, cy, rx - k, cy + 10, ink);
  }
  int bx = rx - 6, by = cy + 24;                      // badge
  gfx->fillTriangle(bx, by - 8, bx - 7, by, bx + 7, by, UI_BAR_WARN);
  gfx->fillTriangle(bx, by + 8, bx - 7, by, bx + 7, by, UI_BAR_WARN);
  gfx->drawLine(bx, by - 8, bx + 7, by, ink);
  gfx->drawLine(bx + 7, by, bx, by + 8, ink);
  gfx->drawLine(bx, by + 8, bx - 7, by, ink);
  gfx->drawLine(bx - 7, by, bx, by - 8, ink);
}

// Menu icon beside the clock: the name/status band is a button, and nothing
// said so. Right of the time+battery group (at most ~131 px wide, centred).
static void drawMenuHint() {
  if (pet.ceremony || confirmUntil || pet.awaitingStarter()) return;
#ifdef TP_WATCH_LAYOUT
  const int x = 364, y = 20;   // the watch: the top right corner of the glass, inside its rounded corner
#else
  const int x = CX + 78 + (gHeaderTemp ? 6 : 0), y = 22 + (gHeaderTemp ? HEADER_DROP : 0);
#endif
  for (int i = 0; i < 3; i++) gfx->fillRoundRect(x, y + i * 6, 18, 3, 1, inkColor());
}

// Swipe UP opens the creature's card. Drawn AFTER the lower panel (which paints
// over everything below y 312) and only where onSwipeV() allows it: a creature,
// not an egg, with no dialog or food picker open. Nudges upward like the side hints.
void drawUpHint() {
  if (pet.isEgg() || pet.ceremony || confirmUntil || feedMenuUntil || pet.awaitingStarter()) return;
  const int cx = CX, cy = 448 - (((millis() / 500) % 2) ? 3 : 0);
  uint16_t ink = inkColor();
  for (int k = 0; k < 2; k++) {
    gfx->drawLine(cx - 10, cy + 8 + k, cx, cy + k, ink);
    gfx->drawLine(cx, cy + k, cx + 10, cy + 8 + k, ink);
  }
}

void drawHeader(const char *name, uint16_t nameColor, const char *msg) {
  { WView v(WTOP_DY); drawBattery(); }                    // the clock row sits in the top band on the watch
  if (!gDeskOn) {
    drawSwipeHints();
    WView v(WTOP_DY);
    drawMenuHint();
  }
  // narrower than the band so the two top buttons (drawTopBar) stay clear
  // over a painted picture the words get a rim, so they read on leaves, lava and rooftops alike
  if (gOnPainting) {
    const uint16_t rim = gNight || gDarkBg ? UI_BG_NIGHT : UI_WHITE;
    for (int dy = -2; dy <= 2; dy += 2)
      for (int dx = -2; dx <= 2; dx += 2) {
        if (!dx && !dy) continue;
        uiTextFit(UIF_BIG, CX + dx, 48 + 21 + dy, name, rim, 1, 220);
        uiTextFit(UIF_SMALL, CX + dx, 84 + 14 + dy, msg, rim, 1, 220);
      }
  }
  uiTextFit(UIF_BIG, CX, 48 + 21, name, nameColor, 1, 220);
  uiTextFit(UIF_SMALL, CX, 84 + 14, msg, inkColor(), 1, 220);
}

// ceremony animation (10s): farewell = bow with hearts and it
// walks away; runaway = it gets scared and runs off. Replaces the idle.
void drawCeremony() {
  if (!pmd.loaded) { drawPet(); return; }  // fallback if there is no PMD sprite
  uint32_t now = millis();
  float t = pet.ceremonyT();               // 0..1 over the 10s
  bool panic = (pet.ceremony == CER_RUNAWAY);
  int x = CX, y = PET_GROUND;
  uint8_t act = PMD_IDLE;

  if (panic) {
    // sad ending: bluish gloom + rain
    for (int i = 0; i < 46; i++) {
      int rx = (i * 47 + now / 3) % 466;
      int ry = (i * 91 + now / 2) % 470;
      gfx->drawLine(rx, ry, rx - 3, ry + 12, C565(0x6a, 0x84, 0xb0));
    }
    bool fade = false;
    if (t < 0.30f) {                       // head hung low, trembling
      act = pmd.has(PMD_HURT) ? PMD_HURT : PMD_IDLE;
      x = CX + (int)(4 * sinf(now * 0.04f));
    } else {                               // walks away slowly and fades out
      act = pmd.has(PMD_WALKL) ? PMD_WALKL : PMD_IDLE;
      x = CX - (int)(((t - 0.30f) / 0.70f) * (CX + 120));
      fade = (t > 0.6f) && ((now / 160) % 2 == 0);  // blinks toward the silhouette
    }
    drawPmdActZ(pmd, act, x, y, now, true, fade, 5, PET_ZOOM, PET_MAX_PX);  // fade=silhouette: dissolves as it leaves
    // tear falling from the creature
    if (t < 0.55f) {
      int ty = y - 150 + (int)((now / 6) % 40);
      gfx->fillRect(x + 6, ty, 3, 6, C565(0x9a, 0xc4, 0xe8));
    }
    return;
  }

  // epic farewell: pulsing golden halo + sparks and hearts that rise
  int gcy = PET_GROUND - 96;
  for (int k = 0; k < 4; k++) {
    int r = 60 + k * 34 + (int)(10 * sinf(now * 0.02f));
    gfx->drawCircle(CX, gcy, r, C565(0xff, 0xdf, 0x8a));
  }
  for (int i = 0; i < 16; i++) {
    int px = (i * 71 + 28) % 466;
    int py = 410 - (int)((now / 8 + i * 70) % 360);   // rise and reappear at the bottom
    if (py < 30) continue;
    if (i % 4 == 0) drawMap(SPR_HEART, 32, px - 8, py - 8, 1, false);  // little heart
    else gfx->fillRect(px, py, 4, 4, (i % 2) ? C565(0xff, 0xe7, 0x9f) : C565(0xff, 0x9a, 0xc0));
  }

  if (t < 0.45f) {                         // bow / farewell pose
    act = pmd.has(PMD_POSE) ? PMD_POSE : (pmd.has(PMD_NOD) ? PMD_NOD : PMD_IDLE);
  } else {                                 // walks away to the right
    act = pmd.has(PMD_WALKR) ? PMD_WALKR : PMD_IDLE;
    x = CX + (int)(((t - 0.45f) / 0.55f) * (CX + 140));
  }
  drawPmdActZ(pmd, act, x, y, now, true, false, 5, PET_ZOOM, PET_MAX_PX);
  if (pet.showHeart())                     // big heart following the creature
    drawMap(SPR_HEART, 32, x + 50, y - 190, 2, false);
}

// decision dialog (2 stacked buttons): evolve/keep or farewell/stay together
// The two confirm buttons' hit areas, so a test can hold them to UI_TAP_MIN and
// prove they do not overlap without restating the numbers.
void uiConfirmRects(int *b1Top, int *b1Bot, int *b2Top, int *b2Bot) {
  *b1Top = CONFIRM_B1_Y;
  *b1Bot = CONFIRM_B1_Y + CONFIRM_BTN_H;
  *b2Top = CONFIRM_B2_Y;
  *b2Bot = CONFIRM_B2_Y + CONFIRM_BTN_H;
}

// Draws the panel and its two buttons. sub1/sub2 are optional lines between the
// question and the buttons -- what the choice COSTS, which for anything
// irreversible has to be on screen before the tap, not after it.
void drawConfirmPanel(const char *q, const char *sub1, const char *sub2,
                      uint16_t subCol, const char *o1, uint16_t c1, uint16_t t1,
                      const char *o2, uint16_t c2, uint16_t t2) {
  gfx->fillRoundRect(CONFIRM_X, CONFIRM_Y, CONFIRM_W, CONFIRM_H, 16, UI_WHITE);
  gfx->drawRoundRect(CONFIRM_X, CONFIRM_Y, CONFIRM_W, CONFIRM_H, 16, UI_INK);
  uiTextFit(UIF_SMALL, CX, (sub1 || sub2) ? 158 : 176 + 14, q, UI_INK, 1, CONFIRM_W - 24);
  if (sub1) uiTextFit(UIF_TINY, CX, sub2 ? 181 : 190, sub1, subCol, 1, CONFIRM_W - 20);
  if (sub2) uiTextFit(UIF_TINY, CX, 200, sub2, subCol, 1, CONFIRM_W - 20);
  gfx->fillRoundRect(CONFIRM_BTN_X, CONFIRM_B1_Y, CONFIRM_BTN_W, CONFIRM_BTN_H, 12, c1);
  uiTextFit(UIF_SMALL, CX, CONFIRM_B1_Y + 18 + 14, o1, t1, 1, CONFIRM_BTN_W - 20);
  gfx->fillRoundRect(CONFIRM_BTN_X, CONFIRM_B2_Y, CONFIRM_BTN_W, CONFIRM_BTN_H, 12, c2);
  uiTextFit(UIF_SMALL, CX, CONFIRM_B2_Y + 18 + 14, o2, t2, 1, CONFIRM_BTN_W - 20);
}

void drawChoiceDialog() {
  const char *q, *o1, *o2;
  const char *sub1 = nullptr, *sub2 = nullptr;
  uint16_t c1, c2, t1, t2;
  if (choiceKind == 3) {   // retirement on request
    q = T(S_RETIRE_Q); o1 = T(S_FAR_GO); o2 = T(S_FAR_STAY);
    c1 = UI_BAR_WARN; t1 = UI_INK; c2 = UI_BAR_OK; t2 = UI_WHITE;
    // The price, spelled out, and only when there is one: retiring a creature
    // that has already earned its farewell costs nothing and must not claim to.
    // An EARLY one now costs TWO things and says both -- the creature is not
    // banked at all, which is the half a player would not otherwise discover
    // until the party screen came up empty.
    if (!pet.retireIsFree()) { sub1 = T(S_RETIRE_COST); sub2 = T(S_RETIRE_GONE); }
  } else if (choiceKind == 4) {   // evolve or keep
    q = T(S_EVO_Q); o1 = T(S_EVO_TAP); o2 = T(S_EVO_KEEP);
    c1 = UI_BAR_OK; t1 = UI_WHITE; c2 = UI_TRACK_TEXT; t2 = UI_WHITE;
  } else {                // farewell
    q = T(S_FAR_Q); o1 = T(S_FAR_GO); o2 = T(S_FAR_STAY);
    c1 = UI_BAR_WARN; t1 = UI_INK; c2 = UI_BAR_OK; t2 = UI_WHITE;
  }
  drawConfirmPanel(q, sub1, sub2, UI_BAR_BAD, o1, c1, t1, o2, c2, t2);
}

// golden farewell CTA button: "<name> wants to tell you something..."
void drawFarewellButton() {
  uint32_t now = millis();
  int p = (int)(4 * sinf(now * 0.005f));
  int x = FAR_BTN_X - p, y = FAR_BTN_Y - p, w = FAR_BTN_W + 2 * p, h = FAR_BTN_H + 2 * p;
  gfx->fillRoundRect(x, y, w, h, 16, UI_BAR_WARN);
  gfx->drawRoundRect(x, y, w, h, 16, UI_INK);
  char buf[52];
  const char *nm = pet.nick[0] ? pet.nick : DEX_TBL[pet.speciesId].name;
  snprintf(buf, sizeof(buf), T(S_FAREWELL_BTN), nm);
  uiTextFit(UIF_SMALL, CX, y + h / 2 - 8 + 14, buf, UI_INK, 1, FAR_BTN_W - 24);
}

// gloomy runaway CTA button from neglect: "<name> feels abandoned..."
// (sad ending: dark blue-grey, slow muted heartbeat)
void drawRunawayButton() {
  uint32_t now = millis();
  int p = (int)(3 * sinf(now * 0.003f));
  int x = FAR_BTN_X - p, y = FAR_BTN_Y - p, w = FAR_BTN_W + 2 * p, h = FAR_BTN_H + 2 * p;
  gfx->fillRoundRect(x, y, w, h, 16, C565(0x3a, 0x44, 0x5a));
  gfx->drawRoundRect(x, y, w, h, 16, C565(0x70, 0x80, 0x98));
  char buf[52];
  const char *nm = pet.nick[0] ? pet.nick : DEX_TBL[pet.speciesId].name;
  snprintf(buf, sizeof(buf), T(S_RUNAWAY_BTN), nm);
  uiTextFit(UIF_SMALL, CX, y + h / 2 - 8 + 14, buf, C565(0xc8, 0xd2, 0xe0), 1, FAR_BTN_W - 24);
}

// epic evolution animation: radial halo + spinning rays + sprite blink
// accelerating + sparks shooting out + final flash
void drawEvolveFX(uint32_t now) {
  float t = pet.evolveT();          // 0..1
  int cx = CX, cy = PET_GROUND - 96;

  // radial halo that grows and pulses
  int halo = 36 + (int)(t * 150) + (int)(8 * sinf(now * 0.02f));
  for (int k = 0; k < 4; k++) {
    int r = halo - k * 7;
    if (r > 0) gfx->drawCircle(cx, cy, r, UI_WHITE);
  }
  // spinning rays from the centre of the creature
  float base = now * 0.004f;
  for (int i = 0; i < 12; i++) {
    float a = base + i * (float)(PI / 6);
    int len = 90 + (int)(70 * (0.5f + 0.5f * sinf(now * 0.012f + i)));
    gfx->drawLine(cx, cy, cx + (int)(cosf(a) * len), cy + (int)(sinf(a) * len), UI_WHITE);
  }
  // blink between the PREVIOUS and the NEW form (silhouettes), accelerating; at the
  // end (t>0.9) it stays fixed on the new one for the reveal flash
  int period = 60 + (int)(220 * (1.0f - t));
  bool showOld = t < 0.9f && evoPmd.loaded && ((now / period) % 2) == 0;
  if (showOld) drawPmdActZ(evoPmd, PMD_IDLE, cx, PET_GROUND, 0, true, true, 5, PET_ZOOM, PET_MAX_PX);
  else drawPmdActZ(pmd, PMD_IDLE, cx, PET_GROUND, 0, true, true, 5, PET_ZOOM, PET_MAX_PX);
  if (pet.megaEnded) uiTextFit(UIF_SMALL, CX, 400, T(S_MEGA_ENDED), UI_WHITE, 1, 300);
  // sparks shooting out
  for (int i = 0; i < 10; i++) {
    float a = i * (float)(PI / 5) + t * 4.0f;
    int d = (int)((now / 14 + i * 33) % 200);
    int sx = cx + (int)(cosf(a) * d), sy = cy + (int)(sinf(a) * d);
    gfx->fillRect(sx - 2, sy - 2, 5, 5, (i & 1) ? C565(0xff, 0xe0, 0x70) : UI_WHITE);
  }
  // final flash before revealing the new form
  if (t > 0.9f) gfx->fillCircle(cx, cy, (int)(300 * (t - 0.9f) / 0.1f), UI_WHITE);
}

void drawPet() {
  if (pmd.loaded) {
    drawPetPMD();
    return;
  }
  if (mon.loaded) {
    drawPetSD();
    return;
  }
  int fi = flashIdxForDex(pet.speciesId);
  if (fi < 0) {
    // no SD and no flash sprite: clear notice that sprites are missing
    gfx->setTextColor(inkColor());
    gfx->setTextSize(6);
    gfx->setCursor(CX - 18, PET_CY - 80);
    gfx->print("?");
    uiTextFit(UIF_SMALL, CX, PET_CY + 10, T(S_NO_SPRITES), inkColor(), 1, 360);
    uiTextFit(UIF_SMALL, CX, PET_CY + 38, T(S_LOAD_SPRITES), inkColor(), 1, 360);
    return;
  }
  const Species &sp = SPECIES[fi];
  int s = sp.scale;
  int x = CX - 16 * s;
  int y = PET_CY - 16 * s;

  // evolution animation: alternates the silhouette of the previous form and the new one
  if (pet.evolving()) {
    bool flash = (millis() / 300) % 2;
    int16_t showDex = (flash && pet.prevSpeciesId >= 0) ? pet.prevSpeciesId : pet.speciesId;
    int sfi = flashIdxForDex(showDex);
    if (sfi >= 0) {
      const Species &show = SPECIES[sfi];
      drawMap(show.sprite, SPRITE_H, CX - 16 * show.scale, PET_CY - 16 * show.scale, show.scale, flash);
    }
    return;
  }

  PetMood m = pet.mood();
  if (m == MOOD_HAPPY && (millis() / 500) % 2) y -= 6;  // little hop

  drawMap(sp.sprite, SPRITE_H, x, y, s, false);

  // overlaid expressions using the species' anchors
  bool blink = (millis() % 3500 < 300);
  if (m == MOOD_SLEEPING || blink) {
    overlayEye(sp, x, y, s, sp.eyeColL);
    overlayEye(sp, x, y, s, sp.eyeColR);
  }
  if (m == MOOD_EATING) overlayMouth(sp, x, y, s, true);
  else if (m == MOOD_SAD) overlayMouth(sp, x, y, s, false);

  if (pet.showHeart()) drawHeartFloat(x + 16 * s, y);
}

// ---------- bath scene ----------

#define BATH_PLAY_MS 10000UL   // the bubble game, from the first pop
#define BATH_RESPAWN_MS 400     // a popped bubble comes back this much later
#define BATH_RISE_DIV 90        // ms per pixel a bubble rises

static void bathSpawn(int i, uint32_t now, bool low) {
  int cx = (int)beh.x;
  bubbles[i].x = cx - 70 + random(140);
  bubbles[i].y = petGround() - (low ? random(40) : random(150));
  bubbles[i].r = 8 + random(16);
  bubbles[i].ph = random(64);
  bubbles[i].born = now;
  bubbles[i].popAt = 0;
}

static int bathBubbleX(int i, float t) { return bubbles[i].x + (int)(sinf(t + bubbles[i].ph) * 6); }
static int bathBubbleY(int i, uint32_t now) { return bubbles[i].y - (int)((now - bubbles[i].born) / BATH_RISE_DIV); }

// where bubble i is right now (for the tests)
void bathBubblePos(int i, int *x, int *y) { uint32_t now = millis(); *x = bathBubbleX(i, now / 220.0f); *y = bathBubbleY(i, now); }

void startBath() {
  if (pet.isEgg() || pet.sleeping || pet.ceremony || bathUntil || sweepUntil || pet.atWork()) return;
  uint32_t now = millis();
  bathUntil = now + 3000;
  bathPending = true;
  bathPlay = false;
  bathPops = 0;
  if (bathKind == 1) for (int i = 0; i < 14; i++) bathSpawn(i, now, false);   // the shower (kind 0) is water, not bubbles
  else for (int i = 0; i < 14; i++) bubbles[i].popAt = now;              // nothing left to pop
}

// a finger on a bubble pops it; the first pop stretches the wash into a game
bool bathTap(int16_t x, int16_t y) {
  uint32_t now = millis();
  if (!bathUntil || now + 300 > bathUntil) return false;
  if (bathKind != 1) return false;   // a shower: a tap is a pat, as anywhere else
  float t = now / 220.0f;
  for (int i = 0; i < 14; i++) {
    if (bubbles[i].popAt) continue;
    int dx = x - bathBubbleX(i, t), dy = y - bathBubbleY(i, now), r = bubbles[i].r + 12;   // a little forgiving
    if (dx * dx + dy * dy > r * r) continue;
    bubbles[i].popAt = now;
    if (bathPops < 255) bathPops++;
    if (!bathPlay) { bathPlay = true; bathUntil = now + BATH_PLAY_MS; }
    sfxPlay(SFX_PLAY);
    return true;
  }
  return y < 312;   // a miss over the landscape is not a pat on the head mid-shower
}

static void bathRing(int bx, int by, int r, uint16_t rim, uint16_t rimIn) {
  // A bubble is a clear sphere: only the rim is drawn (the creature shows
  // through), with a bright glint at the upper left and a faint one opposite.
  // The old white disc with a dark dot read as an eyeball.
  gfx->drawCircle(bx, by, r, rim);
  gfx->drawCircle(bx, by, r - 1, rimIn);
  for (float a = 3.45f; a < 4.35f; a += 0.13f)         // glint arc, upper left
    gfx->fillRect(bx + (int)(cosf(a) * r * 0.62f), by + (int)(sinf(a) * r * 0.62f), 2, 2, UI_WHITE);
  gfx->fillCircle(bx - r * 45 / 100, by - r * 45 / 100, r / 7 + 1, UI_WHITE);
  gfx->fillRect(bx + r * 35 / 100, by + r * 35 / 100, 2, 2, rimIn);   // faint opposite glint
}

// pop: the ring swells and thins out while droplets fly off it (p: 0..1)
static void bathBurst(int bx, int by, int r, float p, uint8_t ph, uint16_t rim, uint16_t rimIn) {
  if (p < 0.5f) gfx->drawCircle(bx, by, r + (int)(r * p * 0.8f), rim);
  for (int k = 0; k < 6; k++) {
    float a = k * 1.0472f + ph * 0.1f;
    float d = r * (0.9f + p * 1.6f);
    gfx->fillRect(bx + (int)(cosf(a) * d), by + (int)(sinf(a) * d), 2, 2, (k & 1) ? rimIn : UI_WHITE);
  }
}

void drawBath() {
  uint32_t now = millis();
  if (timeUp(now, bathUntil)) {
    bathUntil = 0;
    if (bathPending) {
      bathPending = false;
      uint8_t h0 = pet.hygiene;
      if (bathKind == 1) pet.bubbleBath();
      else pet.clean(WASH_SHOWER);
      washToast(pet.hygiene - h0);
      bathKind = 0;
      // playing with the bubbles cheers it up a little: a point of joy per two pops, at most 10
      if (bathPops) pet.joy = (uint8_t)min(100, pet.joy + min(10, bathPops / 2));
      bathPlay = false;
      // joy pose once clean
      if (pmd.has(PMD_POSE)) {
        beh.mode = 2;
        beh.act = PMD_POSE;
        beh.t0 = now;
        beh.until = now + pmdActTotalMs(pmd.acts[PMD_POSE]) * 2;
      }
    }
    return;
  }
  uint32_t left = bathUntil - now;
  if (bathKind != 1) {                                     // the quick wash: a shower over it
    const uint16_t pipe = C565(0xa8, 0xb0, 0xbc), water = C565(0x9f, 0xd4, 0xf4), drop = C565(0xdf, 0xf4, 0xff);
    const int hx = CX, hy = 112;
    gfx->fillRect(hx - 4, hy - 12, 8, 10, pipe);                      // a short stub: a pipe to the top would cross the header
    gfx->fillRoundRect(hx - 34, hy - 4, 68, 14, 7, pipe);              // the shower head
    gfx->drawRoundRect(hx - 34, hy - 4, 68, 14, 7, UI_INK);
    bool flowing = left > 500;                                         // the water stops at the end
    for (int k = 0; k < 9; k++) {
      int x = hx - 28 + k * 7;
      int y0 = hy + 12, y1 = petGround() - 6;
      if (!flowing) y0 += (int)((500 - left) / 500.0f * (y1 - y0));   // the last of it falls away
      int sway = (int)(sinf(now * 0.01f + k) * 2);
      for (int y = y0 + (int)((now / 4 + k * 13) % 18); y < y1; y += 18)
        gfx->drawFastVLine(x + sway + (y - hy) / 40 * ((k & 1) ? 1 : -1), y, 10, (k & 1) ? water : drop);
    }
    if (flowing) for (int k = 0; k < 6; k++) {                         // splashes at its feet
      int sx = CX - 50 + k * 20, ph = (int)((now / 90 + k * 3) % 6);
      gfx->drawLine(sx, petGround() - 2, sx - 3 - ph, petGround() - 6 - ph, drop);
      gfx->drawLine(sx, petGround() - 2, sx + 3 + ph, petGround() - 6 - ph, drop);
    }
    for (int k = 0; k < 3; k++)                                        // a little steam
      gfx->fillCircle(CX - 60 + k * 60 + (int)(sinf(now * 0.002f + k) * 8), 150 - (int)((now / 40 + k * 30) % 50), 8, lerp565(water, UI_WHITE, 6, 8));
    return;
  }
  const uint16_t rim = C565(0x8f, 0xd0, 0xf0), rimIn = C565(0xdf, 0xf4, 0xff);
  float t = now / 220.0f;
  bool ending = left <= 800;
  float p = ending ? (800 - (int)left) / 800.0f : 0;
  for (int i = 0; i < 14; i++) {
    auto &b = bubbles[i];
    if (b.popAt) {                                         // popped by a finger
      uint32_t age = now - b.popAt;
      if (age < 300) bathBurst(bathBubbleX(i, t), bathBubbleY(i, b.popAt), b.r, age / 300.0f, b.ph, rim, rimIn);
      else if (bathPlay && !ending && age > BATH_RESPAWN_MS) bathSpawn(i, now, true);   // a new one rises
      continue;
    }
    int bx = bathBubbleX(i, t), by = bathBubbleY(i, now);
    if (bathPlay && !ending && by < 110) { bathSpawn(i, now, true); continue; }   // floated away: another
    if (ending) bathBurst(bx, by, b.r, p, b.ph, rim, rimIn);   // the end of the wash pops the rest
    else bathRing(bx, by, b.r, rim, rimIn);
  }
  if (bathPlay) {                                          // the pop count, top centre
    char c[8];
    snprintf(c, sizeof(c), "%u", (unsigned)bathPops);
    bathRing(CX - 26, 124, 12, rim, rimIn);
    uiText(UIF_MID, CX - 8, 134, c, inkColor(), 0);
  }
}

// ---------- PMD pet: behaviour ----------

uint32_t pmdActTotalMs(const PmdAct &a) {
  uint32_t t = 0;
  for (uint8_t i = 0; i < a.frames; i++) t += a.ms[i];
  return t ? t : 100;
}

uint8_t pmdFrameAt(const PmdAct &a, uint32_t t, bool loop) {
  uint32_t total = pmdActTotalMs(a);
  if (!loop && t >= total) return a.frames - 1;
  t %= total;
  uint8_t i = 0;
  // At most one step per frame: with every duration 0 this used to spin forever
  // and freeze the game. The loader rejects zeros too; this is the second guard.
  for (uint8_t n = 0; n < a.frames && t >= a.ms[i]; n++) {
    t -= a.ms[i];
    i = (i + 1) % a.frames;
  }
  return i;
}

// draws an action anchored by its base (centre-x, ground) and returns its scale
// draws an action of a specific PmdMon (m); drawPmdAct uses the global pmd.
// zoom100 scales on top of the integer base scale (100 = unchanged, 150 = 1.5x).
// Pixel edges are floored from the fractional position, so a fractional zoom
// leaves no gaps between neighbouring pixels. maxPx caps the drawn height when
// zoomed, so a tall action cannot run up into the header.
void drawPmdActZ(PmdMon &m, uint8_t actId, int cx, int groundY, uint32_t t, bool loop, bool sil,
                 uint8_t maxS, uint16_t zoom100, uint16_t maxPx) {
  const PmdAct &a = m.acts[actId];
  if (!a.frames) return;
  uint8_t sBase = m.acts[PMD_IDLE].h ? 170 / m.acts[PMD_IDLE].h : 5;
  if (sBase < 2) sBase = 2;
  if (sBase > maxS) sBase = maxS;
  uint8_t s = sBase;
  while (s > 2 && a.h * s > 250) s--;  // actions with a large frame (attack)
  uint32_t sc = (uint32_t)s * zoom100;                 // scale x100
  if (zoom100 > 100 && a.h * sc > (uint32_t)maxPx * 100) sc = (uint32_t)maxPx * 100 / a.h;
  uint8_t fi = pmdFrameAt(a, t, loop);
  const uint8_t *fr = a.data + (uint32_t)fi * a.w * a.h;
  // anchor by the feet (a.base), not by canvas height: that way actions
  // with different padding (Hurt, Eat...) all end up at the same ground height
  int x0 = cx - (int)(a.w * sc / 200), y0 = groundY - (int)((a.base ? a.base : a.h) * sc / 100);
  // painted pixels per row, to find the head for a hat (see SprTop)
  uint8_t rowCnt[256];
  uint16_t rowSum[256];
  for (int r = 0; r < a.h; r++) {
    const uint8_t *row = fr + r * a.w;
    int ya = y0 + (int)(r * sc / 100), yb = y0 + (int)((r + 1) * sc / 100);
    rowCnt[r] = 0; rowSum[r] = 0;
    for (int c = 0; c < a.w; c++) {
      uint8_t idx = row[c];
      if (idx == 0xFF) continue;
      rowCnt[r]++; rowSum[r] += c;
      int xa = x0 + (int)(c * sc / 100), xb = x0 + (int)((c + 1) * sc / 100);
      gfx->fillRect(xa, ya, xb - xa, yb - ya, sil ? INK_K : m.pal[idx]);
    }
  }
  // The head is the first row nearly as solid as the widest one: ear tips and
  // antennae are thin rows above it, and a hat on them floats in the air.
  uint8_t maxCnt = 0;
  for (int r = 0; r < a.h; r++) if (rowCnt[r] > maxCnt) maxCnt = rowCnt[r];
  uint8_t need = maxCnt * 45 / 100 < 2 ? 2 : maxCnt * 45 / 100;
  int hr = -1;
  for (int r = 0; r < a.h && hr < 0; r++) if (rowCnt[r] >= need) hr = r;
  gSprTop.ok = hr >= 0;
  if (hr >= 0) {
    gSprTop.y = y0 + (int)(hr * sc / 100);
    gSprTop.x = x0 + (int)(((uint32_t)rowSum[hr] * 2 / rowCnt[hr] + 1) * sc / 200);
    gSprTop.w = (int)(rowCnt[hr] * sc / 100);
    gSprTop.sc = sc;
  }
}
void drawPmdActM(PmdMon &m, uint8_t actId, int cx, int groundY, uint32_t t, bool loop, bool sil, uint8_t maxS) {
  drawPmdActZ(m, actId, cx, groundY, t, loop, sil, maxS, 100, 0);
}
void drawPmdAct(uint8_t actId, int cx, int groundY, uint32_t t, bool loop, bool sil, uint8_t maxS) {
  drawPmdActM(pmd, actId, cx, groundY, t, loop, sil, maxS);
}

// picks the creature's next whim when it is content
void behNext() {
  uint32_t now = millis();
  beh.t0 = now;
  if (behToy(now)) return;
  int r = random(100);
  if (r < 35 && (pmd.has(PMD_WALKL) || pmd.has(PMD_WALKR))) {
    beh.mode = 1;  // walk
    beh.targetX = walkPickX(random(PET_X_MAX - PET_X_MIN + 1));   // anywhere along the ground
    beh.ty = depthPick(random(PET_DEPTH_FAR + PET_DEPTH_NEAR + 1));   // and somewhere in the depth of it
    beh.until = now + 15000;
  } else if (r < 60) {
    // random gesture among the available ones
    // (Hop excluded: jumps too high; Sit excluded: looks backwards)
    static const uint8_t flair[] = { PMD_POSE, PMD_NOD, PMD_BREATH };
    uint8_t pick[3], n = 0;
    for (uint8_t f : flair)
      if (pmd.has(f)) pick[n++] = f;
    if (n) {
      beh.mode = 2;
      beh.act = pick[random(n)];
      beh.until = now + pmdActTotalMs(pmd.acts[beh.act]);
      return;
    }
    beh.mode = 0;
    beh.until = now + 2000 + random(3000);
  } else {
    beh.mode = 0;  // look straight ahead
    beh.until = now + 2000 + random(3000);
  }
}

// Sparkles circling a Mega companion: stateless, a function of the clock only
static void drawMegaAura(int cx, int ground, uint32_t now) {
  const uint16_t a = C565(0xb8, 0x9c, 0xff), b = C565(0xff, 0xff, 0xff);
  for (int i = 0; i < 8; i++) {
    float ang = now * 0.0016f + i * (float)(PI / 4);
    int px = cx + (int)(cosf(ang) * (70 + (i & 1) * 22)), py = ground - 96 + (int)(sinf(ang) * 62);
    if (((now / 220 + i) & 3) == 0) { gfx->fillRect(px - 5, py, 12, 2, b); gfx->fillRect(px, py - 5, 2, 12, b); }
    else gfx->fillRect(px - 2, py - 2, 5, 5, (i & 1) ? a : b);
  }
}

void drawPetPMD() {
  if (pet.atWork()) { drawAwaySign(); return; }
  uint32_t now = millis();

  if (pet.evolving()) {
    drawEvolveFX(now);
    return;
  }
  if (evoPmd.loaded) evoPmd.unload();  // evolution finished: free the previous form
  pet.megaEnded = false;

  PetMood m = pet.mood();
  uint8_t act;
  bool loop = true;
  if (m == MOOD_SLEEPING && pmd.has(PMD_SLEEP)) {
    act = PMD_SLEEP;
    beh.mode = 0;
  } else if (m == MOOD_EATING && pmd.has(PMD_EAT)) {
    act = PMD_EAT;
    beh.t0 = 0;
  } else if (m == MOOD_SAD && pmd.has(PMD_HURT)) {
    act = PMD_HURT;
  } else {
    // content: the planner decides (idle / walk / gesture)
    if (hatAdjust) { beh.mode = 0; beh.until = now + 1000; }   // hold still for the hat
    if (timeUp(now, beh.until)) behNext();
    if (beh.mode == 1) {
      const float d = beh.targetX - beh.x, dy = beh.ty - beh.y;
      if (fabsf(d) < 4 && fabsf(dy) < 3) {
        behNext();
        act = PMD_IDLE;
      } else {
        if (fabsf(d) >= 4) { beh.x += (d > 0 ? 3.0f : -3.0f); beh.faceR = d > 0; }
        beh.y = depthStep(beh.y, beh.ty);   // closes in at the same time
        act = beh.faceR ? PMD_WALKR : PMD_WALKL;
      }
    } else {
      act = (beh.mode == 2) ? beh.act : PMD_IDLE;
      loop = false;
    }
    if (!pmd.has(act)) act = PMD_IDLE;
  }

  drawAccBack();                       // a cape or wings go behind it (placed by the last frame)
  if (pet.megaActive()) drawMegaAura((int)beh.x, petGround(), now);
  drawPmdActZ(pmd, act, (int)beh.x, petGround(), now - beh.t0, loop || act == PMD_IDLE, false, 5,
              petZoom(), PET_MAX_PX);
  drawHat(act);
  drawAccFront();

  if (pet.showHeart()) {
    int hx, hy;
    petHeadAnchor(PMD_IDLE, hx, hy);
    drawHeartFloat(hx, hy);
  }
}

// animated sprite from the SD: integer zoom per pixel, frames at their own pace
void drawPetSD() {
  int s = mon.scale;
  int w = mon.w * s, h = mon.h * s;
  int x = CX - w / 2;
  int y = PET_CY - h / 2;

  bool sil = false;
  if (pet.evolving()) {
    sil = (millis() / 300) % 2;
  } else if (pet.mood() == MOOD_HAPPY && (millis() / 500) % 2) {
    y -= 6;  // little hop
  }

  uint16_t fm = mon.frameMs ? mon.frameMs : 100;
  uint16_t fi = pet.sleeping ? 0 : (millis() / fm) % mon.frames;
  const uint8_t *fr = mon.data + (uint32_t)fi * mon.w * mon.h;
  for (int r = 0; r < mon.h; r++) {
    const uint8_t *row = fr + r * mon.w;
    for (int c = 0; c < mon.w; c++) {
      uint8_t idx = row[c];
      if (idx == 0xFF) continue;
      gfx->fillRect(x + c * s, y + r * s, s, s, sil ? INK_K : mon.pal[idx]);
    }
  }

  // emotes instead of expressions (imported sprites have no anchors)
  if (pet.showHeart()) drawHeartFloat(x + w / 2, y);
}

// closed eye: erases the 3x4 eye and draws the eyelid
void overlayEye(const Species &sp, int x, int y, int s, int col) {
  gfx->fillRect(x + col * s, y + sp.eyeRow * s, 3 * s, 4 * s, sp.bodyColor);
  gfx->fillRect(x + col * s, y + (sp.eyeRow + 2) * s, 3 * s, s, INK_K);
}

// erases the base smile and paints an open mouth (eating) or a frown (sad)
void overlayMouth(const Species &sp, int x, int y, int s, bool open) {
  int mc = sp.mouthCol, mr = sp.mouthRow;
  gfx->fillRect(x + (mc - 3) * s, y + mr * s, 7 * s, 2 * s, sp.bodyColor);
  if (open) {
    gfx->fillRect(x + (mc - 2) * s, y + mr * s, 5 * s, 2 * s, INK_K);
  } else {
    gfx->fillRect(x + (mc - 2) * s, y + mr * s, 5 * s, s, INK_K);
    gfx->fillRect(x + (mc - 3) * s, y + (mr + 1) * s, s, s, INK_K);
    gfx->fillRect(x + (mc + 3) * s, y + (mr + 1) * s, s, s, INK_K);
  }
}

void drawPoops() {
  if (sweepUntil) return;      // drawSweep() has them
  for (int i = 0; i < pet.poops; i++) {
    const int px = 36 + i * 46, py = 244;
    drawMap(SPR_POOP, 32, px, py, 2, false);
    // two flies circle each pile on out-of-phase, off-round orbits
    const uint32_t t = millis();
    for (int f = 0; f < 2; f++) {
      float a = t * (f ? -0.0071f : 0.0053f) + i * 2.1f + f * 3.0f;
      int fx = px + 32 + (int)(cosf(a) * (24 + f * 6));
      int fy = py + 24 + (int)(sinf(a * 1.7f) * (14 + f * 4));
      bool up = ((t / 70 + f * 3 + i) & 1) != 0;   // wing flutter
      gfx->fillRect(fx, fy, 3, 3, INK_K);
      gfx->fillRect(fx - 1, fy - (up ? 2 : 1), 2, 2, UI_WHITE);
      gfx->fillRect(fx + 2, fy - (up ? 2 : 1), 2, 2, UI_WHITE);
    }
  }
}

// ---------- the broom (phase 32) ----------

#define SWEEP_MS 2000

void startSweep() {
  if (!pet.poops || sweepUntil || bathUntil || pet.ceremony || pet.atWork()) return;
  sweepStart = millis();
  sweepUntil = sweepStart + SWEEP_MS;
  sweepN = pet.poops;
  sfxPlay(SFX_TAP);
}

// A broom sweeps from right to left along the bottom left, pushing the piles
// ahead of it; they shrink away, dust puffs trail it, and it ends in a sparkle.
void drawSweep() {
  if (!sweepUntil) return;
  uint32_t now = millis();
  if (timeUp(now, sweepUntil)) {
    sweepUntil = 0;
    uint8_t h0 = pet.hygiene;
    if (pet.sweep()) {
      sfxPlay(SFX_HEART);
      if (pet.hygiene > h0) { fpShowToast(S_SWEPT_FMT, UI_BAR_OK); fpToastNum = pet.hygiene - h0; }
      else fpShowToast(S_SWEPT, UI_BAR_OK);
    }
    return;
  }
  uint32_t t = now - sweepStart;
  float p = t / (float)(SWEEP_MS - 400);             // the sweep itself; the last 400 ms sparkle
  if (p > 1) p = 1;
  int bx = 260 - (int)(p * 300);                    // the bristles' left edge
  const int ground = 306;
  static uint32_t lastSwish = 0;
  if (p < 1 && now - lastSwish > 380) { lastSwish = now; sfxPlay(SFX_TAP); }
  for (int i = 0; i < sweepN; i++) {                 // the piles: still there, or pushed and shrinking
    int px = 36 + i * 46, py = 244;
    if (bx > px + 40) { drawMap(SPR_POOP, 32, px, py, 2, false); continue; }
    int pushed = px + 40 - bx;
    if (pushed > 70) continue;                      // gone
    int s = pushed < 30 ? 2 : 1;
    int qx = bx - (s == 2 ? 44 : 28), qy = s == 2 ? py : py + 32;
    drawMap(SPR_POOP, 32, qx, qy, s, false);
    for (int f = 0; f < 2; f++)                      // the flies leave
      gfx->fillRect(px + 30 + f * 14 + pushed / 2, py - pushed - f * 10, 3, 3, INK_K);
  }
  const uint16_t dust = C565(0xc8, 0xbe, 0xae);
  for (int k = 0; k < 6; k++) {                      // dust behind the broom
    int age = (int)((t / 60 + k * 7) % 10);
    int dx = bx + 70 + k * 9 + age * 2, dy = ground - 6 - age * 2 - (k & 1) * 5;
    int r = 6 - age / 2;
    if (r > 0 && dx < 300) gfx->fillCircle(dx, dy, r, dust);
  }
  if (p < 1) {                                       // the broom: a handle up to the right, the bristles
    int sway = (int)(sinf(t * 0.025f) * 6);
    int hx = bx + 70 + sway, hy = ground - 26;
    for (int w = -2; w <= 2; w++) gfx->drawLine(hx + w, hy, hx + 70 + w, hy - 110, C565(0xb0, 0x7a, 0x45));
    gfx->drawLine(hx - 3, hy, hx + 67, hy - 110, UI_INK);
    gfx->fillRect(hx - 8, hy - 4, 18, 8, C565(0xe0, 0xb8, 0x60));          // the band
    gfx->drawRect(hx - 8, hy - 4, 18, 8, UI_INK);
    gfx->fillTriangle(bx, ground, bx + 92, ground, hx, hy + 2, C565(0xf8, 0xd9, 0x90));
    gfx->drawLine(bx, ground, bx + 92, ground, UI_INK);   // the outline
    gfx->drawLine(bx, ground, hx, hy + 2, UI_INK);
    gfx->drawLine(bx + 92, ground, hx, hy + 2, UI_INK);
    for (int k = 1; k < 8; k++) gfx->drawLine(hx, hy + 4, bx + k * 12 + sway / 3, ground - 1, C565(0xe0, 0xb8, 0x60));
  } else {                                           // a sparkle where the piles were
    for (int i = 0; i < sweepN; i++) {
      int sx = 68 + i * 46, sy = 272, r = 4 + (int)((t / 50 + i * 3) % 8);
      gfx->drawFastHLine(sx - r, sy, 2 * r + 1, UI_WHITE);
      gfx->drawFastVLine(sx, sy - r, 2 * r + 1, UI_WHITE);
      gfx->fillCircle(sx, sy, 2, C565(0xff, 0xd9, 0x5e));
    }
  }
}

// A gauge ring round a button: a dark well with the level lit in the bar colours, filling clockwise from the
// top. Dots, not an arc routine, so the cost stays a few hundred small circles a frame.
static void drawGauge(int cx, int cy, uint8_t val) {
  const int N = 60, R = 24;
  static float C[N], S[N];
  static bool ready = false;
  if (!ready) { for (int k = 0; k < N; k++) { const float a = k * 6.2831853f / N - 1.5707963f; C[k] = cosf(a); S[k] = sinf(a); } ready = true; }
  const uint16_t well = C565(34, 38, 58);
  const uint16_t fill = (val >= 50) ? UI_BAR_OK_PALE : (val >= 25) ? UI_BAR_WARN : UI_BAR_BAD;
  const int lit = (val * N + 50) / 100;
  for (int k = 0; k < N; k++) gfx->fillCircle(cx + (int)lroundf(R * C[k]), cy + (int)lroundf(R * S[k]), 3, well);
  for (int k = 0; k < lit; k++) gfx->fillCircle(cx + (int)lroundf(R * C[k]), cy + (int)lroundf(R * S[k]), 2, fill);
}

// The stat a button's ring shows, or -1 for none (the map has no ring).
static int buttonGauge(int i) {
  return i == BTN_FOOD ? pet.fullness : i == BTN_LIGHT ? pet.energy : i == BTN_BATH ? pet.hygiene : i == BTN_PLAY ? pet.joy : -1;
}

void drawButtons() {
  // Soft pastel disc per icon (indexed by BTN_*), a darker ring of the same hue and a drop shadow, so the
  // row reads as raised buttons; the gauge ring round it shows the matching stat.
  const uint16_t tint[BTN_COUNT]   = { C565(255, 230, 224), C565(255, 244, 204),
                                       C565(220, 238, 255), C565(255, 226, 240), C565(222, 244, 222) };
  const uint16_t accent[BTN_COUNT] = { C565(232, 110, 96), C565(232, 180, 60),
                                       C565(90, 160, 220), C565(226, 100, 150), C565(90, 170, 100) };
  for (int i = 0; i < BTN_COUNT; i++) {
    bool off = uiButtonDisabled(i);   // asleep only LIGHT works
    const int cx = buttons[i].cx, cy = buttons[i].cy;
    const int g = buttonGauge(i);
    if (g >= 0) drawGauge(cx, cy, (uint8_t)g);
    if (!pet.sleeping) {
      gfx->fillCircle(cx + 1, cy + 3, 20, gNight ? C565(8, 10, 20) : C565(150, 144, 128));
      gfx->fillCircle(cx, cy, 20, tint[i]);
      gfx->fillCircle(cx - 5, cy - 9, 6, UI_WHITE);   // gloss
      gfx->drawCircle(cx, cy, 19, accent[i]);
    }
    gfx->drawCircle(cx, cy, 20, inkColor());
    if (!off) drawMap(buttons[i].icon, 16, cx - 16, cy - 16, 2, false);   // 32 px in a 40 px disc
  }
}

const char *eggMsg() {
  switch (pet.eggCracks()) {
    case 0: return T(S_EGG_TOUCH);
    case 1: return T(S_EGG_MOVES);
    default: return T(S_EGG_ALMOST);
  }
}

// Where a creature's head is, for the Zs and hearts that leave it: x is the
// sprite's centre, y the top of the given action's frame, worked out the way
// drawPmdActZ() scales it. With no PMD sprite loaded it is a fixed guess.
void petHeadAnchor(uint8_t actId, int &hx, int &hy) {
  if (!pmd.loaded) { hx = CX + 30; hy = PET_CY - 40; return; }
  const PmdAct &a = pmd.has(actId) ? pmd.acts[actId] : pmd.acts[PMD_IDLE];
  uint8_t s = pmd.acts[PMD_IDLE].h ? 170 / pmd.acts[PMD_IDLE].h : 5;
  if (s < 2) s = 2;
  if (s > 5) s = 5;
  while (s > 2 && a.h * s > 250) s--;
  uint32_t sc = (uint32_t)s * petZoom();
  if (a.h * sc > (uint32_t)PET_MAX_PX * 100) sc = (uint32_t)PET_MAX_PX * 100 / (a.h ? a.h : 1);
  hx = (int)beh.x;
  hy = petGround() - (int)((a.base ? a.base : a.h) * sc / 100) + 6;
}

// Snoring: Zs drift up and to the right from the creature's head, growing as
// they rise. Three are in flight at once, staggered, so there is always one
// leaving. Replaces a static "Zz" and the "Zzz..." status line.
void drawSnore() {
  uint32_t now = millis();
  int hx, hy;
  petHeadAnchor(PMD_SLEEP, hx, hy);
  const uint32_t PERIOD = 2700;
  for (int i = 0; i < 3; i++) {
    float p = ((now + i * (PERIOD / 3)) % PERIOD) / (float)PERIOD;   // 0 at the head, 1 gone
    int x = hx + (int)(p * 56) + (int)(sinf(p * 9.0f + i) * 5);
    int y = hy - (int)(p * 78);
    uint8_t sz = p < 0.34f ? 2 : (p < 0.67f ? 3 : 4);
    if (p > 0.92f) continue;                                    // gone before the top edge
    gfx->setTextSize(sz);
    gfx->setTextColor(INK_K);                                   // 1 px shadow so it reads on any sky
    gfx->setCursor(x + 1, y + 1);
    gfx->print("Z");
    gfx->setTextColor(UI_WHITE);
    gfx->setCursor(x, y);
    gfx->print("Z");
  }
}

// One heart of half-width 2r centred on x, drawn from two lobes and a point, with
// a dark rim so it reads on any background and a glint like the bubbles have.
static void drawHeartShape(int x, int y, int r) {
  const uint16_t rim = C565(0x5a, 0x10, 0x28), fill = C565(0xff, 0x5c, 0x7c);
  for (int pass = 0; pass < 2; pass++) {
    int rr = pass ? r : r + 1;
    uint16_t c = pass ? fill : rim;
    gfx->fillCircle(x - r, y, rr, c);
    gfx->fillCircle(x + r, y, rr, c);
    gfx->fillTriangle(x - 2 * r - (pass ? 0 : 1), y + r / 3, x + 2 * r + (pass ? 0 : 1), y + r / 3,
                      x, y + 3 * r + (pass ? 0 : 1), c);
  }
  gfx->fillCircle(x - r - r / 3, y - r / 3, r / 4 + 1, UI_WHITE);   // glint
}

// Affection: one heart floats up from the head, swelling slightly as it rises,
// over the whole HEART_MS the pet stays "pleased". The same idea as the snoring
// Zs, so the two read as one family.
void drawHeartFloat(int hx, int hy) {
  uint32_t age = HEART_MS - pet.heartLeftMs();           // ms since the heart began
  if (age >= HEART_MS) return;
  float p = age / (float)HEART_MS;                       // 0 at the head, 1 gone
  int x = hx + 10 + (int)(sinf(p * 6.0f) * 7);
  int y = hy - (int)(p * 66);
  drawHeartShape(x, y, 3 + (int)(p * 3));
}

const char *statusMsg() {
  if (pet.atWork()) return T(pet.onTrip() ? S_ON_TRIP : S_AT_WORK);
  if (pet.evolving()) return T(S_EVOLVING);
  if (bathUntil) return "Splish splash!";  // universal onomatopoeia
  if (pet.sleeping) return pet.lightOn ? T(S_ST_LIGHT) : pet.isRestHour() ? T(S_ST_RESTING) : "";   // the Zs say the rest
  if (pet.eating()) return T(S_EATING);
  if (pet.showHeart()) return T(S_LIKES);
  if (pet.sickness == SICK_STOMACH) return T(S_ST_STOMACH);
  if (pet.sickness == SICK_COLD) return T(S_ST_COLD);
  if (pet.fullness < 25) return T(S_HUNGRY);
  if (pet.hygiene < 25) return T(S_NEEDS_BATH);
  if (pet.energy < 25) return T(S_EXHAUSTED);
  if (pet.joy < 25) return T(S_SAD);
  if (pet.isLonely()) return T(S_ST_LONELY);
  if (pet.grumpy) return T(S_ST_GRUMPY);
  if (pet.isBored()) return T(S_ST_BORED);
  if (pet.weight > 60) return T(S_CHUBBY);
  if (pet.isExcited()) return T(S_ST_EXCITED);
  if (pet.wearingSet() >= 0) return T(S_ST_STYLISH);
  if (pet.shiny && pet.ageMinutes < 15) return T(S_IS_SHINY);
  return T(S_HAPPY);
}

// draws an n x n pixel map scaled; silhouette=true paints it in ink
// An 8bpp indexed avatar, same shape as the badge art: 0xFF is transparent.
void drawAvatar(uint8_t which, int x, int y, int s) {
  const AvatarArt &a = AVATARS[which % AVATAR_COUNT];
  for (int r = 0; r < AVATAR_PX; r++)
    for (int c = 0; c < AVATAR_PX; c++) {
      uint8_t v = a.idx[r * AVATAR_PX + c];
      if (v == 0xFF) continue;
      gfx->fillRect(x + c * s, y + r * s, s, s, a.pal[v]);
    }
}

// The food, held in front of the creature and eaten in EAT_BITES bites. Each
// bite takes a round chunk out of the icon, the food jolts and a few crumbs
// fly; the last bite takes what is left. Progress comes from the pet's own
// eat timer, so the animation can never outlive or undershoot the eating mood.
#define EAT_BITES 4
void drawEatFood() {
  if (!pet.eating()) return;
  static const char *const *const ICONS[4] = { SPR_ICON_FOOD, SPR_ICON_BERRY_B,
                                               SPR_ICON_BERRY_G, SPR_ICON_CANDY };
  // 0-3 the free ones; 10 + FoodId a serving from the bag
  const char *const *ic = eatItem >= 10 && eatItem < 10 + FOOD_COUNT ? SPR_FOODS[eatItem - 10]
                                                                      : ICONS[eatItem < 4 ? eatItem : 0];
  uint32_t el = EAT_ANIM_MS - pet.eatLeftMs();
  // bite k lands at BITE_AT[k] ms and the food jolts for 160 ms after it
  static const uint16_t BITE_AT[EAT_BITES] = { 350, 900, 1450, 2000 };
  // chunk taken by each bite: centre and radius, in icon pixels
  static const int8_t BITE_X[EAT_BITES] = { 13, 3, 12, 8 };
  static const int8_t BITE_Y[EAT_BITES] = { 5, 7, 12, 8 };
  static const uint8_t BITE_R[EAT_BITES] = { 5, 5, 6, 10 };
  uint8_t bites = 0;
  int jolt = 0;
  for (uint8_t k = 0; k < EAT_BITES; k++) {
    if (el >= BITE_AT[k]) {
      bites = k + 1;
      uint32_t since = el - BITE_AT[k];
      if (since < 160) jolt = (since < 80) ? 3 : 1;
    }
  }
  if (bites >= EAT_BITES) return;   // the last bite finished it
  int cx = pmd.loaded ? (int)beh.x : CX;
  const int S = 4, x0 = cx - 8 * S, y0 = petGround() - 88 + jolt;
  for (int r = 0; r < 16; r++)
    for (int c = 0; c < 16; c++) {
      char ch = ic[r][c];
      if (ch == '.') continue;
      bool gone = false;
      for (uint8_t k = 0; k < bites && !gone; k++) {
        int dx = c - BITE_X[k], dy = r - BITE_Y[k];
        gone = dx * dx + dy * dy <= BITE_R[k] * BITE_R[k];
      }
      if (!gone) gfx->fillRect(x0 + c * S, y0 + r * S, S, S, spriteColor(ch));
    }
  // crumbs: a short spray from the bite that just landed
  for (uint8_t k = 0; k < bites; k++) {
    uint32_t since = el - BITE_AT[k];
    if (since >= 380) continue;
    int bx = x0 + BITE_X[k] * S, by = y0 + BITE_Y[k] * S;
    for (int i = 0; i < 3; i++) {
      int dx = (i - 1) * (6 + (int)(since / 14)) + (BITE_X[k] > 8 ? 6 : -6);
      int dy = -4 + (int)(since * since / 3600) - i * 3;
      gfx->fillRect(bx + dx, by + dy, 3, 3, spriteColor(ic[8][8] == '.' ? 'w' : ic[8][8]));
    }
  }
}

void drawMap(const char *const *map, int n, int x, int y, int s, bool silhouette) {
  for (int r = 0; r < n; r++) {
    for (int c = 0; c < n; c++) {
      char ch = map[r][c];
      if (ch == '.') continue;
      gfx->fillRect(x + c * s, y + r * s, s, s, silhouette ? INK_K : spriteColor(ch));
    }
  }
}

// ===========================================================================
// Fun Pack: eight extra minigames, the medicine, and the status helpers.
//
// Reached from the training panel's MORE GAMES row. Each game follows the shape
// of the originals -- start -> tap -> render -> finish -- and the reward is
// Pet::applyMiniResult() in pet.cpp, which funpack_test drives directly. The
// state lives in fp* globals of its own so nothing here can disturb the ball
// game's gameOpen/gameScore/hitTime.
// ===========================================================================

#define FP_GROUND 376          // drawGameScene()'s horizon
#define FP_DEX_DIGLETT 50
#define FP_DEX_VOLTORB 100

// The game lists. TRAIN shows four categories -- STRENGTH, SPEED, DEFENCE and
// FUN -- and each opens a list of the games that train it, the original trainer
// first. Adding a game, or a whole category, is one more entry in FP_CATS.
#define FPM_X 63
#define FPM_Y 76
#define FPM_W 340
#define FPM_H 316
#define FPM_ROWS 8          // slots: two columns of four
#define FPM_ROW_H 56
#define FPM_ROW_Y(i) (FPM_Y + 56 + (i) * (FPM_ROW_H + 8))
enum : uint8_t { FP_CAT_ATK = 0, FP_CAT_SPE, FP_CAT_DEF, FP_CAT_BRAIN, FP_CAT_FUN, FP_CAT_ARCADE, FP_CAT_COUNT };
// an entry is a MINI_* game, or one of the original three
enum : uint8_t { FP_G_BAG = 100, FP_G_REACT, FP_G_BALL, FP_G_PRIZES, FP_G_BOARD, FP_G_NONE = 255 };
static const uint8_t FP_CATS[FP_CAT_COUNT][FPM_ROWS] = {
  { FP_G_BAG,     MINI_MOLE,  MINI_MAZE,    MINI_BALLOON, MINI_ROLL,   MINI_RUNNER, MINI_KEEPY, FP_G_NONE },   // strength
  { FP_G_REACT,   MINI_DROP,  MINI_ROPE,    MINI_FLAPPY,  MINI_SHAKE,  MINI_SLED,   FP_G_NONE,  FP_G_NONE },   // speed
  { FP_G_BALL,    MINI_CATCH, MINI_BALANCE, MINI_BRICK,   MINI_SHIELD, MINI_FALLS,  FP_G_NONE,  FP_G_NONE },   // defence
  { MINI_WHO,     MINI_MEMORY, MINI_SIMON,  MINI_QUIZ,    MINI_SLIDE,  MINI_SONG,   FP_G_NONE,  FP_G_NONE },   // brain
  { MINI_DANCE,   MINI_HIDE,  MINI_LR,      MINI_HL,      MINI_PEEK,   MINI_CLEAN,  MINI_RUN,   FP_G_NONE },   // fun: joy and bond (RUN is hidden until it is found)
  { MINI_BUBBLES, MINI_DRAW,  MINI_MERGE,   MINI_GEARS,   FP_G_PRIZES, FP_G_BOARD,  FP_G_NONE,  FP_G_NONE },   // arcade, its prize counter and records
};

// shared state (only one game is open at a time)
uint16_t fpScore = 0;
uint8_t fpMisses = 0;
uint32_t fpOverUntil = 0;
bool fpNewHi = false;
uint8_t fpGain = 0;
float fpHitX = 0, fpHitY = 0;
uint32_t fpHitTime = 0;
uint32_t fpEndAt = 0;          // end of the whole game (0 = no limit)
uint32_t fpPhaseUntil = 0;     // end of the current phase (show, reveal...)
uint8_t fpPhase = 0;
int8_t fpPick = -1, fpAnswer = -1;
bool fpGood = false;
uint8_t fpLives = 3;
// left/right and higher/lower
uint8_t fpCard = 5, fpNextCard = 5;
// who's that pokemon
int16_t fpWhoDex = 1;
int16_t fpWhoOpt[3] = { 1, 2, 3 };
// berry drop
#define FP_DROP_MAX 4
static const int16_t FP_LANE_X[5] = { 113, 173, 233, 293, 353 };
uint8_t fpLane = 2;
bool fpDropAlive[FP_DROP_MAX];
bool fpDropRock[FP_DROP_MAX];
uint8_t fpDropLane[FP_DROP_MAX];
uint32_t fpDropBorn[FP_DROP_MAX];
uint32_t fpSpawnAt = 0;
// mole pop
static const int16_t FP_HOLE_X[6] = { 133, 233, 333, 133, 233, 333 };
static const int16_t FP_HOLE_Y[6] = { 196, 196, 196, 296, 296, 296 };
bool fpHoleBad[6];
uint32_t fpHoleUntil[6];
// jump rope
uint32_t fpJumpAt = 0;
float fpRopePhase = 0;
uint32_t fpRopeLastMs = 0;
// dance
#define FP_NOTE_MAX 6
uint32_t fpNoteAt[FP_NOTE_MAX];
uint8_t fpNoteDir[FP_NOTE_MAX];
bool fpNoteAlive[FP_NOTE_MAX];
uint32_t fpNextBeat = 0;
uint8_t fpBeats = 0;
StrId fpJudge = S_GOOD;
// hide and seek
uint8_t fpBushSlot[5] = { 0, 1, 2, 3, 4 };   // position of each bush
uint8_t fpBushN = 3;                   // 3 bushes, a 4th from 6 points, a 5th from 14
uint8_t fpHideBush = 0;                // the bush it is under
uint8_t fpSwapA = 0, fpSwapB = 1, fpSwapsLeft = 0;
uint32_t fpSwapStart = 0, fpSwapMs = 500;

enum : uint8_t { FP_PH_PLAY = 0, FP_PH_SHOW, FP_PH_REVEAL, FP_PH_SHUFFLE };

// Wrap-safe deadlines: millis() wraps after 49 days of uptime.
static bool fpReached(uint32_t now, uint32_t at) { return (int32_t)(now - at) >= 0; }
static bool fpActive(uint32_t now, uint32_t at) { return at && (int32_t)(at - now) > 0; }

// The games that react on the touch going DOWN, like the punching bag: a
// release-resolved tap is ~100 ms late, which is the whole game in these four.
bool funPackTapsOnPress(uint8_t g) {
  return g == MINI_DROP || g == MINI_MOLE || g == MINI_ROPE || g == MINI_DANCE || g == MINI_RUN ||
         g == MINI_RUNNER || g == MINI_PEEK || g == MINI_SONG || g == MINI_KEEPY || g == MINI_GEARS;
}

static uint16_t fpInk() {
  bool night = sceneHour() < 6 || sceneHour() >= 20;
  return night ? UI_INK_NIGHT : UI_INK;
}

static StrId fpGainFmt(uint8_t g) {
  switch (Pet::miniGameStat(g)) {
    case MINI_STAT_ATK: return S_STR_GAIN_FMT;
    case MINI_STAT_DEF: return S_DEF_GAIN_FMT;
    case MINI_STAT_SPE: return S_SPD_GAIN_FMT;
    default: return S_JOY_GAIN_FMT;
  }
}

static StrId fpTitle(uint8_t g) {
  static const StrId T_[MINI_COUNT] = {
    S_GAME_LR, S_GAME_HL, S_GAME_WHO, S_GAME_DROP, S_GAME_MOLE, S_GAME_ROPE, S_GAME_DANCE, S_GAME_HIDE,
    S_GAME_MEMORY, S_GAME_SIMON, S_GAME_FLAPPY, S_GAME_MAZE,
    S_GAME_BALLOON, S_GAME_SHAKE, S_GAME_CATCH, S_GAME_BALANCE, S_GAME_QUIZ, S_GAME_SLIDE, S_GAME_BUBBLES, S_GAME_DRAW,
    S_GAME_MERGE, S_GAME_BRICK, S_GAME_ROLL, S_GAME_RUN,
    S_GAME_SLED, S_GAME_FALLS, S_GAME_RUNNER, S_GAME_PEEK, S_GAME_SONG, S_GAME_KEEPY, S_GAME_CLEAN, S_GAME_SHIELD, S_GAME_GEARS
  };
  return T_[g % MINI_COUNT];
}

// ---------- toasts: sick, medicine ----------

// Takes a plain integer: the generated prototypes sit above the #includes.
const char *walkRankName(uint8_t r) {
  static const StrId N[WALK_RANKS] = { S_RANK_0, S_RANK_1, S_RANK_2, S_RANK_3, S_RANK_4, S_RANK_5, S_RANK_6, S_RANK_7, S_RANK_8 };
  return T(N[r < WALK_RANKS ? r : WALK_RANKS - 1]);
}

void fpShowToast(uint16_t s, uint16_t color) {
  fpToast = (StrId)s;
  fpToastNum = -1;
  fpToastText[0] = 0;
  fpToastColor = color;
  fpToastUntil = millis() + 2500;
}

// THE single answer to "may it play/train/fight right now?", asked by every
// entry point so the rule cannot be enforced in one and forgotten in its twin.
bool fpBlockedBySick() {
  if (pet.atWork()) { sfxPlay(SFX_DENY); fpShowToast(pet.onTrip() ? S_ON_TRIP : S_AT_WORK, UI_BAR_WARN); return true; }
  if (parentBlocksPlay()) return true;
  if (!pet.isSick()) return false;
  sfxPlay(SFX_DENY);
  fpShowToast(S_TOO_SICK, UI_BAR_BAD);
  return true;
}

void giveMedicineFeedback(uint8_t r) {
  switch (r) {
    case PILL_CURED:     fpShowToast(S_MED_CURED, UI_BAR_OK); sfxPlay(SFX_HEART); break;
    case PILL_MORE:      fpShowToast(S_MED_MORE, UI_BAR_WARN); sfxPlay(SFX_EAT); break;
    case PILL_WAIT:      fpShowToast(S_MED_WAIT, UI_BAR_WARN); sfxPlay(SFX_DENY); break;
    case PILL_NEED_BATH: fpShowToast(S_MED_BATH, UI_BAR_WARN); sfxPlay(SFX_EAT); break;
    default:             fpShowToast(S_MED_YUCK, UI_BAR_BAD); sfxPlay(SFX_DENY); break;
  }
}

void drawFpToast() {
  if (!fpToastUntil) return;
  if (timeUp(millis(), fpToastUntil)) { fpToastUntil = 0; return; }
  gfx->fillRoundRect(63, 186, 340, 60, 16, fpToastColor);
  gfx->drawRoundRect(63, 186, 340, 60, 16, UI_INK);
  char b[48];
  if (fpToastText[0]) snprintf(b, sizeof(b), "%s", fpToastText);
  else if (fpToastNum >= 0) snprintf(b, sizeof(b), T(fpToast), (unsigned)fpToastNum);
  else snprintf(b, sizeof(b), "%s", T(fpToast));
  uiTextFit(UIF_SMALL, CX, uiMidY(UIF_SMALL, 186, 60), b, UI_WHITE, 1, 316);
}

// After a wash: how much cleaner it is -- or, with poop still on the floor, the broom.
void washToast(int gained) {
  if (pet.poops) { fpShowToast(S_SWEEP_TOO, UI_BAR_WARN); return; }
  if (gained <= 0) return;                     // already spotless: nothing to report
  fpShowToast(S_CLEAN_GAIN_FMT, UI_BAR_OK);
  fpToastNum = gained;
}

// the germ that floats beside a sick creature
void drawSickGerm() {
  if (!pet.isSick() || pet.isEgg()) return;
  int bob = (int)(sinf(millis() * 0.004f) * 5);
  drawMap(SPR_ICON_GERM, 16, CX + 62, 112 + bob, 2, false);
}

// ---------- shared game pieces ----------

static void fpFinish(uint8_t g) {
  if (fpOverUntil) return;
  fpNewHi = (fpScore > pet.miniHi[g]);
  pet.lastTickets = 0; pet.lastBadge = 0;
  fpGain = pet.applyMiniResult(g, (uint8_t)(fpScore > 250 ? 250 : fpScore));
  sfxPlay(fpNewHi && fpScore > 0 ? SFX_MEDAL : SFX_LEVEL);
  fpOverUntil = millis() + 4000;
}

// Leaving early banks what was earned, as leaveGame() does for the ball.
void fpLeave() {
  if (!fpOverUntil && fpScore > 0) fpFinish(fpGame);
  fpOpen = false;
}

static void fpLoseLife(uint8_t g) {
  sfxPlay(SFX_DENY);
  if (++fpMisses >= fpLives) fpFinish(g);
}

static void fpPoint(uint8_t pts) {
  uint16_t s = fpScore + pts;
  fpScore = s > 250 ? 250 : s;
  sfxPlay(SFX_PLAY);
}

// common header: title, score, record, lives and the hint at the bottom
static void fpHeader(uint8_t g, StrId hint) {
  uint16_t ink = fpInk();
  uiTextFit(UIF_MID, CX, 60, T(fpTitle(g)), ink, 1, 250);
  char score[16], rec[16];
  snprintf(score, sizeof(score), "%u", fpScore);
  snprintf(rec, sizeof(rec), T(S_REC_FMT), pet.miniHi[g]);
  uiText(UIF_BIG, CX - 80, 90, score, ink, 1);
  uiTextFit(UIF_SMALL, CX + 80, 86, rec, ink, 1, 150);
  int lx = CX - (fpLives - 1) * 14;
  for (int i = 0; i < fpLives; i++) {
    if (i < fpLives - fpMisses) gfx->fillCircle(lx + i * 28, 106, 6, UI_BAR_BAD);
    else gfx->drawCircle(lx + i * 28, 106, 6, UI_TRACK_TEXT);
  }
  uiTextFit(UIF_SMALL, CX, 412, T(hint), ink, 1, 280);
  drawExitBtn();
}

static void fpTimeBar(uint32_t now, uint32_t until, uint32_t total, int y) {
  int bw = 260;
  uint32_t left = fpActive(now, until) ? until - now : 0;
  int fw = (int)((uint32_t)bw * (left > total ? total : left) / total);
  gfx->fillRoundRect(CX - bw / 2, y, bw, 12, 5, UI_TRACK_TEXT);
  if (fw > 2) gfx->fillRoundRect(CX - bw / 2, y, fw, 12, 5, left < total / 5 ? UI_BAR_WARN : UI_BAR_OK);
}

// a filled ellipse from horizontal spans (the emulator canvas has no fillEllipse)
static void fpEllipse(int cx, int cy, int rx, int ry, uint16_t col) {
  for (int dy = -ry; dy <= ry; dy++) {
    float k = 1.0f - (float)(dy * dy) / (float)(ry * ry);
    int hw = (int)(rx * sqrtf(k > 0 ? k : 0));
    gfx->drawFastHLine(cx - hw, cy + dy, 2 * hw + 1, col);
  }
}

// a thumbnail centred on (cx, cy); false when the SD does not have it
static bool fpThumb(int16_t dex, int cx, int cy, int s, bool sil) {
  const uint8_t *th = thumbs.get(dex);
  if (!th) return false;
  drawThumb(th, cx - GAL_CELL / 2, cy - GAL_CELL / 2, s, sil);
  return true;
}

// our creature standing on groundY (animated sprite, or a fallback)
static void fpDrawPet(int x, int groundY, uint8_t act, uint8_t maxS) {
  if (pmd.loaded) {
    if (!pmd.has(act)) act = PMD_IDLE;
    drawPmdAct(act, x, groundY, millis(), true, false, maxS);
  } else if (!fpThumb(pet.speciesId, x, groundY - 36, 3, false)) {
    gfx->fillCircle(x, groundY - 30, 28, DEX_TBL[pet.speciesId].accent);
  }
}

static void fpButton(int x, int y, int w, int h, uint16_t col, const char *label, bool lit) {
  gfx->fillRoundRect(x, y, w, h, 12, lit ? lerp565(col, UI_WHITE, 4, 8) : col);
  gfx->drawRoundRect(x, y, w, h, 12, fpInk());
  uiTextFit(UIF_SMALL, x + w / 2, uiMidY(UIF_SMALL, y, h), label, UI_INK, 1, w - 14);
}

static void fpFeedback(int y) {
  if (fpPhase != FP_PH_REVEAL) return;
  uiTextFit(UIF_BIG, CX, y, T(fpGood ? S_YES_GUESS : S_NO_GUESS), fpGood ? UI_BAR_OK : UI_BAR_BAD, 1, 300);
}

static void fpImpact(uint32_t now, int r0, uint16_t col) {
  uint32_t ht = now - fpHitTime;
  if (fpHitTime && ht < 220) gfx->drawCircle((int)fpHitX, (int)fpHitY, r0 + ht / 8, col);
}

// ---------- 1: left or right ----------

static void lrRound() {
  fpPhase = FP_PH_PLAY;
  fpPick = -1;
}

static void lrTap(int16_t x, int16_t y) {
  if (fpPhase != FP_PH_PLAY || y < 300 || y > 372) return;
  if (x >= 90 && x <= 220) fpPick = 0;
  else if (x >= 246 && x <= 376) fpPick = 1;
  else return;
  fpAnswer = (int8_t)random(2);  // where it really looks
  fpGood = (fpPick == fpAnswer);
  if (fpGood) fpPoint(1); else sfxPlay(SFX_DENY);
  fpPhase = FP_PH_REVEAL;
  fpPhaseUntil = millis() + 1000;
}

static void lrRender(uint32_t now) {
  if (fpPhase == FP_PH_REVEAL && fpReached(now, fpPhaseUntil)) {
    if (!fpGood && ++fpMisses >= fpLives) { fpFinish(MINI_LR); return; }
    lrRound();
  }
  drawGameScene();
  fpHeader(MINI_LR, S_LR_HINT);
  uint8_t act = PMD_IDLE;
  if (fpPhase == FP_PH_REVEAL) act = fpAnswer ? PMD_WALKR : PMD_WALKL;
  fpDrawPet(CX, 272, act, 4);
  if (fpPhase == FP_PH_REVEAL) {  // a big arrow the way it looked
    int ax = fpAnswer ? CX + 110 : CX - 110;
    int d = fpAnswer ? 1 : -1;
    gfx->fillTriangle(ax + d * 26, 200, ax - d * 10, 178, ax - d * 10, 222, UI_BAR_WARN);
  }
  fpFeedback(148);
  fpButton(90, 300, 130, 72, C565(0x4f, 0x93, 0xc4), "<", fpPick == 0);
  fpButton(246, 300, 130, 72, C565(0x4f, 0x93, 0xc4), ">", fpPick == 1);
  gfx->flush();
}

// ---------- 2: higher or lower ----------

static void hlRound() {
  fpPhase = FP_PH_PLAY;
  fpPick = -1;
  do { fpNextCard = 1 + random(9); } while (fpNextCard == fpCard);
}

static void hlTap(int16_t x, int16_t y) {
  if (fpPhase != FP_PH_PLAY || y < 314 || y > 372) return;
  if (x >= 80 && x <= 226) fpPick = 0;        // lower
  else if (x >= 240 && x <= 386) fpPick = 1;  // higher
  else return;
  fpGood = (fpPick == 1) == (fpNextCard > fpCard);
  if (fpGood) fpPoint(1); else sfxPlay(SFX_DENY);
  fpPhase = FP_PH_REVEAL;
  fpPhaseUntil = millis() + 1100;
}

static void hlDrawCard(int x, uint8_t v, bool faceUp) {
  uint16_t ink = fpInk();
  gfx->fillRoundRect(x - 48, 140, 96, 132, 12, faceUp ? UI_WHITE : C565(0x4f, 0x93, 0xc4));
  gfx->drawRoundRect(x - 48, 140, 96, 132, 12, ink);
  if (faceUp) {
    char b[3];
    snprintf(b, sizeof(b), "%u", v);
    uiText(UIF_HUGE, x, 232, b, v >= 5 ? UI_BAR_BAD : UI_INK, 1);
  } else {
    gfx->fillCircle(x, 206, 26, UI_WHITE);
    gfx->fillCircle(x, 206, 20, UI_BAR_BAD);
    gfx->fillRect(x - 26, 204, 52, 4, UI_INK);
  }
}

static void hlRender(uint32_t now) {
  if (fpPhase == FP_PH_REVEAL && fpReached(now, fpPhaseUntil)) {
    fpCard = fpNextCard;
    if (!fpGood && ++fpMisses >= fpLives) { fpFinish(MINI_HL); return; }
    hlRound();
  }
  drawGameScene();
  fpHeader(MINI_HL, S_HL_HINT);
  hlDrawCard(CX - 64, fpCard, true);
  hlDrawCard(CX + 64, fpNextCard, fpPhase == FP_PH_REVEAL);
  fpFeedback(306);
  fpButton(80, 314, 146, 58, UI_BAR_OK, T(S_LOWER), fpPick == 0);
  fpButton(240, 314, 146, 58, UI_BAR_WARN, T(S_HIGHER), fpPick == 1);
  gfx->flush();
}

// ---------- 3: who's that pokemon ----------

// Species the player has raised once there are enough of them, otherwise any
// species whose sprite pack is on the card.
static int16_t whoRandomDex() {
  bool known = pet.registeredCount() >= 12;
  for (int tries = 0; tries < 80; tries++) {
    int16_t d = 1 + random(DEX_COUNT);
    if (!regionAvailable(regionOfDex(d))) continue;
    if (!known || pet.isRegistered(d)) return d;
  }
  return 1 + random(151);
}

static uint32_t whoTimeMs() {
  uint32_t cut = (uint32_t)fpScore * 150;
  return cut > 2400 ? 2600 : 5000 - cut;
}

static void whoRound() {
  fpPhase = FP_PH_PLAY;
  fpPick = -1;
  fpWhoDex = whoRandomDex();
  fpAnswer = (int8_t)random(3);
  for (int i = 0; i < 3; i++) {
    if (i == fpAnswer) { fpWhoOpt[i] = fpWhoDex; continue; }
    int16_t d;
    bool dup;
    do {
      d = whoRandomDex();
      if (random(3) == 0) d = 1 + random(DEX_COUNT);   // the odd wild guess
      dup = (d == fpWhoDex);
      for (int j = 0; j < i; j++) dup = dup || d == fpWhoOpt[j];
    } while (dup);
    fpWhoOpt[i] = d;
  }
  fpPhaseUntil = millis() + whoTimeMs();
}

static void whoAnswer(int8_t pick) {
  fpPick = pick;
  fpGood = (pick == fpAnswer);
  if (fpGood) fpPoint(1); else sfxPlay(SFX_DENY);
  fpPhase = FP_PH_REVEAL;
  fpPhaseUntil = millis() + 1300;
}

static void whoTap(int16_t x, int16_t y) {
  if (fpPhase != FP_PH_PLAY) return;
  for (int i = 0; i < 3; i++) {
    int by = 236 + i * 56;
    if (x >= 80 && x <= 386 && y >= by - 4 && y <= by + 50) { whoAnswer((int8_t)i); return; }
  }
}

static void whoRender(uint32_t now) {
  if (fpPhase == FP_PH_PLAY && fpReached(now, fpPhaseUntil)) whoAnswer(-1);  // out of time
  if (fpPhase == FP_PH_REVEAL && fpReached(now, fpPhaseUntil)) {
    if (!fpGood && ++fpMisses >= fpLives) { fpFinish(MINI_WHO); return; }
    whoRound();
  }
  drawGameScene();
  fpHeader(MINI_WHO, S_WHO_HINT);
  bool reveal = fpPhase == FP_PH_REVEAL;
  gfx->fillCircle(CX, 180, 48, reveal ? UI_WHITE : C565(0xff, 0xe7, 0x9f));
  if (!fpThumb(fpWhoDex, CX, 180, 3, !reveal)) uiText(UIF_HUGE, CX, 204, "?", UI_INK, 1);
  for (int i = 0; i < 3; i++) {
    int by = 236 + i * 56;
    uint16_t col = UI_WHITE;
    if (reveal && i == fpAnswer) col = UI_BAR_OK;
    else if (reveal && i == fpPick) col = UI_BAR_BAD;
    fpButton(80, by, 306, 46, col, DEX_TBL[fpWhoOpt[i]].name, false);
  }
  if (fpPhase == FP_PH_PLAY) fpTimeBar(now, fpPhaseUntil, whoTimeMs(), 118);
  gfx->flush();
}

// ---------- 4: berry drop ----------

static void dropSpawn(uint32_t now) {
  for (int i = 0; i < FP_DROP_MAX; i++) {
    if (fpDropAlive[i]) continue;
    fpDropAlive[i] = true;
    fpDropRock[i] = random(100) < 30 + (fpScore > 20 ? 15 : fpScore * 3 / 4);
    fpDropLane[i] = random(5);
    fpDropBorn[i] = now;
    return;
  }
}

static float dropSpeed() {  // px per ms
  float v = 0.11f + fpScore * 0.006f;
  return v > 0.36f ? 0.36f : v;
}

static void dropTap(int16_t x, int16_t y) {
  (void)y;
  if (x < CX && fpLane > 0) fpLane--;
  else if (x >= CX && fpLane < 4) fpLane++;
}

static void dropRender(uint32_t now) {
  if (fpReached(now, fpEndAt)) { fpFinish(MINI_DROP); return; }
  if (fpReached(now, fpSpawnAt)) {
    dropSpawn(now);
    fpSpawnAt = now + 950 - (fpScore > 25 ? 550 : fpScore * 22);
  }
  drawGameScene();
  fpHeader(MINI_DROP, S_DROP_HINT);
  int petX = FP_LANE_X[fpLane];
  float v = dropSpeed();
  for (int i = 0; i < FP_DROP_MAX; i++) {
    if (!fpDropAlive[i]) continue;
    int y = 120 + (int)((now - fpDropBorn[i]) * v);
    int x = FP_LANE_X[fpDropLane[i]];
    if (y >= FP_GROUND - 70 && fpDropLane[i] == fpLane) {  // reaches the creature
      fpDropAlive[i] = false;
      fpHitX = x; fpHitY = y; fpHitTime = now;
      if (fpDropRock[i]) { fpLoseLife(MINI_DROP); if (fpOverUntil) return; }
      else fpPoint(1);
      continue;
    }
    if (y > FP_GROUND) { fpDropAlive[i] = false; continue; }  // hit the ground: no penalty
    if (fpDropRock[i]) {
      gfx->fillCircle(x, y, 17, C565(0x8a, 0x8a, 0x94));
      gfx->drawCircle(x, y, 18, UI_INK);
      gfx->fillCircle(x - 5, y - 5, 4, C565(0xb8, 0xb8, 0xc2));
    } else {
      drawMap((fpDropLane[i] & 1) ? SPR_ICON_BERRY_B : SPR_ICON_FOOD, 16, x - 16, y - 16, 2, false);
    }
  }
  fpDrawPet(petX, FP_GROUND, PMD_IDLE, 3);
  fpImpact(now, 28, UI_BAR_WARN);
  fpTimeBar(now, fpEndAt, 40000, 386);
  gfx->flush();
}

// ---------- 5: mole pop ----------

static uint32_t moleUpMs() {
  uint32_t cut = (uint32_t)fpScore * 25;
  return cut > 650 ? 500 : 1150 - cut;
}

static void moleTap(int16_t x, int16_t y) {
  uint32_t now = millis();
  for (int i = 0; i < 6; i++) {
    if (!fpActive(now, fpHoleUntil[i])) continue;
    int dx = x - FP_HOLE_X[i], dy = y - (FP_HOLE_Y[i] - 20);
    if (dx * dx + dy * dy > 46 * 46) continue;
    fpHoleUntil[i] = 0;
    fpHitX = FP_HOLE_X[i]; fpHitY = FP_HOLE_Y[i] - 20; fpHitTime = now;
    if (fpHoleBad[i]) fpLoseLife(MINI_MOLE);
    else fpPoint(1);
    return;
  }
}

static void moleRender(uint32_t now) {
  if (fpReached(now, fpEndAt)) { fpFinish(MINI_MOLE); return; }
  if (fpReached(now, fpSpawnAt)) {
    uint8_t h = random(6);
    if (!fpActive(now, fpHoleUntil[h])) {
      fpHoleBad[h] = random(100) < 22 + (fpScore > 20 ? 10 : fpScore / 2);
      fpHoleUntil[h] = now + moleUpMs();
    }
    fpSpawnAt = now + 640 - (fpScore > 20 ? 320 : fpScore * 16);
  }
  drawGameScene();
  fpHeader(MINI_MOLE, S_MOLE_HINT);
  uint16_t soil = C565(0x5a, 0x3e, 0x28);
  for (int i = 0; i < 6; i++) {
    int hx = FP_HOLE_X[i], hy = FP_HOLE_Y[i];
    fpEllipse(hx, hy + 6, 44, 14, soil);
    if (fpActive(now, fpHoleUntil[i])) {
      int16_t dex = fpHoleBad[i] ? FP_DEX_VOLTORB : FP_DEX_DIGLETT;
      if (!fpThumb(dex, hx, hy - 22, 2, false)) {
        gfx->fillCircle(hx, hy - 20, 26, fpHoleBad[i] ? UI_BAR_BAD : C565(0xa0, 0x6c, 0x44));
        if (fpHoleBad[i]) gfx->fillRect(hx - 26, hy - 22, 52, 5, UI_WHITE);
      }
    }
    fpEllipse(hx, hy + 14, 46, 8, C565(0x3e, 0x2a, 0x1a));  // front lip
  }
  fpImpact(now, 34, UI_BAR_WARN);
  fpTimeBar(now, fpEndAt, 25000, 344);
  gfx->flush();
}

// ---------- 6: jump rope ----------

static uint32_t ropePeriodMs() {
  uint32_t cut = (uint32_t)fpScore * 32;
  return cut > 760 ? 640 : 1400 - cut;
}

#define FP_JUMP_MS 420

static void ropeTap(int16_t x, int16_t y) {
  (void)x; (void)y;
  uint32_t now = millis();
  if (fpJumpAt && now - fpJumpAt < FP_JUMP_MS) return;  // already in the air
  fpJumpAt = now;
  sfxPlay(SFX_TAP);
}

static void ropeRender(uint32_t now) {
  // the phase moves at the current period; one turn = the rope passes the ground
  uint32_t dt = now - fpRopeLastMs;
  fpRopeLastMs = now;
  fpRopePhase += (float)dt * 6.2832f / (float)ropePeriodMs();
  bool airborne = fpJumpAt && now - fpJumpAt < FP_JUMP_MS;
  if (fpRopePhase >= 6.2832f) {  // the rope reaches the ground
    fpRopePhase -= 6.2832f;
    if (airborne) fpPoint(1);
    else { fpHitX = CX; fpHitY = FP_GROUND - 30; fpHitTime = now; fpLoseLife(MINI_ROPE); if (fpOverUntil) return; }
  }
  drawGameScene();
  fpHeader(MINI_ROPE, S_ROPE_HINT);
  // the rope: a curve between the two hands; at the bottom (cos=1) in front
  float c = cosf(fpRopePhase);
  int ropeY = 236 + (int)(132 * c);
  bool front = c > 0;
  float jt = airborne ? (float)(now - fpJumpAt) / FP_JUMP_MS : 0;
  int lift = airborne ? (int)(sinf(jt * 3.1416f) * 74) : 0;
  auto drawRope = [&]() {
    int px = 70, py = 236;
    for (int i = 1; i <= 16; i++) {
      float t = i / 16.0f;
      int x = 70 + (int)(t * 326);
      int y = 236 + (int)((ropeY - 236) * 4 * t * (1 - t));
      gfx->drawLine(px, py, x, y, C565(0xe8, 0x50, 0x3a));
      gfx->drawLine(px, py + 1, x, y + 1, C565(0xe8, 0x50, 0x3a));
      gfx->drawLine(px, py + 2, x, y + 2, C565(0xb5, 0x32, 0x24));
      px = x; py = y;
    }
  };
  gfx->fillRoundRect(58, 222, 14, 30, 5, C565(0x7e, 0x55, 0x30));   // handles
  gfx->fillRoundRect(394, 222, 14, 30, 5, C565(0x7e, 0x55, 0x30));
  if (!front) drawRope();
  fpDrawPet(CX, FP_GROUND - lift, airborne ? PMD_HOP : PMD_IDLE, 3);
  if (front) drawRope();
  fpImpact(now, 30, UI_BAR_BAD);
  gfx->flush();
}

// ---------- 7: dance ----------

#define FP_DANCE_RING_Y 200
#define FP_DANCE_TRAVEL_MS 1300
#define FP_DANCE_NOTES 48       // the song is 48 notes long

static uint32_t danceBeatMs() {
  uint32_t cut = (uint32_t)(fpScore / 6) * 25;
  return cut > 220 ? 400 : 620 - cut;
}

static void danceSpawn(uint32_t arrive) {
  for (int i = 0; i < FP_NOTE_MAX; i++) {
    if (fpNoteAlive[i]) continue;
    fpNoteAlive[i] = true;
    fpNoteAt[i] = arrive;
    fpNoteDir[i] = random(4);
    return;
  }
}

static void danceJudge(StrId j) {
  fpJudge = j;
  fpPhaseUntil = millis() + 450;
}

static void danceTap(int16_t x, int16_t y) {
  (void)x; (void)y;
  uint32_t now = millis();
  int best = -1;
  int32_t bestDt = 100000;
  for (int i = 0; i < FP_NOTE_MAX; i++) {
    if (!fpNoteAlive[i]) continue;
    int32_t d = (int32_t)(now - fpNoteAt[i]);
    if (abs(d) < abs(bestDt)) { bestDt = d; best = i; }
  }
  if (best < 0 || abs(bestDt) > 240) {  // a tap at nothing
    danceJudge(S_MISS);
    fpLoseLife(MINI_DANCE);
    return;
  }
  fpNoteAlive[best] = false;
  if (abs(bestDt) <= 90) { danceJudge(S_PERFECT); fpPoint(2); }
  else if (abs(bestDt) <= 180) { danceJudge(S_GOOD); fpPoint(1); }
  else { danceJudge(S_MISS); fpLoseLife(MINI_DANCE); return; }
  fpHitTime = now;
}

static void danceRender(uint32_t now) {
  // schedule notes so each reaches the ring on a beat
  while (fpBeats < FP_DANCE_NOTES && (int32_t)(fpNextBeat - now) <= FP_DANCE_TRAVEL_MS) {
    danceSpawn(fpNextBeat);
    fpNextBeat += danceBeatMs();
    fpBeats++;
  }
  bool anyAlive = false;
  for (int i = 0; i < FP_NOTE_MAX; i++) {
    if (!fpNoteAlive[i]) continue;
    if ((int32_t)(now - fpNoteAt[i]) > 180) {  // went past untouched
      fpNoteAlive[i] = false;
      danceJudge(S_MISS);
      fpLoseLife(MINI_DANCE);
      if (fpOverUntil) return;
      continue;
    }
    anyAlive = true;
  }
  if (fpBeats >= FP_DANCE_NOTES && !anyAlive) { fpFinish(MINI_DANCE); return; }

  drawGameScene();
  fpHeader(MINI_DANCE, S_DANCE_HINT);
  uint16_t ink = fpInk();
  static const int8_t DX[4] = { -1, 1, 0, 0 };
  static const int8_t DY[4] = { 0, 0, -1, 1 };
  const uint16_t NOTE_COL[4] = { UI_BAR_BAD, UI_BAR_WARN, C565(0x4f, 0x93, 0xc4), UI_BAR_OK };
  bool pulse = fpHitTime && now - fpHitTime < 120;
  gfx->drawCircle(CX, FP_DANCE_RING_Y, 34, ink);
  gfx->drawCircle(CX, FP_DANCE_RING_Y, pulse ? 40 : 36, pulse ? UI_BAR_WARN : ink);
  for (int i = 0; i < FP_NOTE_MAX; i++) {
    if (!fpNoteAlive[i]) continue;
    int32_t left = (int32_t)(fpNoteAt[i] - now);
    float dist = left > 0 ? 34 + 110.0f * left / FP_DANCE_TRAVEL_MS : 34;
    if (dist > 144) continue;
    int nx = CX + (int)(DX[fpNoteDir[i]] * dist);
    int ny = FP_DANCE_RING_Y + (int)(DY[fpNoteDir[i]] * dist);
    gfx->fillCircle(nx, ny, 14, NOTE_COL[fpNoteDir[i]]);
    gfx->drawCircle(nx, ny, 15, ink);
  }
  bool dancing = fpHitTime && now - fpHitTime < 300;
  fpDrawPet(CX, FP_GROUND, dancing ? PMD_HOP : PMD_IDLE, 3);
  if (fpActive(now, fpPhaseUntil)) {
    uint16_t col = fpJudge == S_PERFECT ? UI_BAR_WARN : (fpJudge == S_GOOD ? UI_BAR_OK : UI_BAR_BAD);
    uiTextFit(UIF_BIG, CX, 150, T(fpJudge), col, 1, 300);
  }
  gfx->flush();
}

// ---------- 8: hide and seek ----------

// the slots spread over the glass: 3 bushes 120 px apart, 4 at 96, 5 at 80 (and a little smaller)
static int16_t fpSlotX(uint8_t slot) { const int gap = fpBushN == 3 ? 120 : fpBushN == 4 ? 96 : 80; return CX + (2 * slot - (fpBushN - 1)) * gap / 2; }
static int fpBushScale() { return fpBushN == 3 ? 256 : fpBushN == 4 ? 210 : 176; }   // /256
#define FP_BUSH_Y 268

// Each round is quicker and longer: more swaps, faster swaps, and more bushes as the score grows.
static void hideRound() {
  const uint8_t n = fpScore >= 14 ? 5 : fpScore >= 6 ? 4 : 3;
  if (n != fpBushN) { fpBushN = n; for (uint8_t b = 0; b < 5; b++) fpBushSlot[b] = b; }
  fpPhase = FP_PH_SHOW;
  fpPick = -1;
  fpHideBush = random(fpBushN);
  fpPhaseUntil = millis() + 1100;
  uint8_t swaps = 3 + fpScore / 2;
  fpSwapsLeft = swaps > 12 ? 12 : swaps;
  uint32_t cut = (uint32_t)fpScore * 30;
  fpSwapMs = cut > 360 ? 160 : 520 - cut;   // 520 ms a swap at first, 160 ms at 12 points
}

static void hideNextSwap(uint32_t now) {
  fpSwapA = random(fpBushN);
  do { fpSwapB = random(fpBushN); } while (fpSwapB == fpSwapA);
  fpSwapStart = now;
}

static int hideBushX(uint8_t b, uint32_t now, int *lift) {
  *lift = 0;
  if (fpPhase == FP_PH_SHUFFLE && (b == fpSwapA || b == fpSwapB)) {
    float t = (float)(now - fpSwapStart) / fpSwapMs;
    if (t > 1) t = 1;
    uint8_t other = b == fpSwapA ? fpSwapB : fpSwapA;
    int x0 = fpSlotX(fpBushSlot[b]), x1 = fpSlotX(fpBushSlot[other]);
    *lift = (int)(sinf(t * 3.1416f) * 30) * (b == fpSwapA ? -1 : 1);
    return x0 + (int)((x1 - x0) * t);
  }
  return fpSlotX(fpBushSlot[b]);
}

static void hideTap(int16_t x, int16_t y) {
  if (fpPhase != FP_PH_PLAY || y < FP_BUSH_Y - 60 || y > FP_BUSH_Y + 50) return;
  const int reach = fpBushN == 3 ? 52 : fpBushN == 4 ? 46 : 39;
  for (uint8_t b = 0; b < fpBushN; b++) {
    if (abs(x - fpSlotX(fpBushSlot[b])) > reach) continue;
    fpPick = b;
    fpGood = (b == fpHideBush);
    if (fpGood) fpPoint(1); else sfxPlay(SFX_DENY);
    fpPhase = FP_PH_REVEAL;
    fpPhaseUntil = millis() + 1200;
    return;
  }
}

static void drawBush(int x, int y, int k = 256) {
  uint16_t g1 = C565(0x3c, 0x8a, 0x4c), g2 = C565(0x58, 0xb8, 0x68);
  gfx->fillCircle(x - 28 * k / 256, y + 6 * k / 256, 26 * k / 256, g1);
  gfx->fillCircle(x + 28 * k / 256, y + 6 * k / 256, 26 * k / 256, g1);
  gfx->fillCircle(x, y - 12 * k / 256, 32 * k / 256, g2);
  gfx->fillCircle(x - 12 * k / 256, y - 18 * k / 256, 8 * k / 256, C565(0x8f, 0xd6, 0xb4));
}

static void hideRender(uint32_t now) {
  if (fpPhase == FP_PH_SHOW && fpReached(now, fpPhaseUntil)) {
    fpPhase = FP_PH_SHUFFLE;
    hideNextSwap(now);
  } else if (fpPhase == FP_PH_SHUFFLE && now - fpSwapStart >= fpSwapMs) {
    uint8_t t = fpBushSlot[fpSwapA];
    fpBushSlot[fpSwapA] = fpBushSlot[fpSwapB];
    fpBushSlot[fpSwapB] = t;
    sfxPlay(SFX_TAP);
    if (--fpSwapsLeft == 0) fpPhase = FP_PH_PLAY;
    else hideNextSwap(now);
  } else if (fpPhase == FP_PH_REVEAL && fpReached(now, fpPhaseUntil)) {
    if (!fpGood && ++fpMisses >= fpLives) { fpFinish(MINI_HIDE); return; }
    hideRound();
  }
  drawGameScene();
  fpHeader(MINI_HIDE, S_HIDE_HINT);
  if (fpPhase == FP_PH_SHOW || fpPhase == FP_PH_REVEAL) {  // peeks over its bush
    fpDrawPet(fpSlotX(fpBushSlot[fpHideBush]), FP_BUSH_Y - 34, PMD_IDLE, 2);
  }
  for (uint8_t b = 0; b < fpBushN; b++) {
    int lift;
    int x = hideBushX(b, now, &lift);
    drawBush(x, FP_BUSH_Y + lift, fpBushScale());
    if (fpPhase == FP_PH_REVEAL && b == fpPick && !fpGood)
      gfx->drawCircle(x, FP_BUSH_Y, 50 * fpBushScale() / 256, UI_BAR_BAD);
  }
  fpFeedback(170);
  gfx->flush();
}

// ---------- the game lists ----------

static StrId fpCatTitle(uint8_t c) {
  static const StrId T_[FP_CAT_COUNT] = { S_TR_ATK, S_TR_SPE, S_TR_DEF, S_CAT_BRAIN, S_CAT_FUN, S_CAT_ARCADE };
  return T_[c % FP_CAT_COUNT];
}

static StrId fpEntryName(uint8_t e) {
  if (e == FP_G_BAG) return S_GAME_BAG;
  if (e == FP_G_REACT) return S_GAME_REACT;
  if (e == FP_G_BALL) return S_GAME_BALL;
  if (e == FP_G_PRIZES) return S_PRIZES;
  if (e == FP_G_BOARD) return S_RECORDS;
  return fpTitle(e);
}

// the Eevee run stays out of the lists until the About page has woken it
static bool fpEntryHidden(uint8_t e) { return e == MINI_RUN && !pet.secretRun; }

static uint16_t fpEntryRecord(uint8_t e) {
  if (e == FP_G_BAG) return pet.strHi;
  if (e == FP_G_REACT) return pet.spdHi;
  if (e == FP_G_BALL) return pet.gameHi;
  return e < MINI_COUNT ? pet.miniHi[e] : 0;
}


// -1 = outside the panel, -2 = inside but on no game, else the entry

void funMenuTap(int16_t x, int16_t y) {
  int e = funMenuHit(x, y);
  if (e == -1) { fpMenuCat = 0; trainOpen = true; return; }   // tap outside = back to the categories
  if (e < 0) return;
  sfxPlay(SFX_TAP);
  fpMenuCat = 0;
  if (e == FP_G_BAG) startSack();
  else if (e == FP_G_REACT) startSpeedGame();
  else if (e == FP_G_BALL) startGame();
  else if (e == FP_G_PRIZES) { arcadeView = 1; }
  else if (e == FP_G_BOARD) { arcadeView = 2; boardPage = 0; pet.weekRoll(); }
  else startFunPackGame((uint8_t)e);
}

// ---------- entry / exit ----------

void startFunPackGame(uint8_t g) {
  if (g >= MINI_COUNT || pet.isEgg() || pet.sleeping || pet.ceremony) return;
  if (fpBlockedBySick()) return;
  uint32_t now = millis();
  fpOpen = true;
  fpGame = g;
  fpOverUntil = 0;
  fpScore = 0;
  fpMisses = 0;
  fpNewHi = false;
  fpGain = 0;
  fpHitTime = 0;
  fpLives = (g == MINI_DANCE) ? 5 : 3;
  fpEndAt = 0;
  fpPhase = FP_PH_PLAY;
  fpPhaseUntil = 0;
  fpPick = -1;
  gAccX0 = gAccFresh ? gAccX : 0; gAccY0 = gAccFresh ? gAccY : 0;   // the tilt games start level as the board sits
  switch (g) {
    case MINI_LR: lrRound(); break;
    case MINI_HL: fpCard = 1 + random(9); hlRound(); break;
    case MINI_WHO: whoRound(); break;
    case MINI_DROP:
      fpLane = 2;
      for (int i = 0; i < FP_DROP_MAX; i++) fpDropAlive[i] = false;
      fpSpawnAt = now + 600;
      fpEndAt = now + 40000;
      break;
    case MINI_MOLE:
      for (int i = 0; i < 6; i++) fpHoleUntil[i] = 0;
      fpSpawnAt = now + 500;
      fpEndAt = now + 25000;
      break;
    case MINI_ROPE:
      fpRopePhase = 3.1416f;  // starts at the top: half a turn to get ready
      fpRopeLastMs = now;
      fpJumpAt = 0;
      break;
    case MINI_DANCE:
      for (int i = 0; i < FP_NOTE_MAX; i++) fpNoteAlive[i] = false;
      fpBeats = 0;
      fpNextBeat = now + FP_DANCE_TRAVEL_MS + 400;
      break;
    case MINI_HIDE:
      fpBushN = 3;
      for (uint8_t b = 0; b < 5; b++) fpBushSlot[b] = b;
      hideRound();
      break;
    case MINI_MEMORY: memStart(); break;
    case MINI_SIMON: fpLives = 3; simStart(); break;
    case MINI_FLAPPY: flyStart(); break;
    case MINI_MAZE: mazeStart(); break;
    case MINI_BALLOON: balloonStart(); break;
    case MINI_SHAKE: shakeStart(); break;
    case MINI_CATCH: catchStart(); break;
    case MINI_BALANCE: balanceStart(); break;
    case MINI_QUIZ: quizStartGame(); break;
    case MINI_SLIDE: slideStart(); break;
    case MINI_BUBBLES: bubblesStart(); break;
    case MINI_DRAW: drawStart(); break;
    case MINI_MERGE: mergeStart(); break;
    case MINI_BRICK: brickStart(); break;
    case MINI_ROLL: rollStart(); break;
    case MINI_RUN: eeveeStart(); break;
    case MINI_SLED: sledStart(); break;
    case MINI_FALLS: fallsStart(); break;
    case MINI_RUNNER: runnerStart(); break;
    case MINI_PEEK: peekStart(); break;
    case MINI_SONG: songStart(); break;
    case MINI_KEEPY: keepyStart(); break;
    case MINI_CLEAN: cleanStart(); break;
    case MINI_SHIELD: shieldStart(); break;
    case MINI_GEARS: gearsStart(); break;
  }
  sfxPlay(SFX_TAP);
}

void fpTap(int16_t x, int16_t y) {
  if (fpOverUntil) return;
  if (exitHit(x, y)) { fpLeave(); return; }   // the X quits, keeping what was earned
  if (y < 72) return;                         // the rest of the top strip does nothing
  switch (fpGame) {
    case MINI_LR: lrTap(x, y); break;
    case MINI_HL: hlTap(x, y); break;
    case MINI_WHO: whoTap(x, y); break;
    case MINI_DROP: dropTap(x, y); break;
    case MINI_MOLE: moleTap(x, y); break;
    case MINI_ROPE: ropeTap(x, y); break;
    case MINI_DANCE: danceTap(x, y); break;
    case MINI_HIDE: hideTap(x, y); break;
    default: if (!fpTapPhase12(x, y)) fpTapPhase15(x, y); break;
  }
}

static void fpRenderResult() {
  drawGameScene();
  if (timeUp(millis(), fpOverUntil)) { fpOpen = false; return; }
  uint16_t ink = fpInk();
  uiTextFit(UIF_MID, CX, 140, T(fpTitle(fpGame)), ink, 1, 300);
  char buf[22];
  snprintf(buf, sizeof(buf), T(S_SCORE_FMT), fpScore);
  uiTextFit(UIF_BIG, CX, 192, buf, ink, 1, 340);
  if (fpNewHi && fpScore > 0) {
    uiText(UIF_SMALL, CX, 232, T(S_NEW_RECORD), UI_BAR_WARN, 1);
  } else {
    char rec[20];
    snprintf(rec, sizeof(rec), T(S_RECORD_FMT), pet.miniHi[fpGame]);
    uiText(UIF_SMALL, CX, 232, rec, ink, 1);
  }
  char g[24];
  snprintf(g, sizeof(g), T(fpGainFmt(fpGame)), fpGain);
  uiTextFit(UIF_BIG, CX, 280, g, Pet::miniGameStat(fpGame) == MINI_NO_STAT ? UI_BAR_OK : UI_BAR_BAD, 1, 340);
  if (timeOn(millis(), pet.coinFlashUntil)) {
    char c[10];
    snprintf(c, sizeof(c), "+%u", pet.coinFlash);
    drawMap(SPR_ICON_COIN, 16, CX - 50, 300, 2, false);
    uiText(UIF_BIG, CX - 10, 330, c, UI_BAR_WARN, 0);
  }
  if (pet.lastTickets) {
    char t[24];
    snprintf(t, sizeof(t), "+%u %s", (unsigned)pet.lastTickets, T(S_TICKETS));
    uiTextFit(UIF_SMALL, CX, 368, t, C565(0x4f, 0x93, 0xc4), 1, 300);
  }
  if (pet.lastBadge) {
    static const StrId B[3] = { S_BADGE_1, S_BADGE_2, S_BADGE_3 };
    static const uint16_t BC[3] = { C565(0xc0, 0x80, 0x40), C565(0x90, 0x98, 0xa4), C565(0xe0, 0xa8, 0x00) };
    const char *bt = T(B[pet.lastBadge - 1]);
    int bw = uiTextWidth(UIF_SMALL, bt);
    gfx->fillCircle(CX - bw / 2 - 4, 392, 9, BC[pet.lastBadge - 1]);
    gfx->drawCircle(CX - bw / 2 - 4, 392, 9, UI_INK);
    uiTextFit(UIF_SMALL, CX + 12, 398, bt, BC[pet.lastBadge - 1], 1, 240);
  }
  gfx->flush();
}

void renderFunPack() {
  if (fpGame >= MINI_COUNT) { fpOpen = false; return; }
  if (fpOverUntil) { fpRenderResult(); return; }
  uint32_t now = millis();
  switch (fpGame) {
    case MINI_LR: lrRender(now); break;
    case MINI_HL: hlRender(now); break;
    case MINI_WHO: whoRender(now); break;
    case MINI_DROP: dropRender(now); break;
    case MINI_MOLE: moleRender(now); break;
    case MINI_ROPE: ropeRender(now); break;
    case MINI_DANCE: danceRender(now); break;
    case MINI_HIDE: hideRender(now); break;
    default: if (!fpRenderPhase12(now)) fpRenderPhase15(now); break;
  }
  // a game that just finished drew nothing this frame: show the result now
  if (fpOverUntil) fpRenderResult();
}

// ===========================================================================
// Coins and daily missions: the two round buttons along the top of the main
// screen (missions on the left, the purse on the right) and their panels.
// The rules live in Pet (earnCoins / noteMission), which coins_test drives.
// ===========================================================================

// Just above the step plate's arc (which ends 42 degrees above 9 o'clock) on the
// left, mirrored on the right. Both clear the clock row and the name.
#define TOPBTN_R 22
#define TOPBTN_LX 100
#define TOPBTN_RX 366
#define TOPBTN_Y 72
#define PANEL_X 63
#define PANEL_Y 76
#define PANEL_W 340
#define PANEL_H 316

static bool topBarShown() {
  return !pet.isEgg() && !pet.ceremony && !confirmUntil && !feedMenuUntil && !pet.awaitingStarter();
}

static void drawTopBtn(int cx, const char *const *icon) {
  gfx->fillCircle(cx, TOPBTN_Y, TOPBTN_R, UI_WHITE);
  gfx->drawCircle(cx, TOPBTN_Y, TOPBTN_R, inkColor());
  drawMap(icon, 16, cx - 16, TOPBTN_Y - 16, 2, false);
}

void drawTopBar() {
  if (!topBarShown()) return;
  drawTopBtn(TOPBTN_LX, SPR_ICON_MISSION);
  uint8_t left = 0;
  for (uint8_t i = 0; i < MISSIONS_PER_DAY; i++) if (!pet.missionComplete(i)) left++;
  // Lower outer corner: 208 px from the centre, on the glass. The top corner (231 px)
  // sat on the very edge of the round screen, where the bezel hid it.
  int bx = TOPBTN_LX - 16, by = TOPBTN_Y + 16;
  if (left) {                         // how many are still open today
    gfx->fillCircle(bx, by, 9, UI_BAR_BAD);
    char n[2] = { (char)('0' + left), 0 };
    uiText(UIF_TINY, bx, by + 6, n, UI_WHITE, 1);
  } else {                            // all done: a green tick
    gfx->fillCircle(bx, by, 9, UI_BAR_OK);
    gfx->drawLine(bx - 4, by, bx - 1, by + 3, UI_WHITE);
    gfx->drawLine(bx - 1, by + 3, bx + 4, by - 3, UI_WHITE);
  }
  drawTopBtn(TOPBTN_RX, SPR_ICON_COIN);
  char c[8];
  snprintf(c, sizeof(c), "%lu", (unsigned long)pet.coins);
  int cw = uiTextWidth(UIF_TINY, c) + 12;     // on a pill: it must read over the moon
  gfx->fillRoundRect(TOPBTN_RX - cw / 2, TOPBTN_Y + TOPBTN_R + 2, cw, 19, 9, UI_WHITE);
  gfx->drawRoundRect(TOPBTN_RX - cw / 2, TOPBTN_Y + TOPBTN_R + 2, cw, 19, 9, UI_INK);
  uiText(UIF_TINY, TOPBTN_RX, TOPBTN_Y + TOPBTN_R + 16, c, UI_INK, 1);
  // "+N" rising from the purse while coins arrive
  uint32_t now = millis();
  if (timeOn(now, pet.coinFlashUntil)) {
    uint32_t age = 1800 - (pet.coinFlashUntil - now);
    char f[8];
    snprintf(f, sizeof(f), "+%u", pet.coinFlash);
    uiText(UIF_SMALL, TOPBTN_RX - 64, TOPBTN_Y + 70 - (int)(age / 90), f, UI_BAR_WARN, 1);   // left of the map button, below the name
  }
}

// 1 = missions, 2 = purse, 0 = neither
int topBarHit(int16_t x, int16_t y) {
  if (!topBarShown()) return 0;
  int r2 = (TOPBTN_R + 10) * (TOPBTN_R + 10);
  int dy = y - TOPBTN_Y, dl = x - TOPBTN_LX, dr = x - TOPBTN_RX;
  if (dl * dl + dy * dy <= r2) return 1;
  if (dr * dr + dy * dy <= r2) return 2;
  return 0;
}

static void drawPanelBase() {
#ifdef TP_WATCH_LAYOUT
  {   // the glass is taller than the 466 design rows: the stripes run over all of it, bands included
    WView v(-18);
    for (int y = 0; y < 502; y += 2) gfx->drawFastHLine(0, y, 466, gNight ? 0x0000 : 0x2104);
  }
#else
  for (int y = 0; y < 466; y += 2)
    gfx->drawFastHLine(0, y, 466, gNight ? 0x0000 : 0x2104);
#endif
  gfx->fillRoundRect(PANEL_X, PANEL_Y, PANEL_W, PANEL_H, 18, UI_WHITE);
  gfx->drawRoundRect(PANEL_X, PANEL_Y, PANEL_W, PANEL_H, 18, UI_INK);
}

// ---------- phase 35: the steps panel ----------

static void drawPmBar(int x, int y, int w, int h, uint32_t num, uint32_t den, uint16_t col) {
  gfx->fillRoundRect(x, y, w, h, h / 2, UI_TRACK_TEXT);
  uint32_t fw = den ? (num >= den ? w : (uint32_t)w * num / den) : 0;
  if (fw >= (uint32_t)h) gfx->fillRoundRect(x, y, fw, h, h / 2, col);
}

// the n-th character of a short UTF-8 string (the day letters; zh/ko are 3 bytes each)
static void utf8Nth(const char *s, int n, char *out, size_t cap) {
  int i = 0;
  while (*s) {
    int len = ((uint8_t)*s < 0x80) ? 1 : ((uint8_t)*s < 0xE0) ? 2 : ((uint8_t)*s < 0xF0) ? 3 : 4;
    if (i == n) { size_t m = (size_t)len < cap - 1 ? len : cap - 1; memcpy(out, s, m); out[m] = 0; return; }
    for (int k = 0; k < len && *s; k++) s++;
    i++;
  }
  out[0] = 0;
}

#define STP_FIGHT_Y (PANEL_Y + 218)
#define STP_FIGHT_H 28

// which step of the ladder a leader is: "Medalla 3 de 8", Elite Four, the Champion
static void gymStageText(int8_t i, char *b, size_t n) {
  if (i < TRAINER_GYMS) snprintf(b, n, T(S_GYM_BADGE_FMT), (unsigned)(i + 1));
  else if (i < TRAINER_GYMS + TRAINER_ELITE4) snprintf(b, n, T(S_GYM_ELITE_FMT), (unsigned)(i - TRAINER_GYMS + 1));
  else snprintf(b, n, "%s", T(S_GYM_CHAMPION));
}

#define STP_TOTAL_Y 281
#define STP_PRIZE_Y 296
static_assert(STP_PRIZE_Y <= 300, "the steps panel ends at PANEL_Y + 300");

void renderSteps() {
  drawPanelBase();
  uiTextFit(UIF_MID, CX, PANEL_Y + 34, T(S_STEPS_TITLE), UI_INK, 1, PANEL_W - 80);
  const int L = PANEL_X + 24, W = PANEL_W - 48;
  char b[48];
  // today
  uint32_t today = pet.stepsToday();
  uiText(UIF_SMALL, L, PANEL_Y + 62, T(S_STEPS_TODAY), UI_INK, 0);
  snprintf(b, sizeof(b), "%lu", (unsigned long)today);
  uiText(UIF_MID, L + W, PANEL_Y + 66, b, UI_INK, 2);
  drawPmBar(L, PANEL_Y + 72, W, 8, today, STEP_GOAL, today >= STEP_GOAL ? UI_BAR_WARN : UI_BAR_OK);
  for (uint8_t g = 0; g < STEP_GOALS; g++) {      // the day's 3 goals along the bar: gold once reached
    int mx = L + (int)((uint32_t)W * Pet::stepGoalAt(g) / STEP_GOAL);
    gfx->fillCircle(mx, PANEL_Y + 76, 6, today >= Pet::stepGoalAt(g) ? C565(0xff, 0xcb, 0x05) : UI_WHITE);
    gfx->drawCircle(mx, PANEL_Y + 76, 6, UI_INK);
  }
  // the last 7 days: today on the right
  uiText(UIF_TINY, L, PANEL_Y + 98, T(S_STEPS_WEEK), UI_TRACK_TEXT, 0);
  uint16_t top = 1000;
  for (uint8_t a = 0; a < 7; a++) if (pet.stepsDaysAgo(a) > top) top = pet.stepsDaysAgo(a);
  uint32_t day = pet.lastSeenEpoch / 86400;
  for (int k = 0; k < 7; k++) {
    uint8_t ago = (uint8_t)(6 - k);
    uint16_t v = pet.stepsDaysAgo(ago);
    int x = L + 8 + k * (W - 16) / 7, bw = (W - 16) / 7 - 10, h = (int)((uint32_t)v * 44 / top);
    gfx->fillRect(x, PANEL_Y + 150 - 44, bw, 44, lerp565(UI_TRACK_TEXT, UI_WHITE, 5, 8));
    if (h) gfx->fillRect(x, PANEL_Y + 150 - h, bw, h, ago ? UI_BAR_OK : UI_BAR_WARN);
    char d[8];
    utf8Nth(T(S_DAY_LETTERS), (int)((day - ago + 3) % 7), d, sizeof(d));   // day 0 (1 Jan 1970) was a Thursday
    uiText(UIF_TINY, x + bw / 2, PANEL_Y + 166, d, ago ? UI_TRACK_TEXT : UI_INK, 1);
  }
  // the road to the gym
  uint8_t rg = pet.gymChallengeRegion();
  int8_t gi = pet.gymChallengeIdx();
  if (gi >= 0 && rg < GYM_REGIONS) {
    uiTextFit(UIF_TINY, L, PANEL_Y + 184, T(S_STEPS_TO_GYM), UI_INK, 0, W);   // phase 37: says what this is
    char st[28];
    gymStageText(gi, st, sizeof(st));
    snprintf(b, sizeof(b), "%s - %s", TRAINER_SETS[rg].list[gi].name, st);
    uiTextFit(UIF_TINY, L, PANEL_Y + 199, b, UI_TRACK_TEXT, 0, W);
    uint16_t need = pet.gymStepsNeed((uint8_t)gi);
    drawPmBar(L, PANEL_Y + 204, W - 118, 10, need ? pet.gymSteps : 1, need ? need : 1, C565(0xff, 0xcb, 0x05));   // no steps needed: full
    snprintf(b, sizeof(b), "%u/%u", (unsigned)(pet.gymSteps < need ? pet.gymSteps : need), (unsigned)need);
    uiText(UIF_TINY, L + W, PANEL_Y + 214, b, UI_INK, 2);
    if (pet.gymChallengeReady()) {
      gfx->fillRoundRect(L, STP_FIGHT_Y, W, STP_FIGHT_H, 12, UI_BAR_BAD);
      gfx->drawRoundRect(L, STP_FIGHT_Y, W, STP_FIGHT_H, 12, UI_INK);
      uiTextFit(UIF_SMALL, CX, uiMidY(UIF_SMALL, STP_FIGHT_Y, STP_FIGHT_H), T(S_READY_FIGHT), UI_WHITE, 1, W - 20);
    } else if (pet.gymWalked()) {                          // phase 36: the week is still running
      gymWaitText(b, sizeof(b));
      uiTextFit(UIF_TINY, CX, PANEL_Y + 238, b, UI_BAR_OK, 1, W);
    } else {
      snprintf(b, sizeof(b), T(S_STEPS_TO_FMT), (unsigned)(need - pet.gymSteps));
      uiTextFit(UIF_TINY, CX, PANEL_Y + 238, b, UI_BAR_WARN, 1, W);
    }
  } else {
    uiTextFit(UIF_TINY, CX, PANEL_Y + 206, T(S_ALL_GYMS_DONE), UI_BAR_OK, 1, W);
  }
  // the adventure route: the next stop
  uiText(UIF_TINY, L, PANEL_Y + 266, T(S_ADV_ROUTE), UI_TRACK_TEXT, 0);
  uint16_t an = Pet::advNeed(pet.advStop);
  drawPmBar(L + 150, PANEL_Y + 257, W - 150, 10, pet.advSteps, an, C565(0x4f, 0x93, 0xc4));
  // everything ever walked
  {
    char t[32];
    snprintf(t, sizeof(t), T(S_STEPS_TOTAL_FMT), (unsigned)pet.stepTotal);
    snprintf(b, sizeof(b), "%s - %s", t, walkRankName(pet.walkRank()));
  }
  uiTextFit(UIF_TINY, CX, PANEL_Y + STP_TOTAL_Y, b, UI_INK, 1, W);
  if (uint32_t nextAt = Pet::walkPrizeAt(pet.walkPrize)) {   // phase 40: the next prize
    snprintf(b, sizeof(b), T(S_STEPS_PRIZE_FMT), (unsigned)nextAt);
    uiTextFit(UIF_TINY, CX, PANEL_Y + STP_PRIZE_Y, b, UI_TRACK_TEXT, 1, W);
  }
  drawFpToast();
  gfx->flush();
}

void stepsTap(int16_t x, int16_t y) {
  if (pet.gymChallengeReady() && y >= STP_FIGHT_Y && y <= STP_FIGHT_Y + STP_FIGHT_H &&
      x >= PANEL_X + 24 && x <= PANEL_X + PANEL_W - 24) {   // ready: to the challenge
    sfxPlay(SFX_TAP); stepsOpen = false; gymCardOpen = true; return;
  }
  stepsOpen = false;                                        // anywhere else closes it
}

// ---------- phase 34: the challenge card ----------

#define GCARD_FIGHT_X 103
#define GCARD_LATER_X 243
#define GCARD_BTN_Y 300
#define GCARD_BTN_W 120
#define GCARD_BTN_H 54

void renderGymCard() {
  uint8_t rg = pet.gymChallengeRegion();
  int8_t i = pet.gymChallengeIdx();
  if (rg >= GYM_REGIONS || i < 0) { gymCardOpen = false; return; }
  const Trainer &t = TRAINER_SETS[rg].list[i];
  drawPanelBase();
  const uint16_t accent = typeColor(t.type);
  gfx->fillRoundRect(PANEL_X + 14, PANEL_Y + 14, PANEL_W - 28, 40, 12, accent);
  char b[48];
  snprintf(b, sizeof(b), T(S_GYM_CHALLENGE_FMT), t.name);
  uiTextFit(UIF_MID, CX, uiMidY(UIF_MID, PANEL_Y + 14, 40), b, UI_WHITE, 1, PANEL_W - 50);
  gfx->fillCircle(CX, PANEL_Y + 118, 52, lerp565(accent, UI_WHITE, 6, 8));   // the leader's first creature
  gfx->drawCircle(CX, PANEL_Y + 118, 52, UI_INK);
  if (!fpThumb(t.team[0].dex, CX, PANEL_Y + 118, 1, false)) {
    gfx->fillCircle(CX, PANEL_Y + 118, 26, accent);
  }
  uiTextFit(UIF_SMALL, CX, PANEL_Y + 196, t.place, UI_INK, 1, PANEL_W - 60);
  gymStageText(i, b, sizeof(b));
  uiTextFit(UIF_SMALL, CX, PANEL_Y + 220, b, UI_TRACK_TEXT, 1, PANEL_W - 60);
  gfx->fillRoundRect(GCARD_FIGHT_X, GCARD_BTN_Y, GCARD_BTN_W, GCARD_BTN_H, 12, UI_BAR_BAD);
  gfx->drawRoundRect(GCARD_FIGHT_X, GCARD_BTN_Y, GCARD_BTN_W, GCARD_BTN_H, 12, UI_INK);
  uiTextFit(UIF_SMALL, GCARD_FIGHT_X + GCARD_BTN_W / 2, uiMidY(UIF_SMALL, GCARD_BTN_Y, GCARD_BTN_H), T(S_FIGHT_NOW), UI_WHITE, 1, GCARD_BTN_W - 10);
  gfx->fillRoundRect(GCARD_LATER_X, GCARD_BTN_Y, GCARD_BTN_W, GCARD_BTN_H, 12, UI_BG_DAY);
  gfx->drawRoundRect(GCARD_LATER_X, GCARD_BTN_Y, GCARD_BTN_W, GCARD_BTN_H, 12, UI_INK);
  uiTextFit(UIF_SMALL, GCARD_LATER_X + GCARD_BTN_W / 2, uiMidY(UIF_SMALL, GCARD_BTN_Y, GCARD_BTN_H), T(S_LATER), UI_INK, 1, GCARD_BTN_W - 10);
  drawFpToast();
  gfx->flush();
}

void gymCardTap(int16_t x, int16_t y) {
  bool fight = y >= GCARD_BTN_Y && y <= GCARD_BTN_Y + GCARD_BTN_H && x >= GCARD_FIGHT_X && x <= GCARD_FIGHT_X + GCARD_BTN_W;
  if (!fight) { gymCardOpen = false; sfxPlay(SFX_TAP); return; }   // LATER, or anywhere else
  if (fpBlockedBySick()) return;
  uint8_t rg = pet.gymChallengeRegion();
  int8_t i = pet.gymChallengeIdx();
  if (rg >= GYM_REGIONS || i < 0) { gymCardOpen = false; return; }
  if (!fitToFight()) { sfxPlay(SFX_DENY); fpShowToast(S_NEEDS_CENTER, UI_BAR_WARN); return; }
  sfxPlay(SFX_TAP);
  gymCardOpen = false;
  gymRegion = rg; gymPick = false; gymHard = false; gymPage = (uint8_t)(i / GYM_ROWS);
  pickTrainer = (uint8_t)i;
  pickHard = false;
  pickPage = 0;
  pickDefault(squadCap((uint8_t)i, false));
  pickOpen = true;
}

static StrId missionText(uint8_t m) {
  static const StrId T_[MIS_COUNT] = {
    S_MIS_FEED, S_MIS_FEED_FAV, S_MIS_PLAY, S_MIS_STEPS, S_MIS_BATH,
    S_MIS_PET, S_MIS_TRAIN_ATK, S_MIS_TRAIN_SPE, S_MIS_TRAIN_DEF, S_MIS_SCORE,
    S_MIS_BUBBLE, S_MIS_TEETH, S_MIS_NAP, S_MIS_HOMEMEAL, S_MIS_SCORE, S_MIS_TICKETS,
    S_MIS_CAPSULE, S_MIS_QUIZ, S_MIS_CONTEST, S_MIS_STEPS, S_MIS_PARK, S_MIS_ADV,
    S_MIS_FISH, S_MIS_BEACH, S_MIS_CENTER, S_MIS_COOK, S_MIS_GARDEN, S_MIS_CHORES,
    S_MIS_READ, S_MIS_STUDY, S_MIS_SONG, S_MIS_MAIL, S_MIS_PIGGY, S_MIS_BUY_FOOD,
    S_MIS_SHOP, S_MIS_DECOR
  };
  return T_[m % MIS_COUNT];
}

// The two tabs across the top of the missions panel: today's missions | the adventure.
#define MTAB_Y (PANEL_Y + 12)
#define MTAB_H 34
#define MTAB_W ((PANEL_W - 34) / 2)
#define MTAB_X(i) (PANEL_X + 14 + (i) * (MTAB_W + 6))

static void drawMissionTabs() {
  bool ready = pet.questStepReady();
  for (int i = 0; i < 2; i++) {
    bool on = (i == 1) == questView;
    uint16_t bg = on ? UI_BAR_OK : (i == 1 && ready) ? UI_BAR_WARN : UI_BG_DAY;
    gfx->fillRoundRect(MTAB_X(i), MTAB_Y, MTAB_W, MTAB_H, 12, bg);
    gfx->drawRoundRect(MTAB_X(i), MTAB_Y, MTAB_W, MTAB_H, 12, UI_INK);
    if (on) gfx->drawRoundRect(MTAB_X(i) + 1, MTAB_Y + 1, MTAB_W - 2, MTAB_H - 2, 11, UI_INK);
    uiTextFit(UIF_TINY, MTAB_X(i) + MTAB_W / 2, uiMidY(UIF_TINY, MTAB_Y, MTAB_H), T(i ? S_QUEST : S_MISSIONS_TITLE), UI_INK, 1, MTAB_W - 10);
  }
}

// -1 off the tabs, else 0 (missions) or 1 (adventure)
int missionTabHit(int16_t x, int16_t y) {
  if (y < MTAB_Y - 4 || y > MTAB_Y + MTAB_H + 4) return -1;
  for (int i = 0; i < 2; i++) if (x >= MTAB_X(i) && x <= MTAB_X(i) + MTAB_W) return i;
  return -1;
}

static void drawCheck(int cx, int cy, int r, bool done) {
  if (done) {
    gfx->fillCircle(cx, cy, r, UI_BAR_OK);
    for (int k = 0; k < 2; k++) {
      gfx->drawLine(cx - 5, cy + k, cx - 1, cy + 4 + k, UI_WHITE);
      gfx->drawLine(cx - 1, cy + 4 + k, cx + 6, cy - 4 + k, UI_WHITE);
    }
  } else {
    gfx->drawCircle(cx, cy, r, UI_INK);
    gfx->drawCircle(cx, cy, r - 1, UI_INK);
  }
}

#define MROW_Y(i) (PANEL_Y + 52 + (i) * 37)
#define MROW_H 34
static_assert(MROW_Y(MISSIONS_PER_DAY - 1) + MROW_H <= PANEL_Y + 274, "the missions must leave room for the footer");

void renderMissions() {
  pet.missionsToday();
  drawPanelBase();
  drawMissionTabs();
  if (questView) { renderQuest(); return; }
  for (uint8_t i = 0; i < MISSIONS_PER_DAY; i++) {
    uint8_t m = pet.missionAt(i);
    uint8_t goal = Pet::missionGoal(m);
    bool done = pet.missionComplete(i);
    bool steps = m == MIS_STEPS || m == MIS_STEPS_BIG;
    int y = MROW_Y(i);
    gfx->fillRoundRect(PANEL_X + 14, y, PANEL_W - 28, MROW_H, 10, done ? lerp565(UI_BAR_OK, UI_WHITE, 5, 8) : UI_BG_DAY);
    gfx->drawRoundRect(PANEL_X + 14, y, PANEL_W - 28, MROW_H, 10, UI_INK);
    drawCheck(PANEL_X + 32, y + MROW_H / 2, 9, done);
    char t[48];
    snprintf(t, sizeof(t), T(missionText(m)), (unsigned)(steps ? goal * 100 : goal));
    uiTextFit(UIF_TINY, PANEL_X + 48, uiMidY(UIF_TINY, y, MROW_H), t, UI_INK, 0, PANEL_W - 160);
    char pr[16];
    uint8_t pg = done ? goal : pet.missionProgress(i);
    if (steps) snprintf(pr, sizeof(pr), "%u.%uk/%uk", (unsigned)pg / 10, (unsigned)pg % 10, (unsigned)goal / 10);
    else snprintf(pr, sizeof(pr), "%u/%u", pg, goal);
    uiText(UIF_TINY, PANEL_X + PANEL_W - 52, uiMidY(UIF_TINY, y, MROW_H), pr, UI_INK, 2);
    char rw[8];
    snprintf(rw, sizeof(rw), "+%u", COIN_MISSION);
    uiText(UIF_TINY, PANEL_X + PANEL_W - 22, uiMidY(UIF_TINY, y, MROW_H), rw, done ? UI_BAR_OK : UI_BAR_WARN, 2);
  }
  int fy = PANEL_Y + 274;                     // the footer: the all-done bonus and the purse
  char b[40];
  snprintf(b, sizeof(b), T(S_ALL_MISSIONS_FMT), COIN_ALL_MISSIONS);
  uiTextFit(UIF_SMALL, PANEL_X + 20, uiMidY(UIF_SMALL, fy, 26), b, (pet.missionDone & 0x80) ? UI_BAR_OK : UI_INK, 0, PANEL_W - 150);
  drawMap(SPR_ICON_COIN, 16, PANEL_X + PANEL_W - 104, fy + 5, 1, false);
  char c[12];
  snprintf(c, sizeof(c), "%lu", (unsigned long)pet.coins);
  uiTextFit(UIF_SMALL, PANEL_X + PANEL_W - 84, uiMidY(UIF_SMALL, fy, 26), c, UI_INK, 0, 70);
  gfx->flush();
}

void renderWallet() {
  drawPanelBase();
  drawMap(SPR_ICON_COIN, 16, CX - 92, PANEL_Y + 14, 3, false);
  char c[12];
  snprintf(c, sizeof(c), "%lu", (unsigned long)pet.coins);
  uiText(UIF_BIG, CX - 34, PANEL_Y + 52, c, UI_INK, 0);
  uiTextFit(UIF_SMALL, CX, PANEL_Y + 90, T(S_EARN_TITLE), UI_INK, 1, PANEL_W - 60);
  char l[48];
  int y = PANEL_Y + 118;
  const int step = 25;
  uiTextFit(UIF_TINY, CX, y, T(S_EARN_PLAY), UI_INK, 1, PANEL_W - 50); y += step;
  snprintf(l, sizeof(l), T(S_COINS_TODAY_FMT), (unsigned)(COIN_DAILY_CAP - pet.coinsCapLeft()), (unsigned)COIN_DAILY_CAP);
  uiTextFit(UIF_TINY, CX, y, l, UI_INK, 1, PANEL_W - 50); y += step;
  snprintf(l, sizeof(l), T(S_EARN_STEPS_FMT), (unsigned)COIN_PER_1000_STEPS);
  uiTextFit(UIF_TINY, CX, y, l, UI_INK, 1, PANEL_W - 50); y += step;
  snprintf(l, sizeof(l), T(S_EARN_DAILY_FMT), (unsigned)COIN_DAILY_BONUS);
  uiTextFit(UIF_TINY, CX, y, l, UI_INK, 1, PANEL_W - 50); y += step;
  snprintf(l, sizeof(l), T(S_EARN_MISSION_FMT), (unsigned)COIN_MISSION);
  uiTextFit(UIF_TINY, CX, y, l, UI_INK, 1, PANEL_W - 50); y += step;
  snprintf(l, sizeof(l), T(S_EARN_BADGE_FMT), (unsigned)COIN_BADGE);
  uiTextFit(UIF_TINY, CX, y, l, UI_INK, 1, PANEL_W - 50); y += step;
  snprintf(l, sizeof(l), T(S_EARN_BED_FMT), (unsigned)COIN_BEDTIME);
  uiTextFit(UIF_TINY, CX, y, l, UI_INK, 1, PANEL_W - 50);
  gfx->flush();
}

// ===========================================================================
// Shop, bag and hats. The purse button opens a small hub (SHOP / BAG / HOW TO
// EARN). Ownership, prices and the nudge live in Pet (coins_test drives them);
// this is the drawing and the touch.
// ===========================================================================

#define SHOP_PER_PAGE 4
#define SHOP_ROW_Y(i) (PANEL_Y + 70 + (i) * 54)
#define SHOP_ROW_H 48
#define SHOP_NAV_Y (PANEL_Y + 306)     // phase 38: big enough for a finger, just under the last row
#define SHOP_NAV_R 26
#define SHOP_PREV_X (PANEL_X + 52)
#define SHOP_NEXT_X (PANEL_X + PANEL_W - 52)
// the hat-moving pad, drawn over the lower panel of the main screen
#define PAD_CX CX
#define PAD_CY 372
#define PAD_GAP 64
#define PAD_VGAP 48
#define PAD_R 26

static StrId hatName(uint8_t h) {
  static const StrId T_[HAT_COUNT] = {
    S_HAT_CAP, S_HAT_BOW, S_HAT_FLOWER, S_HAT_BEANIE, S_HAT_PARTY,
    S_HAT_STRAW, S_HAT_WITCH, S_HAT_SANTA, S_HAT_TOPHAT, S_HAT_CROWN,
    S_HAT_CHEF, S_HAT_PIRATE, S_HAT_CATEARS, S_HAT_BUNNY, S_HAT_HEADPHONES,
    S_HAT_GRAD, S_HAT_WREATH, S_HAT_HELMET, S_HAT_BERET, S_HAT_VIKING, S_HAT_ARCADE, S_HAT_VISOR
  };
  return T_[h % HAT_COUNT];
}

// the lowest painted row of a 16x16 map: a hat stands on it
static int mapBottomRow(const char *const *m) {
  for (int r = 15; r > 0; r--)
    for (int c = 0; c < 16; c++)
      if (m[r][c] != '.') return r;
  return 15;
}

// Puts the worn hat on the sprite just drawn by drawPmdActZ(), whose real top
// it recorded in gSprTop. Walking right mirrors the player's sideways nudge,
// since the sprite itself is mirrored.
void drawHat(uint8_t act) {
  int8_t hat = (shopOpen && mirrorItem >= 0 && tryHat >= 0) ? tryHat : pet.hatOn;   // trying one on
  if (hat < 0 || hat >= HAT_COUNT || !gSprTop.ok || pet.isEgg()) return;
  const char *const *m = SPR_HATS[hat];
  int hs = gSprTop.sc >= 300 ? 4 : 3;       // follows the sprite zoom: 48-64 px
  int dx = pet.hatOffX();
  if (act == PMD_WALKR) dx = -dx;
  int x = gSprTop.x + dx - 8 * hs;
  int y = gSprTop.y + (int)(gSprTop.sc * 3 / 100) + pet.hatOffY() - (mapBottomRow(m) + 1) * hs;
  drawMap(m, 16, x, y, hs, false);
}

static void drawCoinsLine(int y) {
  char c[12];
  snprintf(c, sizeof(c), "%lu", (unsigned long)pet.coins);
  int w = uiTextWidth(UIF_SMALL, c) + 30;
  drawMap(SPR_ICON_COIN, 16, CX - w / 2, y - 18, 1, false);
  uiText(UIF_SMALL, CX - w / 2 + 22, y, c, UI_INK, 0);
}

static void drawPageNav(uint8_t page, uint8_t pages) {
  if (pages < 2) return;
  for (int k = 0; k < 2; k++) {
    int cx = k ? SHOP_NEXT_X : SHOP_PREV_X, d = k ? 1 : -1;
    gfx->fillCircle(cx, SHOP_NAV_Y, SHOP_NAV_R, UI_BG_DAY);
    gfx->drawCircle(cx, SHOP_NAV_Y, SHOP_NAV_R, UI_INK);
    gfx->drawCircle(cx, SHOP_NAV_Y, SHOP_NAV_R - 1, UI_INK);
    gfx->fillTriangle(cx + d * 11, SHOP_NAV_Y, cx - d * 8, SHOP_NAV_Y - 12, cx - d * 8, SHOP_NAV_Y + 12, UI_INK);
  }
  int x0 = CX - (pages - 1) * 9;
  for (int i = 0; i < pages; i++) {
    if (i == page) gfx->fillCircle(x0 + i * 18, SHOP_NAV_Y, 5, UI_INK);
    else gfx->drawCircle(x0 + i * 18, SHOP_NAV_Y, 5, UI_INK);
  }
}

// -1 prev, +1 next, 0 neither
static int pageNavHit(int16_t x, int16_t y, uint8_t pages) {
  // Wide on purpose: up to the last row and down off the panel, so a near miss
  // turns the page. Every paged screen asks this BEFORE "tap outside closes".
  if (pages < 2 || y < SHOP_NAV_Y - SHOP_NAV_R) return 0;
  if (abs(x - SHOP_PREV_X) <= 42) return -1;
  if (abs(x - SHOP_NEXT_X) <= 42) return 1;
  return 0;
}

static int shopRowHit(int16_t x, int16_t y) {
  if (x < PANEL_X + 14 || x > PANEL_X + PANEL_W - 14) return -1;
  for (int i = 0; i < SHOP_PER_PAGE; i++)
    if (y >= SHOP_ROW_Y(i) && y <= SHOP_ROW_Y(i) + SHOP_ROW_H) return i;
  return -1;
}

static bool inPanel(int16_t x, int16_t y) {
  return x >= PANEL_X && x <= PANEL_X + PANEL_W && y >= PANEL_Y && y <= PANEL_Y + PANEL_H;
}

static void drawItemRow(int i, const char *const *icon, const char *label, bool lit) {
  int y = SHOP_ROW_Y(i);
  gfx->fillRoundRect(PANEL_X + 14, y, PANEL_W - 28, SHOP_ROW_H, 12, lit ? lerp565(UI_BAR_OK, UI_WHITE, 5, 8) : UI_BG_DAY);
  gfx->drawRoundRect(PANEL_X + 14, y, PANEL_W - 28, SHOP_ROW_H, 12, UI_INK);
  if (icon) drawMap(icon, 16, PANEL_X + 24, y + 9, 2, false);
  uiTextFit(UIF_SMALL, PANEL_X + (icon ? 66 : 30), uiMidY(UIF_SMALL, y, SHOP_ROW_H), label, UI_INK, 0, icon ? 160 : 260);
}

// ---------- the hub ----------

void renderHub() { renderHubGrid(); }   // a grid of tiles now: see the phase 11 code

void hubTap(int16_t x, int16_t y) {
  hubOpen = false;
  int i = hubGridHit(x, y);
  if (i < 0) return;
  sfxPlay(SFX_TAP);
  switch (i) {
    case 0: shopOpen = true; shopCat = -1; catListPage = 0; shopPage = 0; shopConfirm = -1; mirrorItem = -1; break;
    case 1: bagOpen = true; bagCat = -1; catListPage = 0; bagPage = 0; break;
    case 2: choresOpen = true; chorePage = 0; break;
    case 3: piggyOpen = true; break;
    case 4: trophyOpen = true; trophyPage = 0; break;
    case 5: diaryOpen = true; diaryPage = 0; break;
    case 7: mailOpen = true; mailShown = pet.openMail(); break;
    default: walletOpen = true; break;
  }
}

// ---------- shop and bag categories ----------
// Both open on a list of categories (HATS / TOYS / DECORATION), like TRAIN, and
// each category is a paged list. A category is a slice of one catalogue: the
// hats, or a run of DecorId.

// CAT_GARDEN is the seeds' own aisle: care item 2, listed apart so it can be found
enum : uint8_t { CAT_HATS = 0, CAT_TOYS, CAT_DECOR, CAT_FOOD, CAT_CARE, CAT_GARDEN, CAT_SCENE, CAT_FURN, CAT_BALLS, CAT_COUNT };
#define CARE_LIKE(c) ((c) == CAT_CARE || (c) == CAT_GARDEN)
static const char *const SPR_FRUIT[FRUIT_KINDS][16] = {
  {
    "................",
    ".......gg.......",
    "......gGg.......",
    ".....kkkkkk.....",
    "...kkrrrrrrkk...",
    "..krrwwrrrrrrk..",
    "..krwwrrrrrrRk..",
    ".krrwrrrrrrrRRk.",
    ".krrrrrrrrrrRRk.",
    ".krrrrrrrrrRRRk.",
    "..krrrrrrrRRk...",
    "..krrrrrrRRRk...",
    "...kRRrrRRRk....",
    "....kkRRRkk.....",
    ".....kkkkk......",
    "................",
  },
  {
    "................",
    ".......gg.......",
    "......gGg.......",
    ".....kkkkkk.....",
    "...kkBBBBBBkk...",
    "..kBBwwBBBBBBk..",
    "..kBwwBBBBBBNk..",
    ".kBBwBBBBBBBNNk.",
    ".kBBBBBBBBBBNNk.",
    ".kBBBBBBBBBNNNk.",
    "..kBBBBBBBNNk...",
    "..kBBBBBBNNNk...",
    "...kNNBBNNNk....",
    "....kkNNNkk.....",
    ".....kkkkk......",
    "................",
  },
  {
    "................",
    ".......gg.......",
    "......gGg.......",
    ".....kkkkkk.....",
    "...kkffffffkk...",
    "..kffwwffffffk..",
    "..kfwwffffffYk..",
    ".kffwfffffffYYk.",
    ".kffffffffffYYk.",
    ".kfffffffffYYYk.",
    "..kfffffffYYk...",
    "..kffffffYYYk...",
    "...kYYffYYYk....",
    "....kkYYYkk.....",
    ".....kkkkk......",
    "................",
  },
};
static StrId accName(uint8_t a);   // with the wardrobe code
static const StrId CAT_NAME[CAT_COUNT] = { S_WARDROBE, S_TOYS, S_DECOR, S_FOOD_TITLE, S_CARE, S_PLACE_GARDEN, S_SCENERY, S_FURNITURE, S_BTL_BALLS };
static StrId furnName(uint8_t f) {
  static const StrId T_[FURN_COUNT] = {
    S_FURN_WINDOW, S_FURN_CLOCK, S_FURN_PAINTING, S_FURN_SHELF, S_FURN_SOFA, S_FURN_TV, S_FURN_AQUARIUM,
    S_FURN_BOOKCASE, S_FURN_FIREPLACE, S_FURN_RUG, S_FURN_PAPER_BLUE, S_FURN_PAPER_PINK, S_FURN_PAPER_MINT
  };
  return T_[f % FURN_COUNT];
}
static StrId sceneryName(uint8_t b) {   // in biome order
  if (b == SCENERY_DEFAULT) return S_SCN_DEFAULT;
  if (b >= SCENERY_PAINTED) return (StrId)(S_SCN_HAUNTED + (b - SCENERY_PAINTED) % SCENERY_PAINTED_COUNT);
  static const StrId T_[SCENERY_COUNT] = { S_SCN_MEADOW, S_SCN_BEACH, S_SCN_FOREST, S_SCN_VOLCANO, S_SCN_MOUNTAIN, S_SCN_SNOW, S_SCN_GRAVEYARD, S_SCN_ROOM };
  return T_[b % SCENERY_COUNT];
}
void startBath();
extern uint32_t bathUntil;
bool feedFromBag(uint8_t f);   // defined with the food menu

// everything there is in a category (the bag) ...
static uint8_t catCountAll(uint8_t c) {
  return c == CAT_HATS ? HAT_COUNT + ACC_COUNT : c == CAT_TOYS ? DEC_TOY_COUNT : c == CAT_DECOR ? DEC_COUNT - DEC_TOY_COUNT
       : c == CAT_FOOD ? FOOD_SHOP_COUNT : c == CAT_SCENE ? SCENERY_COUNT + 1 : c == CAT_FURN ? FURN_COUNT : c == CAT_GARDEN ? 1 + FRUIT_KINDS : c == CAT_BALLS ? WILD_BALL_KINDS : 2;   // GARDEN: the seeds and the training fruits
}
// ... and what the shop sells: the arcade prizes are won, never bought
static uint8_t catCount(uint8_t c) {
  return c == CAT_HATS ? HAT_SHOP_COUNT + ACC_COUNT : c == CAT_TOYS ? DEC_TOY_COUNT : c == CAT_DECOR ? DEC_SHOP_COUNT - DEC_TOY_COUNT
       : c == CAT_FOOD ? FOOD_SHOP_COUNT : c == CAT_SCENE ? SCENERY_COUNT + 1 : c == CAT_FURN ? FURN_COUNT : c == CAT_GARDEN ? 1 : c == CAT_BALLS ? WILD_BALL_SHOP : 2;   // CARE: soap, brush; GARDEN: seeds; BALLS: never the Master Ball
}
static uint8_t catPages(uint8_t c) { return (catCount(c) + SHOP_PER_PAGE - 1) / SHOP_PER_PAGE; }
// the catalogue id (HatId or DecorId) of item i in category c
static uint8_t catItem(uint8_t c, uint8_t i) {
  if (c == CAT_SCENE) return i == 0 ? SCENERY_DEFAULT : i - 1;   // the Default background first
  if (c == CAT_HATS && i >= HAT_SHOP_COUNT) return HAT_COUNT + (i - HAT_SHOP_COUNT);   // past the shop's hats: the accessories
  if (c == CAT_GARDEN) return 2;                          // the seeds are care item 2
  return c == CAT_DECOR ? DEC_TOY_COUNT + i : i;
}
// the bag lists everything owned, prizes included
static uint8_t bagItem(uint8_t c, uint8_t i) { return c == CAT_SCENE ? (i == 0 ? SCENERY_DEFAULT : i - 1) : c == CAT_GARDEN ? 2 + i : c == CAT_DECOR ? DEC_TOY_COUNT + i : i; }

static StrId decorName(uint8_t d) {
  static const StrId T_[DEC_COUNT] = {
    S_DEC_BALL, S_DEC_PLUSH, S_DEC_DUCK, S_DEC_BLOCKS, S_DEC_DRUM, S_DEC_KITE,
    S_DEC_PLANT, S_DEC_FLOWERS, S_DEC_LAMP, S_DEC_BED, S_DEC_GIFT, S_DEC_PUMPKIN, S_DEC_CABINET
  };
  return T_[d % DEC_COUNT];
}
static StrId foodName(uint8_t f);
static const char *const *catIcon(uint8_t c, uint8_t id) {
  if (c == CAT_BALLS) return SPR_BALLS[id % WILD_BALL_KINDS];
  if (c == CAT_GARDEN && id >= 3) return SPR_FRUIT[(id - 3) % FRUIT_KINDS];
  if (CARE_LIKE(c)) return id == 0 ? SPR_CARE_SOAP : id == 1 ? SPR_CARE_BRUSH : SPR_PLACE_SEED;
  if (c == CAT_SCENE) return id == SCENERY_ROOM ? SPR_FURN_WINDOW : SPR_PLACE_TREE;
  if (c == CAT_FURN) return SPR_FURN[id];
  if (c == CAT_HATS && id >= HAT_COUNT) return SPR_ACC[id - HAT_COUNT];   // past the hats: the accessories
  return c == CAT_HATS ? SPR_HATS[id] : c == CAT_FOOD ? SPR_FOODS[id] : SPR_DECOR[id];
}
static StrId fruitName(uint8_t k) { return k == 0 ? S_FRUIT_POWER : k == 1 ? S_FRUIT_GUARD : S_FRUIT_SWIFT; }
static StrId catName(uint8_t c, uint8_t id) {
  if (c == CAT_BALLS) return id == 0 ? S_BALL_POKE : id == 1 ? S_BALL_GREAT : S_BALL_ULTRA;
  if (c == CAT_GARDEN && id >= 3) return fruitName((uint8_t)(id - 3));
  if (CARE_LIKE(c)) return id == 0 ? S_SOAP : id == 1 ? S_BRUSH_ITEM : S_SEED;
  if (c == CAT_SCENE) return sceneryName(id);
  if (c == CAT_FURN) return furnName(id);
  if (c == CAT_HATS && id >= HAT_COUNT) return accName(id - HAT_COUNT);
  return c == CAT_HATS ? hatName(id) : c == CAT_FOOD ? foodName(id) : decorName(id);
}
static uint16_t catPrice(uint8_t c, uint8_t id) {
  if (c == CAT_BALLS) return WILD_BALL_PRICE[id % WILD_BALL_KINDS];
  if (CARE_LIKE(c)) return id == 0 ? SOAP_PRICE : id == 1 ? BRUSH_PRICE : SEED_PRICE;
  if (c == CAT_SCENE) return id == SCENERY_DEFAULT ? 0 : Pet::sceneryPrice(id);
  if (c == CAT_FURN) return Pet::furnPrice(id);
  if (c == CAT_HATS && id >= HAT_COUNT) return Pet::accPrice(id - HAT_COUNT);
  return c == CAT_HATS ? Pet::hatPrice(id) : c == CAT_FOOD ? Pet::foodInfo(id).price : Pet::decorPrice(id);
}
// Foods are bought by the serving: never "owned" in the shop, always buyable.
static bool catConsumable(uint8_t c, uint8_t id) { return c == CAT_FOOD || c == CAT_BALLS || (CARE_LIKE(c) && id != 1); }
static bool catOwned(uint8_t c, uint8_t id) {
  if (c == CAT_BALLS) return pet.wildBalls[id % WILD_BALL_KINDS] > 0;
  if (c == CAT_GARDEN && id >= 3) return pet.fruitCount[(id - 3) % FRUIT_KINDS] > 0;
  if (CARE_LIKE(c)) return id == 0 ? pet.soapCount > 0 : id == 1 ? pet.brushOwned : pet.seedCount > 0;
  if (c == CAT_SCENE) return id == SCENERY_DEFAULT || pet.ownsScenery(id);
  if (c == CAT_FURN) return pet.ownsFurn(id);
  if (c == CAT_HATS && id >= HAT_COUNT) return pet.ownsAcc(id - HAT_COUNT);
  return c == CAT_HATS ? pet.ownsHat(id) : c == CAT_FOOD ? pet.foodCount[id] > 0 : pet.ownsDecor(id);
}
static bool catInUse(uint8_t c, uint8_t id) {
  if (c == CAT_BALLS) return false;
  if (c == CAT_SCENE) return id == SCENERY_DEFAULT ? pet.sceneryPick < 0 : pet.sceneryPick == (int8_t)id;
  if (c == CAT_FURN) return pet.furnPlaced(id);
  if (c == CAT_HATS && id >= HAT_COUNT) return pet.wearingAcc(id - HAT_COUNT);
  return c == CAT_HATS ? pet.hatOn == (int8_t)id : (c == CAT_FOOD || CARE_LIKE(c)) ? false : pet.hasDecorOut(id);
}
static bool catBuy(uint8_t c, uint8_t id) {
  if (c == CAT_BALLS) return pet.buyBall(id);
  if (CARE_LIKE(c)) return id == 0 ? pet.buySoap() : id == 1 ? pet.buyBrush() : pet.buySeed();
  if (c == CAT_SCENE) return pet.buyScenery(id);
  if (c == CAT_FURN) return pet.buyFurn(id);
  if (c == CAT_HATS && id >= HAT_COUNT) return pet.buyAcc(id - HAT_COUNT);
  return c == CAT_HATS ? pet.buyHat(id) : c == CAT_FOOD ? pet.buyFood(id) : pet.buyDecor(id);
}
// the row label: a food shows how many servings are in the bag
static const char *catLabel(uint8_t c, uint8_t id, char *buf, size_t n) {
  if (c == CAT_GARDEN && id >= 3) {
    char cnt[8];
    snprintf(cnt, sizeof(cnt), T(S_COUNT_FMT), (unsigned)pet.fruitCount[(id - 3) % FRUIT_KINDS]);
    snprintf(buf, n, "%s %s", T(fruitName((uint8_t)(id - 3))), cnt);
    return buf;
  }
  uint8_t have = c == CAT_BALLS ? pet.wildBalls[id % WILD_BALL_KINDS] : c == CAT_FOOD ? pet.foodCount[id] : !CARE_LIKE(c) ? 0 : id == 0 ? pet.soapCount : id == 2 ? pet.seedCount : 0;
  if (!have) return T(catName(c, id));
  char cnt[8];
  snprintf(cnt, sizeof(cnt), T(S_COUNT_FMT), (unsigned)have);
  snprintf(buf, n, "%s %s", T(catName(c, id)), cnt);
  return buf;
}
// wear / take off a hat, put out / pick up a toy or decoration
static void catUse(uint8_t c, uint8_t id) {
  if (c == CAT_BALLS) { fpShowToast(S_BALL_USE, UI_BAR_OK); return; }
  if (c == CAT_GARDEN && id >= 3) {                                    // eat a training fruit
    Pet::FruitResult r = pet.eatFruit((uint8_t)(id - 3));
    if (r == Pet::FRUIT_EATEN) {
      sfxPlay(SFX_LEVEL); fpShowToast(S_FRUIT_GAIN_FMT, UI_BAR_OK); fpToastNum = pet.lastFruitGain;
    } else { sfxPlay(SFX_DENY); fpShowToast(S_FRUIT_BEST, UI_BAR_WARN); }
    return;
  }
  if (c == CAT_HATS && id >= HAT_COUNT) pet.wearAcc(id - HAT_COUNT);
  else if (c == CAT_HATS) pet.wearHat(pet.hatOn == (int8_t)id ? -1 : (int8_t)id);
  else if (c == CAT_SCENE) pet.pickScenery(id == SCENERY_DEFAULT ? -1 : (int8_t)id);   // again: back to its own
  else if (c == CAT_FURN) pet.placeFurn(id);              // and off to the room to see it
  else if (c == CAT_FOOD) { if (feedFromBag(id)) bagOpen = false; }   // eat it, and watch
  else if (CARE_LIKE(c)) {                                             // use it now
    if (id == 0 && !bathUntil && !pet.sleeping) { bagOpen = false; bathKind = 1; startBath(); }
    else if (id == 1 && pet.brush()) { bagOpen = false; sfxPlay(SFX_HEART); }
    else if (id == 2) { bagOpen = false; placeScene = 4; }   // seeds: off to the garden
  }
  else pet.placeDecor(id);
}

#define CATL_PER_PAGE 4                             // the round screen cuts a fifth row
#define CATL_PAGES ((CAT_COUNT + CATL_PER_PAGE - 1) / CATL_PER_PAGE)
#define CATL_ROW_Y(i) (PANEL_Y + 62 + (i) * 56)
#define CATL_ROW_H 50
static void drawCatList(StrId title) {
  drawPanelBase();
  uiTextFit(UIF_MID, CX, PANEL_Y + 34, T(title), UI_INK, 1, PANEL_W - 80);
  static const char *const *const ICON[CAT_COUNT] = { SPR_HAT_CAP, SPR_DEC_BALL, SPR_DEC_PLANT, SPR_FOOD_SANDWICH, SPR_CARE_SOAP, SPR_PLACE_SEED, SPR_PLACE_TREE, SPR_FURN_SOFA, SPR_BALL_POKE };
  if (catListPage >= CATL_PAGES) catListPage = 0;
  for (int r = 0; r < CATL_PER_PAGE; r++) {
    int c = catListPage * CATL_PER_PAGE + r;
    if (c >= CAT_COUNT) break;
    int y = CATL_ROW_Y(r);
    gfx->fillRoundRect(PANEL_X + 14, y, PANEL_W - 28, CATL_ROW_H, 12, UI_BG_DAY);
    gfx->drawRoundRect(PANEL_X + 14, y, PANEL_W - 28, CATL_ROW_H, 12, UI_INK);
    drawMap(ICON[c], 16, PANEL_X + 24, y + (CATL_ROW_H - 32) / 2, 2, false);
    uiTextFit(UIF_SMALL, PANEL_X + 66, uiMidY(UIF_SMALL, y, CATL_ROW_H), T(CAT_NAME[c]), UI_INK, 0, 230);
  }
  drawPageNav(catListPage, CATL_PAGES);
  drawFpToast();
  gfx->flush();
}
// a category, -1 for nothing; the arrows turn the page here and say -2
static int catListHit(int16_t x, int16_t y) {
  int nav = pageNavHit(x, y, CATL_PAGES);
  if (nav) { catListPage = (uint8_t)((catListPage + CATL_PAGES + nav) % CATL_PAGES); sfxPlay(SFX_TAP); return -2; }
  if (x < PANEL_X + 14 || x > PANEL_X + PANEL_W - 14) return -1;
  for (int r = 0; r < CATL_PER_PAGE; r++) {
    int c = catListPage * CATL_PER_PAGE + r;
    if (c < CAT_COUNT && y >= CATL_ROW_Y(r) && y <= CATL_ROW_Y(r) + CATL_ROW_H) return c;
  }
  return -1;
}

// ---------- the shop ----------

void renderShop() {
  if (shopCat < 0) { drawCatList(S_SHOP); return; }
  uint8_t c = (uint8_t)shopCat;
  drawPanelBase();
  uiTextFit(UIF_MID, CX, PANEL_Y + 34, T(CAT_NAME[c]), UI_INK, 1, PANEL_W - 80);
  drawCoinsLine(PANEL_Y + 60);
  for (int i = 0; i < SHOP_PER_PAGE; i++) {
    int k = shopPage * SHOP_PER_PAGE + i;
    if (k >= catCount(c)) break;
    uint8_t id = catItem(c, k);
    char lb[32];
    drawItemRow(i, catIcon(c, id), catLabel(c, id, lb, sizeof(lb)), catInUse(c, id));
    int y = SHOP_ROW_Y(i);
    if (catOwned(c, id) && !catConsumable(c, id)) {
      StrId tag = !catInUse(c, id) || c == CAT_SCENE ? S_OWNED : c == CAT_HATS ? S_WEARING : S_ON_FLOOR;
      uiText(UIF_TINY, PANEL_X + PANEL_W - 26, uiMidY(UIF_TINY, y, SHOP_ROW_H), T(tag), UI_BAR_OK, 2);
    } else {
      char pr[8];
      snprintf(pr, sizeof(pr), "%u", catPrice(c, id));
      bool can = pet.coins >= catPrice(c, id);
      uiText(UIF_SMALL, PANEL_X + PANEL_W - 26, uiMidY(UIF_SMALL, y, SHOP_ROW_H), pr, can ? UI_INK : UI_BAR_BAD, 2);
      drawMap(SPR_ICON_COIN, 16, PANEL_X + PANEL_W - 30 - uiTextWidth(UIF_SMALL, pr) - 18, y + 17, 1, false);
    }
  }
  drawPageNav(shopPage, catPages(c));
  // the purchase dialog
  if (shopConfirm >= 0) {
    uint8_t id = (uint8_t)shopConfirm;
    gfx->fillRoundRect(83, 120, 300, 230, 18, UI_WHITE);
    gfx->drawRoundRect(83, 120, 300, 230, 18, UI_INK);
    gfx->drawRoundRect(84, 121, 298, 228, 17, UI_INK);
    drawMap(catIcon(c, id), 16, CX - 32, 132, 4, false);
    uiTextFit(UIF_MID, CX, 222, T(catName(c, id)), UI_INK, 1, 270);
    char pr[8];
    snprintf(pr, sizeof(pr), "%u", catPrice(c, id));
    drawMap(SPR_ICON_COIN, 16, CX - 44, 234, 2, false);
    uiText(UIF_MID, CX - 6, 260, pr, UI_INK, 0);
    bool can = pet.coins >= catPrice(c, id);
    if (c == CAT_HATS && canTryOn()) {   // BUY / TRY ON / CANCEL
      gfx->fillRoundRect(97, 280, 88, 54, 12, can ? UI_BAR_OK : UI_TRACK_TEXT);
      uiTextFit(UIF_SMALL, 141, uiMidY(UIF_SMALL, 280, 54), T(S_BUY), UI_WHITE, 1, 80);
      gfx->fillRoundRect(189, 280, 88, 54, 12, C565(0x4f, 0x93, 0xc4));
      uiTextFit(UIF_SMALL, 233, uiMidY(UIF_SMALL, 280, 54), T(S_TRY_ON), UI_WHITE, 1, 80);
      gfx->fillRoundRect(281, 280, 88, 54, 12, UI_BAR_BAD);
      uiTextFit(UIF_SMALL, 325, uiMidY(UIF_SMALL, 280, 54), T(S_CANCEL), UI_WHITE, 1, 80);
    } else {
      gfx->fillRoundRect(103, 280, 120, 54, 12, can ? UI_BAR_OK : UI_TRACK_TEXT);
      uiTextFit(UIF_SMALL, 163, uiMidY(UIF_SMALL, 280, 54), T(S_BUY), UI_WHITE, 1, 110);
      gfx->fillRoundRect(243, 280, 120, 54, 12, UI_BAR_BAD);
      uiTextFit(UIF_SMALL, 303, uiMidY(UIF_SMALL, 280, 54), T(S_CANCEL), UI_WHITE, 1, 110);
    }
  }
  drawFpToast();
  gfx->flush();
}

void shopTap(int16_t x, int16_t y) {
  if (shopCat < 0) {                     // the category list
    int i = catListHit(x, y);            // the arrows first: a near miss turns the page
    if (i == -2) return;
    if (!inPanel(x, y)) { shopOpen = false; return; }
    if (i < 0) return;
    sfxPlay(SFX_TAP);
    shopCat = (int8_t)i; shopPage = 0; shopConfirm = -1;
    return;
  }
  uint8_t c = (uint8_t)shopCat;
  if (shopConfirm >= 0) {
    uint8_t id = (uint8_t)shopConfirm;
    shopConfirm = -1;
    bool three = c == CAT_HATS && canTryOn();
    if (three && y >= 280 && y <= 334 && x >= 189 && x <= 277) {   // TRY ON: to the mirror
      mirrorItem = (int8_t)id;
      if (id < HAT_COUNT) { tryHat = (int8_t)id; tryAcc = -1; }
      else { tryAcc = (int8_t)(id - HAT_COUNT); tryHat = -1; }
      sfxPlay(SFX_HEART);
      return;
    }
    if (y >= 280 && y <= 334 && (three ? (x >= 97 && x <= 185) : (x >= 103 && x <= 223))) {
      if (catBuy(c, id)) {
        if (!catConsumable(c, id)) catUse(c, id);   // a new hat goes on, a new toy goes out
        sfxPlay(SFX_MEDAL);
        fpShowToast(S_BOUGHT, UI_BAR_OK);
      } else {
        sfxPlay(SFX_DENY);
        fpShowToast(S_NOT_ENOUGH, UI_BAR_BAD);
      }
    }
    return;                              // NO, or anywhere else: just close
  }
  int nav = pageNavHit(x, y, catPages(c));
  if (nav) { shopPage = (uint8_t)((shopPage + catPages(c) + nav) % catPages(c)); sfxPlay(SFX_TAP); return; }
  if (!inPanel(x, y)) { shopCat = -1; return; }   // outside: back to the categories
  int i = shopRowHit(x, y);
  int k = shopPage * SHOP_PER_PAGE + i;
  if (i < 0 || k >= catCount(c)) return;
  uint8_t id = catItem(c, k);
  sfxPlay(SFX_TAP);
  if (catOwned(c, id) && !catConsumable(c, id)) { catUse(c, id); return; }  // owned: tapping uses it
  shopConfirm = (int8_t)id;
}

// ---------- the bag ----------

// Hats: -2 move the hat, -1 take it off, then the owned hats. Toys and
// decorations: the owned ones (tap = put out / pick up).
static uint8_t bagEntries(int8_t *out, uint8_t max) {
  uint8_t n = 0, c = (uint8_t)bagCat;
  if (c == CAT_HATS) {
    if (pet.hatOn >= 0 && n < max) out[n++] = -2;
    if (pet.hatOn >= 0 && n < max) out[n++] = -1;
  }
  uint8_t all = c == CAT_FOOD ? FOOD_COUNT : catCountAll(c);   // the bag also holds what was cooked, and the prizes
  for (uint8_t k = 0; k < all && n < max; k++) {
    uint8_t id = bagItem(c, k);
    if (catOwned(c, id)) out[n++] = (int8_t)id;
  }
  return n;
}
#define BAG_MAX (HAT_COUNT + ACC_COUNT + 2)

void renderBag() {
  if (bagCat < 0) { drawCatList(S_BAG); return; }
  uint8_t c = (uint8_t)bagCat;
  drawPanelBase();
  uiTextFit(UIF_MID, CX, PANEL_Y + 34, T(CAT_NAME[c]), UI_INK, 1, PANEL_W - 80);
  drawCoinsLine(PANEL_Y + 60);
  int8_t e[BAG_MAX];
  uint8_t n = bagEntries(e, sizeof(e));
  uint8_t pages = n ? (n + SHOP_PER_PAGE - 1) / SHOP_PER_PAGE : 1;
  if (bagPage >= pages) bagPage = 0;
  if (!n) uiTextFit(UIF_SMALL, CX, PANEL_Y + 160, T(S_BAG_EMPTY), UI_INK, 1, PANEL_W - 60);
  for (int i = 0; i < SHOP_PER_PAGE; i++) {
    int k = bagPage * SHOP_PER_PAGE + i;
    if (k >= n) break;
    if (e[k] == -2) drawItemRow(i, nullptr, T(S_ADJUST), false);
    else if (e[k] == -1) drawItemRow(i, nullptr, T(S_TAKE_OFF), false);
    else {
      uint8_t id = (uint8_t)e[k];
      bool use = catInUse(c, id);
      char lb[32];
      drawItemRow(i, catIcon(c, id), catLabel(c, id, lb, sizeof(lb)), use);
      if (use)
        uiText(UIF_TINY, PANEL_X + PANEL_W - 26, uiMidY(UIF_TINY, SHOP_ROW_Y(i), SHOP_ROW_H),
               T(c == CAT_HATS ? S_WEARING : c == CAT_SCENE ? S_OWNED : S_ON_FLOOR), UI_BAR_OK, 2);
    }
  }
  drawPageNav(bagPage, pages);
  drawFpToast();
  gfx->flush();
}

void bagTap(int16_t x, int16_t y) {
  if (bagCat < 0) {
    int i = catListHit(x, y);            // the arrows first: a near miss turns the page
    if (i == -2) return;
    if (!inPanel(x, y)) { bagOpen = false; return; }
    if (i < 0) return;
    sfxPlay(SFX_TAP);
    bagCat = (int8_t)i; bagPage = 0;
    return;
  }
  uint8_t c = (uint8_t)bagCat;
  int8_t e[BAG_MAX];
  uint8_t n = bagEntries(e, sizeof(e));
  uint8_t pages = n ? (n + SHOP_PER_PAGE - 1) / SHOP_PER_PAGE : 1;
  int nav = pageNavHit(x, y, pages);
  if (nav) { bagPage = (uint8_t)((bagPage + pages + nav) % pages); sfxPlay(SFX_TAP); return; }
  if (!inPanel(x, y)) { bagCat = -1; return; }
  int i = shopRowHit(x, y);
  int k = bagPage * SHOP_PER_PAGE + i;
  if (i < 0 || k >= n) return;
  sfxPlay(SFX_TAP);
  if (e[k] == -2) { bagOpen = false; hatAdjust = true; }
  else if (e[k] == -1) pet.wearHat(-1);
  else catUse(c, (uint8_t)e[k]);
}

// paging the shop and the bag with a horizontal swipe, like every paged screen
bool shopSwipe(int dir) {
  int step = dir > 0 ? -1 : 1;
  if (shopOpen && shopCat >= 0 && shopConfirm < 0) {
    uint8_t pages = catPages((uint8_t)shopCat);
    shopPage = (uint8_t)((shopPage + pages + step) % pages);
    return true;
  }
  if (bagOpen && bagCat >= 0) {
    int8_t e[BAG_MAX];
    uint8_t n = bagEntries(e, sizeof(e));
    uint8_t pages = n ? (n + SHOP_PER_PAGE - 1) / SHOP_PER_PAGE : 1;
    bagPage = (uint8_t)((bagPage + pages + step) % pages);
    return true;
  }
  return false;
}

// ---------- toys and decorations on the main screen ----------

#define DECOR_LX 92
#define DECOR_RX 374

// Behind the creature, on its ground line. A toy it is standing next to
// bounces: that is it playing.
void drawDecor() {
  if (pet.isEgg()) return;
  uint32_t now = millis();
  for (int k = 0; k < 2; k++) {
    int8_t d = k ? pet.slotR : pet.slotL;
    if (d < 0 || d >= DEC_COUNT) continue;
    int cx = k ? DECOR_RX : DECOR_LX;
    bool near = !pet.sleeping && (k ? beh.x >= 276 : beh.x <= 190);
    int bob = (Pet::isToy(d) && near) ? (int)(fabsf(sinf(now * 0.008f)) * 10) : 0;
    const char *const *m = SPR_DECOR[d];
    drawMap(m, 16, cx - 32, PET_GROUND - (mapBottomRow(m) + 1) * 4 - bob, 4, false);
  }
}

// a toy out: sometimes it goes over to play (behNext calls this first)
bool behToy(uint32_t now) {
  if (!pet.toyOut() || random(100) >= 25) return false;
  if (!pmd.has(PMD_WALKL) && !pmd.has(PMD_WALKR)) return false;
  bool l = Pet::isToy(pet.slotL), r = Pet::isToy(pet.slotR);
  bool goLeft = l && (!r || random(2) == 0);
  beh.mode = 1;
  beh.targetX = goLeft ? 182 : 284;
  beh.until = now + 15000;
  return true;
}

// ---------- moving the hat ----------

void drawHatPad() {
  if (!hatAdjust) return;
  static const int8_t DX[4] = { 0, -1, 1, 0 }, DY[4] = { -1, 0, 0, 1 };
  for (int k = 0; k < 4; k++) {
    int cx = PAD_CX + DX[k] * PAD_GAP, cy = PAD_CY + DY[k] * PAD_VGAP;
    gfx->fillCircle(cx, cy, PAD_R - 4, UI_WHITE);
    gfx->drawCircle(cx, cy, PAD_R - 4, UI_INK);
    int dx = DX[k], dy = DY[k];   // tip ahead, base 5 px behind and 8 px either side
    gfx->fillTriangle(cx + 9 * dx, cy + 9 * dy, cx - 5 * dx + 8 * dy, cy - 5 * dy - 8 * dx,
                      cx - 5 * dx - 8 * dy, cy - 5 * dy + 8 * dx, UI_INK);
  }
  gfx->fillCircle(PAD_CX, PAD_CY, 22, UI_BAR_OK);
  gfx->drawCircle(PAD_CX, PAD_CY, 22, UI_INK);
  uiTextFit(UIF_TINY, PAD_CX, PAD_CY + 6, T(S_DONE), UI_WHITE, 1, 40);
}

// true when the tap belonged to the pad (it swallows every tap while open)
bool hatPadTap(int16_t x, int16_t y) {
  if (!hatAdjust) return false;
  static const int8_t DX[4] = { 0, -1, 1, 0 }, DY[4] = { -1, 0, 0, 1 };
  int dx0 = x - PAD_CX, dy0 = y - PAD_CY;
  if (dx0 * dx0 + dy0 * dy0 <= 26 * 26) { hatAdjust = false; sfxPlay(SFX_TAP); return true; }
  for (int k = 0; k < 4; k++) {
    int cx = PAD_CX + DX[k] * PAD_GAP, cy = PAD_CY + DY[k] * PAD_VGAP;
    int ddx = x - cx, ddy = y - cy;
    if (ddx * ddx + ddy * ddy > PAD_R * PAD_R) continue;
    pet.nudgeHat(DX[k] * 4, DY[k] * 4);
    sfxPlay(SFX_TAP);
    return true;
  }
  return true;
}

// ===========================================================================
// The food menu. The food button opens it: the free berries and candy on the
// first row (one tap feeds, as before), then MEALS / SWEETS / DRINKS, which
// list the servings in the bag, and MEDICINE. The foods' effects and counts
// live in Pet (eatFood / buyFood), which coins_test drives.
// ===========================================================================

#define FOOD_ROW_Y(i) (PANEL_Y + 46 + (i) * 52)
#define FOOD_ROW_H 46
static_assert(FOOD_ROW_Y(4) + FOOD_ROW_H <= PANEL_Y + 300, "five food rows must stay off the round edge");
#define FOOD_QUICK_W 64
#define FOOD_QUICK_X(j) (PANEL_X + 18 + (j) * 76)

static const StrId FOOD_CAT_NAME[3] = { S_MEALS, S_SWEETS, S_DRINKS };
// each list: the shop's foods, then what the kitchen makes in that group
static const uint8_t FOOD_CAT_ITEMS[3][5] = {
  { FOOD_SANDWICH, FOOD_CURRY, FOOD_SOUP, FOOD_ONIGIRI, FOOD_STEW },
  { FOOD_CAKE, FOOD_COOKIE, FOOD_ICECREAM, FOOD_PIE, FOOD_PARFAIT },
  { FOOD_MILK, FOOD_JUICE, 0, 0, 0 },
};
static uint8_t foodCatSize(uint8_t c) { return c == 2 ? FOOD_DRINKS : 5; }
static uint8_t foodCatItem(uint8_t c, uint8_t i) { return FOOD_CAT_ITEMS[c % 3][i % 5]; }

static StrId foodName(uint8_t f) {
  static const StrId T_[FOOD_COUNT] = {
    S_FOOD_SANDWICH, S_FOOD_CURRY, S_FOOD_SOUP, S_FOOD_ONIGIRI,
    S_FOOD_CAKE, S_FOOD_COOKIE, S_FOOD_ICECREAM, S_FOOD_MILK, S_FOOD_JUICE,
    S_FOOD_PIE, S_FOOD_STEW, S_FOOD_PARFAIT
  };
  return T_[f % FOOD_COUNT];
}

// What a find is called: "It found: SOAP", or "It found 7 coins!". One wording for
// the walk's toast and the tall grass's battle line.
void findText(char *out, size_t n, uint8_t kind, uint8_t what) {
  if (kind == FIND_COINS) { snprintf(out, n, T(S_PARK_COINS_FMT), (unsigned)what); return; }
  StrId nm = kind == FIND_FOOD ? foodName(what)
           : kind == FIND_BALL ? S_BALL_POKE
           : kind == FIND_GREAT ? S_BALL_GREAT
           : kind == FIND_ULTRA ? S_BALL_ULTRA
           : kind == FIND_MASTER ? S_BALL_MASTER
           : kind == FIND_POTION ? S_POTION
           : kind == FIND_SUPER ? S_POTION_SUPER
           : kind == FIND_HYPER ? S_POTION_HYPER
           : kind == FIND_SOAP ? S_SOAP : S_SEED;
  snprintf(out, n, T(S_ADV_FOOD_FMT), T(nm));
}

// The walk found something (Pet::walkFind).
void walkFindToast() {
  if (pet.findKind == FIND_COINS) {
    fpShowToast(S_PARK_COINS_FMT, UI_BAR_OK);
    fpToastNum = pet.findWhat;
    return;
  }
  fpShowToast(S_ADV_FOOD_FMT, UI_BAR_OK);
  findText(fpToastText, sizeof(fpToastText), pet.findKind, pet.findWhat);
}

static uint16_t foodCatTotal(uint8_t c) {
  uint16_t n = 0;
  for (uint8_t i = 0; i < foodCatSize(c); i++) n += pet.foodCount[foodCatItem(c, i)];
  return n;
}

static void drawFoodRow(int i, const char *const *icon, const char *label, uint16_t count, uint16_t fill) {
  int y = FOOD_ROW_Y(i);
  gfx->fillRoundRect(PANEL_X + 14, y, PANEL_W - 28, FOOD_ROW_H, 12, fill);
  gfx->drawRoundRect(PANEL_X + 14, y, PANEL_W - 28, FOOD_ROW_H, 12, UI_INK);
  drawMap(icon, 16, PANEL_X + 24, y + 7, 2, false);
  uiTextFit(UIF_SMALL, PANEL_X + 66, uiMidY(UIF_SMALL, y, FOOD_ROW_H), label, UI_INK, 0, 170);
  if (count) {
    char c[8];
    snprintf(c, sizeof(c), T(S_COUNT_FMT), (unsigned)count);
    uiText(UIF_SMALL, PANEL_X + PANEL_W - 26, uiMidY(UIF_SMALL, y, FOOD_ROW_H), c, UI_INK, 2);
  }
}

void renderFood() {
  drawPanelBase();
  if (foodCat < 0) {
    uiTextFit(UIF_MID, CX, PANEL_Y + 34, T(S_FOOD_TITLE), UI_INK, 1, PANEL_W - 80);
    static const char *const *const QUICK[4] = { SPR_ICON_FOOD, SPR_ICON_BERRY_B, SPR_ICON_BERRY_G, SPR_ICON_CANDY };
    for (int j = 0; j < 4; j++) {          // the free ones, one tap each
      int x = FOOD_QUICK_X(j), y = FOOD_ROW_Y(0);
      gfx->fillRoundRect(x, y, FOOD_QUICK_W, FOOD_ROW_H, 12, UI_BG_DAY);
      gfx->drawRoundRect(x, y, FOOD_QUICK_W, FOOD_ROW_H, 12, UI_INK);
      drawMap(QUICK[j], 16, x + FOOD_QUICK_W / 2 - 16, y + 7, 2, false);
    }
    static const char *const *const CAT_ICON[3] = { SPR_FOOD_CURRY, SPR_FOOD_CAKE, SPR_FOOD_MILK };
    for (int c = 0; c < 3; c++)
      drawFoodRow(1 + c, CAT_ICON[c], T(FOOD_CAT_NAME[c]), foodCatTotal(c), UI_BG_DAY);
    drawFoodRow(4, SPR_ICON_PILL, T(S_MEDICINE), 0, pet.isSick() ? lerp565(UI_BAR_WARN, UI_WHITE, 3, 8) : UI_BG_DAY);
  } else {
    uint8_t c = (uint8_t)foodCat;
    uiTextFit(UIF_MID, CX, PANEL_Y + 34, T(FOOD_CAT_NAME[c]), UI_INK, 1, PANEL_W - 80);
    for (uint8_t i = 0; i < foodCatSize(c); i++) {
      uint8_t f = foodCatItem(c, i);
      bool have = pet.foodCount[f] > 0;
      bool sold = f < FOOD_SHOP_COUNT, afford = sold && pet.coins >= Pet::foodInfo(f).price;
      drawFoodRow(i, SPR_FOODS[f], T(foodName(f)), pet.foodCount[f], have || afford ? UI_BG_DAY : UI_TRACK_TEXT);
      if (!have && sold) {                 // none: one tap buys a serving here (cooked dishes are not sold)
        char pr[8];
        snprintf(pr, sizeof(pr), "%u", Pet::foodInfo(f).price);
        int y = FOOD_ROW_Y(i);
        uiText(UIF_TINY, PANEL_X + PANEL_W - 26, uiMidY(UIF_TINY, y, FOOD_ROW_H), pr, afford ? UI_INK : UI_BAR_BAD, 2);
        drawMap(SPR_ICON_COIN, 16, PANEL_X + PANEL_W - 30 - uiTextWidth(UIF_TINY, pr) - 18, y + 15, 1, false);
      }
    }
  }
  drawFpToast();
  gfx->flush();
}

static int foodRowHit(int16_t x, int16_t y) {
  if (x < PANEL_X + 14 || x > PANEL_X + PANEL_W - 14) return -1;
  for (int i = 0; i < 5; i++)
    if (y >= FOOD_ROW_Y(i) && y <= FOOD_ROW_Y(i) + FOOD_ROW_H) return i;
  return -1;
}

// Feeds a serving from the bag and closes the menu so the eating shows.
// Shared with the bag's FOOD category.
bool feedFromBag(uint8_t f) {
  if (!pet.eatFood(f)) {
    sfxPlay(SFX_DENY);
    fpShowToast(S_NONE_LEFT, UI_BAR_BAD);
    return false;
  }
  eatItem = (uint8_t)(10 + f);
  sfxPlay(SFX_EAT);
  return true;
}

void foodTap(int16_t x, int16_t y) {
  if (!inPanel(x, y)) {
    if (foodCat >= 0) foodCat = -1;        // a list: back to the food menu
    else foodOpen = false;
    return;
  }
  if (foodCat < 0) {
    if (y >= FOOD_ROW_Y(0) && y <= FOOD_ROW_Y(0) + FOOD_ROW_H) {   // the free row
      for (int j = 0; j < 4; j++) {
        int qx = FOOD_QUICK_X(j);
        if (x < qx || x > qx + FOOD_QUICK_W) continue;
        eatItem = (uint8_t)j;
        if (j == 3) pet.feedCandy();
        else pet.feedBerry(j);
        sfxPlay(SFX_EAT);
        foodOpen = false;
        return;
      }
      return;
    }
    int i = foodRowHit(x, y);
    if (i >= 1 && i <= 3) { sfxPlay(SFX_TAP); foodCat = (int8_t)(i - 1); return; }
    if (i == 4) { foodOpen = false; giveMedicineFeedback(pet.giveMedicine()); }
    return;
  }
  uint8_t c = (uint8_t)foodCat;
  int i = foodRowHit(x, y);
  if (i < 0 || i >= foodCatSize(c)) return;
  uint8_t f = foodCatItem(c, i);
  if (!pet.foodCount[f] && f < FOOD_SHOP_COUNT) {          // none in the bag: buy a serving right here
    if (!pet.buyFood(f)) { sfxPlay(SFX_DENY); fpShowToast(S_NOT_ENOUGH, UI_BAR_BAD); return; }
    sfxPlay(SFX_PLAY);
  }
  if (feedFromBag(f)) foodOpen = false;
}

// ===========================================================================
// Bath and sleep menus, the scrub game, the lights-off scene and dreams.
// The rules (soap, brush, nap, lullaby) live in Pet; coins_test drives them.
// ===========================================================================

#define SCRUB_SPOTS 6
#define SCRUB_HP 3                // rubs per spot
#define SCRUB_GAP_MS 110          // a rub counts this often while the finger moves

static void drawMenuTitle(StrId t) {
  drawPanelBase();
  uiTextFit(UIF_MID, CX, PANEL_Y + 34, T(t), UI_INK, 1, PANEL_W - 80);
}

// ---------- the bath menu ----------

// Phase 38: everything on one page, six big tiles like the hub.
#define BATH_TILE_W ((PANEL_W - 34) / 2)
#define BATH_TILE_H 72
#define BATH_TILE_X(c) (PANEL_X + 14 + (c) * (BATH_TILE_W + 6))
#define BATH_TILE_Y(r) (PANEL_Y + 50 + (r) * 78)
enum { BR_SWEEP = 0, BR_SHOWER, BR_SCRUB, BR_BUBBLE, BR_BRUSH, BR_TEETH, BR_COUNT };
static_assert(BATH_TILE_Y(2) + BATH_TILE_H <= PANEL_Y + 300, "the bath tiles must stay off the round edge");

static void drawBathTile(int i, const char *const *icon, const char *label, const char *right, uint16_t fill) {
  int x = BATH_TILE_X(i % 2), y = BATH_TILE_Y(i / 2);
  gfx->fillRoundRect(x, y, BATH_TILE_W, BATH_TILE_H, 12, fill);
  gfx->drawRoundRect(x, y, BATH_TILE_W, BATH_TILE_H, 12, UI_INK);
  drawMap(icon, 16, x + BATH_TILE_W / 2 - 16, y + 4, 2, false);
  uiTextFit(UIF_TINY, x + BATH_TILE_W / 2, y + BATH_TILE_H - 8, label, UI_INK, 1, BATH_TILE_W - 10);
  if (right && *right) uiText(UIF_TINY, x + BATH_TILE_W - 8, y + 20, right, UI_INK, 2);
}

void renderBathMenu() {
  drawMenuTitle(S_BATH_TITLE);
  char n[12];
  snprintf(n, sizeof(n), pet.poops ? T(S_COUNT_FMT) : "", (unsigned)pet.poops);
  drawBathTile(BR_SWEEP, SPR_CARE_BROOM, T(S_SWEEP), n, pet.poops ? UI_BG_DAY : UI_TRACK_TEXT);
  snprintf(n, sizeof(n), "+%u", (unsigned)WASH_SHOWER);
  drawBathTile(BR_SHOWER, SPR_ICON_CLEAN, T(S_QUICK_WASH), n, UI_BG_DAY);
  snprintf(n, sizeof(n), "+%u", (unsigned)WASH_SCRUB);
  drawBathTile(BR_SCRUB, SPR_CARE_SPONGE, T(S_SCRUB), n, UI_BG_DAY);
  snprintf(n, sizeof(n), pet.soapCount ? T(S_COUNT_FMT) : "", (unsigned)pet.soapCount);
  drawBathTile(BR_BUBBLE, SPR_CARE_SOAP, T(S_BUBBLE_BATH), n, pet.soapCount ? UI_BG_DAY : UI_TRACK_TEXT);
  drawBathTile(BR_BRUSH, SPR_CARE_BRUSH, T(S_BRUSH), "", pet.brushOwned ? UI_BG_DAY : UI_TRACK_TEXT);
  snprintf(n, sizeof(n), pet.teethLeftToday() ? T(S_COUNT_FMT) : "", (unsigned)pet.teethLeftToday());
  drawBathTile(BR_TEETH, SPR_ICON_CLEAN, T(S_TEETH), n, pet.teethLeftToday() ? UI_BG_DAY : UI_TRACK_TEXT);
  drawFpToast();
  gfx->flush();
}

void startScrub();

static int bathRowHit(int16_t x, int16_t y) {
  for (int i = 0; i < BR_COUNT; i++) {
    int tx = BATH_TILE_X(i % 2), ty = BATH_TILE_Y(i / 2);
    if (x >= tx && x <= tx + BATH_TILE_W && y >= ty - 2 && y <= ty + BATH_TILE_H + 2) return i;
  }
  return -1;
}

void bathMenuTap(int16_t x, int16_t y) {
  if (!inPanel(x, y)) { bathOpen = false; return; }
  int i = bathRowHit(x, y);
  if (i < 0) return;
  if (i == BR_TEETH) { bathOpen = false; if (teethAllowed()) startTeeth(); return; }
  if (i == BR_SWEEP && !pet.poops) { sfxPlay(SFX_DENY); fpShowToast(S_NOTHING_SWEEP, UI_BAR_WARN); return; }
  if (i == BR_BUBBLE && !pet.soapCount) { sfxPlay(SFX_DENY); fpShowToast(S_NEED_SOAP, UI_BAR_BAD); return; }
  if (i == BR_BRUSH && !pet.brushOwned) { sfxPlay(SFX_DENY); fpShowToast(S_NEED_BRUSH, UI_BAR_BAD); return; }
  sfxPlay(SFX_TAP);
  bathOpen = false;
  if (i == BR_SWEEP) startSweep();
  else if (i == BR_SHOWER) { bathKind = 0; startBath(); }
  else if (i == BR_BUBBLE) { bathKind = 1; startBath(); }
  else if (i == BR_SCRUB) startScrub();
  else if (pet.brush()) sfxPlay(SFX_HEART);
}

// ---------- the Stadium: the Tournament (rules in tourney.h, prizes in Pet::tourFinish) ----------
//
// On the town map. Eleven events, three to a page. Pick one and your companion and two random
// Pokemon (whose sprites are on the card) compete by themselves; then the podium.

#define TOUR_PER_PAGE 3
#define TOUR_PAGES ((TOUR_EVENTS + TOUR_PER_PAGE - 1) / TOUR_PER_PAGE)
#define TOUR_ROW_Y(i) (104 + (i) * 76)
#define TOUR_ROW_H 64
#define TOUR_LX0 100                       // where a runner starts and finishes on its lane
#define TOUR_LX1 372
#define TOUR_LANE_G(i) (190 + (i) * 88)    // the ground line of lane i
#define TOUR_TURN_MS 3200                  // one attempt in the jumps, weights and dives
#define TOUR_INTRO_MS 1400                 // "3 2 1 GO" before the event
#define TOUR_RACE_MS 9000                  // the fastest runner's time on screen; the others in proportion
#define TOUR_RACE_MAX_MS 12000

static uint8_t tourPage = 0;               // the list page
static uint8_t tourPhase = 0;              // 0 the list, 1 the event, 2 the result
static uint8_t tourEv = 0;
static Athlete tourAth[3];                 // 0 = your companion, 1 and 2 the rivals
static float tourMark[3];
static uint8_t tourPlace = 1;
static uint32_t tourT0 = 0, tourResultAt = 0;
static Pet::TourPay tourPay = { 0, false, false, false };
static PmdMon tourMon[2];                  // the rivals' sprites, only while an event runs

static StrId tourEvName(uint8_t ev) {
  static const StrId N[TOUR_EVENTS] = { S_EV_SPRINT, S_EV_HURDLES, S_EV_SWIM, S_EV_LONGJUMP, S_EV_HIGHJUMP, S_EV_LIFT,
                                        S_EV_CLIMB, S_EV_DIVE, S_EV_SKATE, S_EV_TORCH, S_EV_TRAIL };
  return N[ev % TOUR_EVENTS];
}

// races (and the climb) run side by side; the jumps, weights and dives go one at a time
static bool tourIsRace(uint8_t ev) {
  return !(ev == EV_LONGJUMP || ev == EV_HIGHJUMP || ev == EV_LIFT || ev == EV_DIVE);
}

static void tourFmtMark(uint8_t ev, float m, char *b, size_t n) {
  switch (eventUnit(ev)) {
    case UNIT_METERS: snprintf(b, n, "%.2f m", (double)m); break;
    case UNIT_KG: snprintf(b, n, "%d kg", (int)(m + 0.5f)); break;
    case UNIT_POINTS: snprintf(b, n, "%.1f", (double)m); break;
    case UNIT_MINSEC: snprintf(b, n, "%d:%02d", (int)m / 60, (int)m % 60); break;
    default: snprintf(b, n, "%.2f s", (double)m);
  }
}
static void tourFmtStored(uint8_t ev, uint16_t v, char *b, size_t n) {
  tourFmtMark(ev, eventUnit(ev) == UNIT_MINSEC ? v / 10.0f : v / 100.0f, b, n);
}

void openStadium() {
  tourOpen = true;
  tourPage = 0;
  tourPhase = 0;
}

void tourLeave();
void tourLeaveIfIdle() {
  if (tourPhase == 0) tourLeave();
}

void tourLeave() {
  tourOpen = false;
  tourPhase = 0;
  tourMon[0].unload();
  tourMon[1].unload();
}

static float tourRand() { return random(10000) / 10000.0f; }

static void tourStart(uint8_t ev) {
  tourEv = ev;
  Athlete me = athleteOf(pet.speciesId, pet.level());
  me.geneAtk = (uint8_t)(90 + pet.ivAtk * 20 / 31);
  me.geneDef = (uint8_t)(90 + pet.ivDef * 20 / 31);
  me.geneSpe = (uint8_t)(90 + pet.ivSpe * 20 / 31);
  me.trAtk = pet.trAtk > 100 ? 100 : pet.trAtk;
  me.trDef = pet.trDef > 100 ? 100 : pet.trDef;
  me.trSpe = pet.trSpe > 100 ? 100 : pet.trSpe;
  me.mega = pet.megaActive();                            // +15 % while it is Mega
  tourAth[0] = me;
  for (int k = 0; k < 2; k++) {
    int16_t d = pet.speciesId;
    tourMon[k].unload();
    for (int tries = 0; tries < 40 && !tourMon[k].loaded; tries++) {   // a species whose sprite is on the card
      int16_t c = (int16_t)(1 + random(DEX_COUNT));
      if (c == pet.speciesId || (k == 1 && c == tourAth[1].dex) || !regionAvailable(regionOfDex(c)) || !speciesHasArt(c)) continue;
      if (tourMon[k].load(c)) d = c;
    }
    if (!tourMon[k].loaded) tourMon[k].load(d);
    int lv = (int)pet.level() + (int)random(9) - 4;
    tourAth[1 + k] = rivalAthlete(d, (uint16_t)(lv < 1 ? 1 : lv), tourRand(), tourRand(), tourRand(), tourRand());
  }
  for (int i = 0; i < 3; i++) tourMark[i] = eventMark(ev, performance(athleteRating(tourAth[i], ev), tourRand()));
  tourPlace = playerPlace(tourMark[0], tourMark[1], tourMark[2], eventLowerWins(ev));
  tourT0 = millis();
  tourPhase = 1;
  sfxPlay(SFX_TAP);
}

// how long each runner takes on screen: the fastest 4.5 s, the others in proportion (at most 8 s)
static uint32_t tourRunMs(int i) {
  float best = tourMark[0];
  for (int k = 1; k < 3; k++) {
    if (eventLowerWins(tourEv) ? tourMark[k] < best : tourMark[k] > best) best = tourMark[k];
  }
  float r = eventLowerWins(tourEv) ? tourMark[i] / best : best / tourMark[i];
  uint32_t ms = (uint32_t)((float)TOUR_RACE_MS * r);
  return ms > TOUR_RACE_MAX_MS ? TOUR_RACE_MAX_MS : ms;
}

static uint32_t tourPlayTotalMs() {
  if (!tourIsRace(tourEv)) return TOUR_INTRO_MS + 3 * TOUR_TURN_MS + 1000;
  uint32_t m = 0;
  for (int i = 0; i < 3; i++) if (tourRunMs(i) > m) m = tourRunMs(i);
  return TOUR_INTRO_MS + m + 1200;
}

static void tourFinishNow() {
  uint16_t stored = eventMarkStore(tourEv, tourMark[0]);
  tourPay = pet.tourFinish(tourEv, tourPlace, stored);
  tourPhase = 2;
  tourResultAt = millis();
  sfxPlay(tourPlace == 1 ? SFX_VICTORY : SFX_MEDAL);
}

// ---- the venues, each a few shapes
static void tourBands(uint16_t c1, uint16_t c2) {
  for (int i = 0; i < 3; i++) gfx->fillRect(0, TOUR_LANE_G(i) - 66, 466, 80, (i & 1) ? c2 : c1);
}

static void tourVenue(uint8_t ev) {
  const uint16_t W = 0xFFFF;
  switch (ev) {
    case EV_SPRINT:
    case EV_HURDLES: {
      gfx->fillScreen(C565(0x8f, 0xc8, 0xea));
      gfx->fillRect(0, 66, 466, 34, C565(0x7a, 0x7f, 0x8c));                       // the stands
      for (int x = 4; x < 466; x += 12) gfx->fillRect(x, 72 + ((x / 12) % 3) * 8, 6, 6, (x / 12) % 2 ? C565(0xe8, 0x50, 0x3a) : C565(0xf8, 0xd9, 0x4a));
      tourBands(C565(0xc4, 0x6b, 0x3c), C565(0xb8, 0x60, 0x34));
      for (int i = 0; i < 4; i++) gfx->fillRect(0, TOUR_LANE_G(0) - 68 + i * 88 - (i ? 4 : 0), 466, 2, W);
      gfx->fillRect(TOUR_LX1 + 18, TOUR_LANE_G(0) - 66, 4, 262, W);                   // the finish line
      if (ev == EV_HURDLES)
        for (int i = 0; i < 3; i++)
          for (int h = 0; h < 5; h++) gfx->fillRect(TOUR_LX0 + (int)((0.15f + h * 0.16f) * (TOUR_LX1 - TOUR_LX0)), TOUR_LANE_G(i) - 22, 4, 22, W);
      break;
    }
    case EV_SWIM:
      gfx->fillScreen(C565(0xdc, 0xee, 0xf6));
      tourBands(C565(0x4f, 0x9b, 0xd8), C565(0x62, 0xa9, 0xe0));
      for (int i = 0; i < 4; i++)
        for (int x = 0; x < 466; x += 14) gfx->fillRect(x, TOUR_LANE_G(0) - 68 + i * 88 - (i ? 4 : 0), 8, 4, (x / 14) % 2 ? C565(0xe8, 0x50, 0x3a) : W);
      gfx->fillRect(TOUR_LX1 + 18, TOUR_LANE_G(0) - 66, 4, 262, W);
      break;
    case EV_SKATE:
      gfx->fillScreen(C565(0xcf, 0xe8, 0xf4));
      tourBands(C565(0xe4, 0xf2, 0xfa), C565(0xd2, 0xe8, 0xf4));
      for (int i = 0; i < 4; i++) gfx->fillRect(0, TOUR_LANE_G(0) - 68 + i * 88 - (i ? 4 : 0), 466, 2, C565(0x8f, 0xc0, 0xe0));
      gfx->fillRect(TOUR_LX1 + 18, TOUR_LANE_G(0) - 66, 4, 262, C565(0xe8, 0x50, 0x3a));
      break;
    case EV_TORCH:
      gfx->fillScreen(C565(0x6a, 0x80, 0xb8));
      for (int x = 0; x < 466; x += 46) gfx->fillRect(x, 70 + (x / 46 % 3) * 10, 34, 40, C565(0x3c, 0x48, 0x68));    // the city
      tourBands(C565(0x5a, 0x5e, 0x6a), C565(0x52, 0x56, 0x62));
      for (int i = 0; i < 4; i++) for (int x = 0; x < 466; x += 30) gfx->fillRect(x, TOUR_LANE_G(0) - 68 + i * 88 - (i ? 4 : 0), 16, 2, C565(0xf8, 0xd9, 0x4a));
      break;
    case EV_TRAIL:
      gfx->fillScreen(C565(0x3c, 0x8a, 0x4c));
      for (int x = 10; x < 466; x += 38) { gfx->fillRect(x, 70, 8, 40, C565(0x7e, 0x55, 0x30)); gfx->fillCircle(x + 4, 66, 16, C565(0x2f, 0x6e, 0x3c)); }
      tourBands(C565(0x9a, 0x70, 0x42), C565(0x8c, 0x64, 0x3a));
      for (int i = 0; i < 3; i++) for (int h = 0; h < 4; h++) gfx->fillRect(TOUR_LX0 + 30 + h * 70, TOUR_LANE_G(i) - 10, 22, 10, C565(0x6a, 0x48, 0x28));   // logs
      gfx->fillRect(TOUR_LX1 + 18, TOUR_LANE_G(0) - 66, 4, 262, W);
      break;
    case EV_CLIMB:
      gfx->fillScreen(C565(0x8f, 0xc8, 0xea));
      gfx->fillRect(40, 70, 386, 330, C565(0x8a, 0x78, 0x66));                      // the wall, three climbing lines
      for (int i = 0; i < 3; i++) for (int y = 90; y < 390; y += 34) gfx->fillCircle(150 + i * 100 + ((y / 34) % 2) * 14, y, 5, (y / 34) % 2 ? C565(0xe8, 0x50, 0x3a) : C565(0xf8, 0xd9, 0x4a));
      break;
    case EV_LONGJUMP:
      gfx->fillScreen(C565(0x8f, 0xc8, 0xea));
      gfx->fillRect(0, 150, 466, 220, C565(0xc4, 0x6b, 0x3c));                      // the run-up
      gfx->fillRect(300, 150, 166, 220, C565(0xf0, 0xd8, 0x90));                    // the sand pit
      gfx->fillRect(296, 150, 6, 220, W);                                            // the board
      break;
    case EV_HIGHJUMP:
      gfx->fillScreen(C565(0xb8, 0xc8, 0xd8));
      gfx->fillRect(0, 300, 466, 100, C565(0x6a, 0x7a, 0x90));
      gfx->fillRect(330, 290, 110, 50, C565(0x3a, 0x6f, 0xc8));                     // the mat
      gfx->fillRect(300, 150, 6, 150, W); gfx->fillRect(392, 150, 6, 150, W);        // the posts
      gfx->fillRect(300, 170, 98, 4, C565(0xe8, 0x50, 0x3a));                        // the bar
      break;
    case EV_LIFT:
      gfx->fillScreen(C565(0x1c, 0x1c, 0x2c));
      gfx->fillRect(30, 330, 406, 40, C565(0x6a, 0x48, 0x28));                      // the stage
      for (int i = 0; i < 3; i++) gfx->fillCircle(110 + i * 120, 70, 40 - (i & 1) * 8, C565(0x3a, 0x3a, 0x58));   // the spotlights
      break;
    default:   // diving
      gfx->fillScreen(C565(0x8f, 0xc8, 0xea));
      gfx->fillRect(0, 290, 466, 110, C565(0x4f, 0x9b, 0xd8));
      gfx->fillRect(60, 160, 120, 10, C565(0xc8, 0xc8, 0xd0)); gfx->fillRect(60, 160, 8, 140, C565(0x8a, 0x90, 0xa0));   // the platform
      break;
  }
}

static void tourDrawMon(int i, int x, int ground, uint8_t act, uint32_t t) {
  PmdMon &m = (i == 0) ? pmd : tourMon[i - 1];
  if (!m.loaded) { gfx->fillCircle(x, ground - 22, 18, i == 0 ? UI_BAR_OK : UI_BAR_WARN); return; }
  if (!m.has(act)) act = PMD_IDLE;
  drawPmdActZ(m, act, x, ground, t, true, false, 3, 66, 46);     // zoomed out: the whole track and its crowd fit
}

// The crowd along the top (heads bobbing in a wave) and pennants, the same everywhere
static void tourCrowd(uint32_t now, bool flags) {
  static const uint16_t SK[4] = { 0xF6B6, 0xDD70, 0xB4A8, 0x8B66 };
  static const uint16_t CL[6] = { 0xE8A8, 0xF7E0, 0x3C9F, 0x4DE9, 0xC81F, 0xFFFF };
  for (int x = 6; x < 466; x += 14) {
    int k = x / 14;
    int bob = (int)(sinf(now * 0.006f + k * 0.7f) * 3.0f);
    gfx->fillRect(x, 92 + bob, 9, 9, CL[(k * 5) % 6]);
    gfx->fillCircle(x + 4, 88 + bob, 4, SK[(k * 3) % 4]);
    if ((now / 500 + k) % 9 == 0) gfx->fillRect(x - 1, 78 + bob, 2, 8, SK[(k * 3) % 4]);   // an arm up
  }
  if (flags) {
    for (int x = 10; x < 466; x += 46) {
      gfx->fillRect(x, 60, 2, 30, 0xFFFF);
      int w = 12 + (int)(sinf(now * 0.01f + x) * 3.0f);
      gfx->fillTriangle(x + 2, 60, x + 2 + w, 66, x + 2, 72, ((x / 46) & 1) ? 0xE8A8 : 0xF7E0);
    }
  }
}

// what each venue adds: water ripples, ice sparkles, the torch flame, spotlights, chalk and dust
static void tourExtras(uint8_t ev, uint32_t now) {
  switch (ev) {
    case EV_SWIM:
      for (int i = 0; i < 3; i++)
        for (int k = 0; k < 7; k++) gfx->fillRect((int)((now / 14 + k * 71 + i * 23) % 466), TOUR_LANE_G(i) - 30 + (k & 1) * 12, 12, 2, 0xFFFF);
      break;
    case EV_SKATE:
      for (int k = 0; k < 14; k++)
        if (((now / 120) + k * 5) % 7 < 2) gfx->fillRect((k * 83 + (now / 40) % 40) % 460, TOUR_LANE_G(k % 3) - 40, 3, 3, 0xFFFF);
      break;
    case EV_TORCH: {
      int fx = TOUR_LX1 + 38, fy = TOUR_LANE_G(0) - 40;
      int fl = (int)(sinf(now * 0.03f) * 4.0f);
      gfx->fillRect(fx - 2, fy, 4, 40, 0x7BCF);
      gfx->fillTriangle(fx - 10, fy, fx + 10, fy, fx, fy - 28 - fl, 0xFBE0);
      gfx->fillTriangle(fx - 5, fy, fx + 5, fy, fx, fy - 16 - fl, 0xFFE0);
      break;
    }
    case EV_LIFT: {
      int sx = 233 + (int)(sinf(now * 0.0014f) * 150.0f);
      gfx->fillTriangle(sx - 6, 20, sx + 6, 20, sx - 70, 330, 0x4A69);
      gfx->fillTriangle(sx - 6, 20, sx + 6, 20, sx + 70, 330, 0x4A69);
      break;
    }
    case EV_DIVE:
      for (int k = 0; k < 8; k++) gfx->fillRect((int)((now / 18 + k * 61) % 466), 300 + (k % 3) * 22, 14, 2, 0xFFFF);
      break;
    case EV_CLIMB:
      for (int i = 0; i < 3; i++) for (int y = 110; y < 380; y += 68) gfx->fillRect(146 + i * 100 + ((y / 34) % 2) * 14, y + 8, 8, 3, 0xFFFF);
      break;
    case EV_HURDLES:
      for (int i = 0; i < 3; i++)
        for (int h = 0; h < 5; h++) gfx->fillRect(TOUR_LX0 + (int)((0.15f + h * 0.16f) * (TOUR_LX1 - TOUR_LX0)) - 3, TOUR_LANE_G(i), 10, 3, 0x4208);
      break;
    default: break;
  }
}

static void tourLabel(const char *s, int x, int y, uint16_t col) {
  gfx->fillRoundRect(x - 4, y - 14, uiTextWidth(UIF_SMALL, s) + 8, 20, 6, 0x0000);
  uiText(UIF_SMALL, x, y, s, col, 0);
}

static void renderTourPlay() {
  const uint32_t tAll = millis() - tourT0;
  const bool intro = tAll < TOUR_INTRO_MS;
  const uint32_t t = intro ? 0 : tAll - TOUR_INTRO_MS;
  tourVenue(tourEv);
  tourCrowd(tAll, tourEv != EV_LIFT);
  tourExtras(tourEv, tAll);
  char b[24];
  uiTextFit(UIF_MID, CX, 50, T(tourEvName(tourEv)), 0xFFFF, 1, 260);
  if (intro) {                                       // 3 - 2 - 1 - GO, with a tick on each
    static int lastCount = -1;
    int c = (int)(tAll * 4 / TOUR_INTRO_MS);        // 0 = 3, 1 = 2, 2 = 1, 3 = GO
    if (c != lastCount) { lastCount = c; sfxPlay(SFX_TAP); }
    const char *num[4] = { "3", "2", "1", "GO!" };
    uiText(UIF_HUGE, CX, 262, num[c > 3 ? 3 : c], c == 3 ? 0xFFE0 : 0xFFFF, 1);
  } else { static int lastCount = 0; (void)lastCount; }
  if (tourIsRace(tourEv)) {
    const bool climb = tourEv == EV_CLIMB;
    for (int i = 0; i < 3; i++) {
      uint32_t run = tourRunMs(i);
      float p = t >= run ? 1.0f : (float)t / (float)run;
      if (climb) {
        int x = 150 + i * 100, y = 390 - (int)(p * 300);
        tourDrawMon(i, x, y, PMD_HOP, t);
      } else {
        int x = TOUR_LX0 + (int)(p * (TOUR_LX1 - TOUR_LX0));
        if (p > 0.0f && p < 1.0f && tourEv != EV_SWIM && tourEv != EV_SKATE)      // dust kicked up behind a runner
          for (int d = 0; d < 3; d++) gfx->fillRect(x - 16 - d * 9 - (int)((t / 60 + d) % 4) * 2, TOUR_LANE_G(i) - 4 - d * 3, 5 - d, 4 - d, 0xC5D1);
        tourDrawMon(i, x, TOUR_LANE_G(i), p >= 1.0f ? PMD_IDLE : PMD_WALKR, t);
        if (p > 0.0f && p < 1.0f) {                                                // the leader wears a marker
          bool lead = true;
          for (int k = 0; k < 3; k++) if (k != i && (float)t / (float)tourRunMs(k) > p + 0.001f) lead = false;
          if (lead) gfx->fillTriangle(x - 6, TOUR_LANE_G(i) - 58, x + 6, TOUR_LANE_G(i) - 58, x, TOUR_LANE_G(i) - 48, 0xFFE0);
        }
      }
      if (t >= run) { tourFmtMark(tourEv, tourMark[i], b, sizeof(b)); tourLabel(b, climb ? 120 + i * 100 : 24, climb ? 70 : TOUR_LANE_G(i) - 70, i == 0 ? 0xFFE0 : 0xFFFF); }
    }
  } else {
    const int turn = (int)(t / TOUR_TURN_MS);          // 0 and 1 the rivals, 2 your companion
    static const uint8_t ORDER[3] = { 1, 2, 0 };
    for (int s = 0; s < 3; s++) {
      int i = ORDER[s];
      int gy = TOUR_LANE_G(s);
      bool done = !intro && turn > s, now = !intro && turn == s;
      uint32_t lt = t > (uint32_t)(s * TOUR_TURN_MS) ? t - (uint32_t)(s * TOUR_TURN_MS) : 0;
      if (tourEv == EV_LONGJUMP) {     // run up to the board, jump, land in the sand pit
        JumpPose jp = longJumpPose(done ? TOUR_TURN_MS : (now ? lt : 0), TOUR_TURN_MS, tourMark[i]);
        tourDrawMon(i, jp.x, gy - jp.lift, jp.phase == 2 ? PMD_HOP : jp.phase == 1 ? PMD_WALKR : PMD_IDLE, lt);
      } else tourDrawMon(i, 150, gy, now ? PMD_HOP : PMD_IDLE, lt);
      if (now) uiText(UIF_BIG, 70, gy - 22, ">", 0xFFE0, 1);
      if (done || (now && lt > TOUR_TURN_MS - 700)) { tourFmtMark(tourEv, tourMark[i], b, sizeof(b)); tourLabel(b, 250, gy - 24, i == 0 ? 0xFFE0 : 0xFFFF); }
    }
  }
  if (tourIsRace(tourEv) && !intro) {                // a photo finish: a white flash when the top two are within 3 %
    uint32_t r0 = tourRunMs(0), r1 = tourRunMs(1), r2 = tourRunMs(2), lo = r0 < r1 ? r0 : r1; lo = lo < r2 ? lo : r2;
    uint32_t mid = r0 + r1 + r2 - lo - (r0 > r1 ? (r0 > r2 ? r0 : r2) : (r1 > r2 ? r1 : r2));
    if (mid < lo + lo / 33 && t >= lo && t < lo + 260) gfx->fillRect(TOUR_LX1 + 12, TOUR_LANE_G(0) - 66, 16, 262, 0xFFFF);
  }
  gfx->flush();
  if (tAll >= tourPlayTotalMs()) tourFinishNow();
}

static void renderTourResult() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  const uint16_t medal = tourPlace == 1 ? C565(0xf8, 0xc8, 0x2a) : tourPlace == 2 ? C565(0xb8, 0xc0, 0xd0) : C565(0xc8, 0x7a, 0x3a);
  gfx->fillCircle(CX, 92, 26, medal);
  gfx->drawCircle(CX, 92, 26, UI_INK);
  char n[4]; snprintf(n, sizeof(n), "%u", (unsigned)tourPlace);
  uiText(UIF_BIG, CX, 106, n, UI_INK, 1);
  uiTextFit(UIF_MID, CX, 150, T(tourPlace == 1 ? S_TOUR_GOLD : tourPlace == 2 ? S_TOUR_SILVER : S_TOUR_BRONZE), UI_INK, 1, 280);
  uiTextFit(UIF_SMALL, CX, 176, T(tourEvName(tourEv)), UI_TRACK_TEXT, 1, 260);
  // the three, best first
  int order[3] = { 0, 1, 2 };
  for (int a = 0; a < 3; a++) for (int b2 = a + 1; b2 < 3; b2++) {
    bool better = eventLowerWins(tourEv) ? tourMark[order[b2]] < tourMark[order[a]] : tourMark[order[b2]] > tourMark[order[a]];
    if (tourMark[order[b2]] == tourMark[order[a]]) better = order[b2] == 0;   // a tie goes to the player
    if (better) { int tmp = order[a]; order[a] = order[b2]; order[b2] = tmp; }
  }
  for (int r = 0; r < 3; r++) {
    int i = order[r], y = 196 + r * 40;
    gfx->fillRoundRect(76, y, 314, 34, 8, i == 0 ? UI_BAR_OK : UI_WHITE);
    gfx->drawRoundRect(76, y, 314, 34, 8, UI_INK);
    char rk[4]; snprintf(rk, sizeof(rk), "%d", r + 1);
    uiText(UIF_SMALL, 92, y + 23, rk, i == 0 ? UI_WHITE : UI_INK, 0);
    uiTextFit(UIF_SMALL, 116, y + 23, i == 0 ? DEX_TBL[pet.speciesId].name : DEX_TBL[tourAth[i].dex].name, i == 0 ? UI_WHITE : UI_INK, 0, 150);
    char mk[24]; tourFmtMark(tourEv, tourMark[i], mk, sizeof(mk));
    uiText(UIF_SMALL, 376, y + 23, mk, i == 0 ? UI_WHITE : UI_INK, 2);
  }
  char c[48];
  snprintf(c, sizeof(c), T(S_TOUR_COINS_FMT), (unsigned)tourPay.coins);
  uiTextFit(UIF_SMALL, CX, 336, c, UI_INK, 1, 280);
  if (tourPay.bonus) { snprintf(c, sizeof(c), T(S_TOUR_BONUS_FMT), (unsigned)TOUR_DAILY_BONUS); uiTextFit(UIF_TINY, CX, 356, c, UI_BAR_OK, 1, 280); }
  if (tourPay.stone) uiTextFit(UIF_TINY, CX, 372, T(S_MEGA_GOT), C565(0x7a, 0x4f, 0xd0), 1, 280);
  else if (tourPay.bonus && pet.megaStones < MEGA_STONE_MAX) { snprintf(c, sizeof(c), T(S_MEGA_PROG_FMT), (unsigned)pet.megaGoldDays); uiTextFit(UIF_TINY, CX, 372, c, UI_TRACK_TEXT, 1, 280); }
  if (tourPay.record) uiTextFit(UIF_SMALL, CX, 392, T(S_TOUR_RECORD), UI_BAR_WARN, 1, 280);
  gfx->flush();
}

static void renderTourList() {
  gfx->fillScreen(RGB565_BLACK);
  fillPageBg(UI_BG_DAY);
  uiTextFit(UIF_BIG, CX, 66, T(S_TOURNAMENT), UI_INK, 1, 250);
  // the medals: gold, silver, bronze
  const uint16_t mc[3] = { C565(0xf8, 0xc8, 0x2a), C565(0xb8, 0xc0, 0xd0), C565(0xc8, 0x7a, 0x3a) };
  const uint16_t mv[3] = { pet.tourGold, pet.tourSilver, pet.tourBronze };
  for (int k = 0; k < 3; k++) {
    int x = CX - 92 + k * 62;
    gfx->fillCircle(x, 90, 8, mc[k]); gfx->drawCircle(x, 90, 8, UI_INK);
    char m[8]; snprintf(m, sizeof(m), "%u", (unsigned)mv[k]);
    uiText(UIF_SMALL, x + 14, 96, m, UI_INK, 0);
  }
  drawExitBtn();
  const bool can = pet.canCompete();
  for (int r = 0; r < TOUR_PER_PAGE; r++) {
    int ev = tourPage * TOUR_PER_PAGE + r;
    if (ev >= TOUR_EVENTS) break;
    int y = TOUR_ROW_Y(r) + 8;
    gfx->fillRoundRect(76, y, 314, TOUR_ROW_H, 14, can ? UI_WHITE : UI_TRACK_TEXT);
    gfx->drawRoundRect(76, y, 314, TOUR_ROW_H, 14, UI_INK);
    uiTextFit(UIF_MID, 92, y + 28, T(tourEvName(ev)), UI_INK, 0, 190);
    char bst[24];
    if (pet.tourBest[ev]) tourFmtStored(ev, pet.tourBest[ev], bst, sizeof(bst)); else snprintf(bst, sizeof(bst), "--");
    char l[40]; snprintf(l, sizeof(l), "%s %s", T(S_TOUR_BEST), bst);
    uiTextFit(UIF_TINY, 92, y + 52, l, UI_TRACK_TEXT, 0, 190);
    gfx->fillTriangle(364, y + 20, 364, y + 44, 378, y + 32, can ? UI_BAR_OK : UI_BG_DAY);   // an arrow on the right
  }
  for (uint8_t i = 0; i < TOUR_PAGES; i++)
    gfx->fillCircle(CX - (TOUR_PAGES - 1) * 12 + i * 24, 346, i == tourPage ? 5 : 3, i == tourPage ? UI_INK : UI_TRACK_TEXT);
  gfx->flush();
}

void renderTournament() {
  if (tourPhase == 1) renderTourPlay();
  else if (tourPhase == 2) renderTourResult();
  else renderTourList();
}

void tourTap(int16_t x, int16_t y) {
  if (tourPhase == 1) return;                                    // the event plays by itself
  if (tourPhase == 2) {
    if (millis() - tourResultAt < 700) return;                   // the podium is seen first
    tourPhase = 0;
    tourMon[0].unload();
    tourMon[1].unload();
    return;
  }
  if (exitHit(x, y)) { tourLeave(); return; }
  for (int r = 0; r < TOUR_PER_PAGE; r++) {
    int ev = tourPage * TOUR_PER_PAGE + r;
    int ry = TOUR_ROW_Y(r) + 8;
    if (ev >= TOUR_EVENTS || x < 76 || x > 390 || y < ry || y > ry + TOUR_ROW_H) continue;
    if (!pet.canCompete()) { sfxPlay(SFX_DENY); fpShowToast(S_TOUR_TIRED, UI_BAR_BAD); return; }
    tourStart((uint8_t)ev);
    return;
  }
  if (y > 320 && y < 372) {                                      // the page dots
    tourPage = (uint8_t)((tourPage + (x < CX ? TOUR_PAGES - 1 : 1)) % TOUR_PAGES);
    sfxPlay(SFX_TAP);
  }
}

// a horizontal swipe turns the list page
void tourSwipe(int dir) {
  if (tourPhase != 0) return;
  tourPage = (uint8_t)((tourPage + (dir > 0 ? TOUR_PAGES - 1 : 1)) % TOUR_PAGES);
  sfxPlay(SFX_TAP);
}

// ---------- the sleep menu ----------

void renderSleepMenu() {
  drawMenuTitle(S_SLEEP_TITLE);
  drawFoodRow(0, SPR_ICON_LIGHT, T(S_SLEEP_NOW), 0, UI_BG_DAY);
  drawFoodRow(1, SPR_CARE_CLOCK, T(S_NAP), 0, UI_BG_DAY);
  drawFoodRow(2, SPR_CARE_NOTE, T(S_LULLABY), 0, UI_BG_DAY);
  gfx->flush();
}

void sleepMenuTap(int16_t x, int16_t y) {
  if (!inPanel(x, y)) { sleepOpen = false; return; }
  int i = foodRowHit(x, y);
  if (i < 0 || i > 2) return;
  sfxPlay(SFX_TAP);
  sleepOpen = false;
  if (i == 0) pet.toggleLight();
  else if (i == 1) pet.startNap();
  else if (pet.lullaby()) audioMusic(MUS_LULLABY);
}

// ---------- the scrub game ----------

struct ScrubSpot { int16_t x, y; uint8_t hp; };
ScrubSpot scrubSpot[SCRUB_SPOTS];
uint32_t scrubLastRub = 0, scrubDoneUntil = 0;
bool scrubPlaced = false;     // the spots go onto the sprite once it has been drawn

void startScrub() {
  if (pet.isEgg() || pet.sleeping || pet.ceremony) return;
  for (int i = 0; i < SCRUB_SPOTS; i++) {
    scrubSpot[i].x = (int16_t)(186 + random(95));   // on the creature, not in the air
    scrubSpot[i].y = (int16_t)(290 + random(66));
    scrubSpot[i].hp = SCRUB_HP;
  }
  scrubDoneUntil = 0;
  scrubLastRub = 0;
  scrubPlaced = false;
  scrubOpen = true;
}

// While the finger is down and moving, every SCRUB_GAP_MS over a spot is a rub.
void scrubRub(int16_t x, int16_t y) {
  uint32_t now = millis();
  if (scrubDoneUntil || now - scrubLastRub < SCRUB_GAP_MS) return;
  for (int i = 0; i < SCRUB_SPOTS; i++) {
    ScrubSpot &s = scrubSpot[i];
    if (!s.hp) continue;
    int dx = x - s.x, dy = y - s.y, r = 4 + s.hp * 4 + 18;
    if (dx * dx + dy * dy > r * r) continue;
    s.hp--;
    scrubLastRub = now;
    sfxPlay(SFX_TAP);
    break;
  }
  for (int i = 0; i < SCRUB_SPOTS; i++) if (scrubSpot[i].hp) return;
  uint8_t h0 = pet.hygiene;
  pet.scrubDone(SCRUB_SPOTS);       // all clean
  washToast(pet.hygiene - h0);
  sfxPlay(SFX_MEDAL);
  scrubDoneUntil = now + 2500;
}

void renderScrub() {
  uint32_t now = millis();
  if (scrubDoneUntil && timeUp(now, scrubDoneUntil)) { scrubOpen = false; return; }
  drawGameScene();
  uint16_t ink = fpInk();
  uiTextFit(UIF_MID, CX, 60, T(S_SCRUB), ink, 1, 250);
  if (pmd.loaded) {                 // big, so there is something to scrub
    drawPmdActZ(pmd, PMD_IDLE, CX, FP_GROUND, now, true, false, 5, 170, 250);
    if (!scrubPlaced && gSprTop.ok) {
      int top = gSprTop.y, h = FP_GROUND - top, half = h / 3 + 10;
      for (int i = 0; i < SCRUB_SPOTS; i++) {
        scrubSpot[i].x = (int16_t)(CX - half + random(2 * half + 1));
        scrubSpot[i].y = (int16_t)(top + 16 + random(h > 40 ? h - 30 : 10));
      }
      scrubPlaced = true;
    }
  } else {
    fpDrawPet(CX, FP_GROUND, PMD_IDLE, 5);
  }
  const uint16_t mud = C565(0x7a, 0x55, 0x30), mudHi = C565(0x9c, 0x74, 0x4a);
  for (int i = 0; i < SCRUB_SPOTS; i++) {
    const ScrubSpot &s = scrubSpot[i];
    if (!s.hp) continue;
    int r = 4 + s.hp * 4;
    gfx->fillCircle(s.x, s.y, r, mud);
    gfx->fillCircle(s.x - r / 3, s.y - r / 3, r / 3, mudHi);
    gfx->fillCircle(s.x + r, s.y + r / 2, r / 3, mud);
  }
  if (now - scrubLastRub < 250) {    // suds where the last rub landed
    for (int k = 0; k < 5; k++) {
      int bx = 186 + (int)((scrubLastRub / 7 + k * 53) % 95), by = 290 + (int)((scrubLastRub / 3 + k * 37) % 66);
      gfx->drawCircle(bx, by, 6 + k, C565(0xdf, 0xf4, 0xff));
    }
  }
  if (scrubDoneUntil) {
    uiTextFit(UIF_BIG, CX, 140, T(S_CLEAN_DONE), UI_BAR_OK, 1, 320);
    for (int k = 0; k < 8; k++) {
      float a = now * 0.004f + k * 0.785f;
      int sx = CX + (int)(cosf(a) * 110), sy = 240 + (int)(sinf(a) * 80);
      gfx->fillRect(sx - 1, sy - 6, 3, 13, UI_WHITE);
      gfx->fillRect(sx - 6, sy - 1, 13, 3, UI_WHITE);
    }
  } else {
    uiTextFit(UIF_SMALL, CX, 412, T(S_SCRUB_HINT), ink, 1, 280);
    drawExitBtn();
  }
  gfx->flush();
}

// ---------- on the main screen: lights off, dreams, a fresh shine ----------

// With the light off the scene goes dark, so turning it off visibly does
// something. The Zs and the dream are drawn after this and stay bright.
void drawLightsOff() {
  if (!pet.sleeping || pet.lightOn || pet.isEgg()) return;
  // halve every pixel of the scene (each 565 channel at once) and tint it blue
  uint16_t *fb = gfx->getFramebuffer();
  if (!fb) return;
  for (int y = 104; y < 312; y++) {
    uint16_t *row = fb + y * 466;
    for (int x = 0; x < 466; x++) row[x] = ((row[x] >> 1) & 0x7BEF) | 0x0004;
  }
}

// Now and then, asleep in the dark, it dreams: a bubble with something it likes.
void drawDream() {
  if (!pet.sleeping || pet.lightOn || pet.isEgg()) return;
  uint32_t now = millis();
  if ((now / 1000) % 14 >= 5) return;          // 5 s of dream every 14 s
  int hx, hy;
  petHeadAnchor(PMD_SLEEP, hx, hy);
  int bx = hx - 70, by = hy - 40;
  if (bx < 90) bx = hx + 70;
  gfx->fillCircle((hx + bx) / 2, hy - 8, 5, UI_WHITE);
  gfx->fillCircle((hx * 1 + bx * 3) / 4, hy - 22, 8, UI_WHITE);
  gfx->fillCircle(bx, by, 30, UI_WHITE);
  gfx->drawCircle(bx, by, 30, UI_INK);
  const char *const *dream[4] = { SPR_ICON_FOOD, SPR_DEC_BALL, SPR_ICON_COIN,
                                  pet.hatOn >= 0 ? SPR_HATS[pet.hatOn] : SPR_ICON_BERRY_B };
  drawMap(dream[(now / 14000) % 4], 16, bx - 16, by - 16, 2, false);
}

void drawShine() {
  if (!pet.shining() || pet.isEgg()) return;
  uint32_t now = millis();
  for (int k = 0; k < 6; k++) {
    if (((now / 180) + k) % 3 == 0) continue;  // twinkle
    int sx = (int)beh.x + (int)(cosf(k * 1.05f + now * 0.0015f) * 70);
    int sy = petGround() - 90 + (int)(sinf(k * 1.05f + now * 0.0015f) * 60);
    gfx->fillRect(sx - 1, sy - 5, 3, 11, UI_WHITE);
    gfx->fillRect(sx - 5, sy - 1, 11, 3, UI_WHITE);
  }
}

// the duck joins a bubble bath, if it has one
void drawBathDuck() {
  if (!bathUntil || bathKind != 1 || !pet.ownsDecor(DEC_DUCK)) return;
  int bob = (int)(sinf(millis() * 0.006f) * 4);
  drawMap(SPR_DEC_DUCK, 16, (int)beh.x + 40, petGround() - 60 + bob, 3, false);
}

// ===========================================================================
// Places: the map button (top right, under the purse) opens GO OUT -- the park,
// the store, the Pokemon Center and the garden. Each is a scene of its own with
// an action and a BACK button. Plus the seasonal gift and the daily weather on
// the main screen. The rules live in Pet (parkWalk, centerHeal, the garden).
// ===========================================================================

#define MAPBTN_X 394
#define MAPBTN_Y 154
#define PLACE_BTN_Y 380
#define PLACE_BTN_H 44
#define PLACE_ACT_X 110
#define PLACE_BACK_X 240
#define PLACE_BTN_W 116
#define DEX_MEOWTH 52             // the shopkeeper
#define DEX_CHANSEY 113           // the nurse
enum : uint8_t { PLACE_NONE = 0, PLACE_PARK, PLACE_STORE, PLACE_CENTER, PLACE_GARDEN, PLACE_SCHOOL, PLACE_TEETH,
                 PLACE_LAKE, PLACE_ADVENTURE, PLACE_KITCHEN,
                 PLACE_BEACH, PLACE_LIBRARY, PLACE_MUSIC, PLACE_CONTEST, PLACE_ARCADE, PLACE_JOBS, PLACE_NURSERY, PLACE_GRASS, PLACE_TRIP, PLACE_STADIUM, PLACE_MINE };

uint32_t placeAnimUntil = 0;      // the park walk animation
// An action's animation (phase 28): what is playing, when it began, where, and in
// which place -- leaving the place drops it rather than finishing it elsewhere.
enum : uint8_t { FX_NONE = 0, FX_HEAL, FX_PLANT, FX_HARVEST, FX_CHEST, FX_CASTLE, FX_SHELL, FX_BOOK, FX_JUDGES, FX_JOB };
uint8_t placeFx = FX_NONE, placeFxScene = 0;
uint32_t placeFxAt = 0;
int16_t placeFxX = 0, placeFxY = 0;
#define HEAL_MS 3500
#define JOB_WALK_MS 1200
uint32_t placeMsgUntil = 0;
char placeMsg[48] = "";
int16_t placeFriend = 0;          // the wild Pokemon met in the park, while it is shown
ParkResult placeWalk = PARK_NOTHING;
bool placeEgg = false;            // this walk found an Easter egg

// ---------- the map button and the map ----------

void drawMapButton() {
  if (!topBarShown()) return;
  gfx->fillCircle(MAPBTN_X, MAPBTN_Y, TOPBTN_R, UI_WHITE);
  gfx->drawCircle(MAPBTN_X, MAPBTN_Y, TOPBTN_R, inkColor());
  drawMap(SPR_PLACE_MAP, 16, MAPBTN_X - 16, MAPBTN_Y - 16, 2, false);
}

bool mapButtonHit(int16_t x, int16_t y) {
  if (!topBarShown()) return false;
  int dx = x - MAPBTN_X, dy = y - MAPBTN_Y, r = TOPBTN_R + 10;
  return dx * dx + dy * dy <= r * r;
}

void renderMapMenu() { renderMapGrid(); }   // a grid of tiles now: see the phase 10 code

void mapMenuTap(int16_t x, int16_t y) {
  int pl = mapGridHit(x, y);
  if (pl == -1) { mapOpen = false; return; }
  if (pl < 0) return;
  sfxPlay(SFX_TAP);
  mapOpen = false;
  if (pl == PLACE_GRASS) { startWildBattle(); return; }
  if (pl == PLACE_TRIP) { startTripFromMap(); return; }
  if (pl == PLACE_STADIUM) { openStadium(); return; }
  if (pl == PLACE_ARCADE) { if (!fpBlockedBySick()) trainOpen = true; return; }   // the arcade is the games menu
  schoolReset();
  enterPlaceFamily();
  placeScene = (uint8_t)pl;
  placeMsgUntil = 0;
  placeAnimUntil = 0;
  placeFriend = 0;
}

// ---------- shared scene pieces ----------

static void placeSay(const char *m) {
  strncpy(placeMsg, m, sizeof(placeMsg) - 1);
  placeMsg[sizeof(placeMsg) - 1] = 0;
  placeMsgUntil = millis() + 3000;
}

static void drawPlaceButtons(StrId act, bool actOn) {
  gfx->fillRoundRect(PLACE_ACT_X, PLACE_BTN_Y, PLACE_BTN_W, PLACE_BTN_H, 12, actOn ? UI_BAR_OK : UI_TRACK_TEXT);
  gfx->drawRoundRect(PLACE_ACT_X, PLACE_BTN_Y, PLACE_BTN_W, PLACE_BTN_H, 12, UI_INK);
  uiTextFit(UIF_SMALL, PLACE_ACT_X + PLACE_BTN_W / 2, uiMidY(UIF_SMALL, PLACE_BTN_Y, PLACE_BTN_H), T(act), UI_WHITE, 1, PLACE_BTN_W - 10);
  gfx->fillRoundRect(PLACE_BACK_X, PLACE_BTN_Y, PLACE_BTN_W, PLACE_BTN_H, 12, UI_WHITE);
  gfx->drawRoundRect(PLACE_BACK_X, PLACE_BTN_Y, PLACE_BTN_W, PLACE_BTN_H, 12, UI_INK);
  uiTextFit(UIF_SMALL, PLACE_BACK_X + PLACE_BTN_W / 2, uiMidY(UIF_SMALL, PLACE_BTN_Y, PLACE_BTN_H), T(S_LEAVE), UI_INK, 1, PLACE_BTN_W - 10);
}

static void fxStart(uint8_t kind, int16_t x = 0, int16_t y = 0) {
  placeFx = kind; placeFxAt = millis(); placeFxScene = placeScene; placeFxX = x; placeFxY = y;
}
static void fxSparkle(int x, int y, int r, uint16_t c) {
  gfx->drawLine(x - r, y, x + r, y, c);
  gfx->drawLine(x, y - r, x, y + r, c);
  gfx->drawLine(x - r / 2, y - r / 2, x + r / 2, y + r / 2, c);
  gfx->drawLine(x - r / 2, y + r / 2, x + r / 2, y - r / 2, c);
}
static void fxConfetti(uint32_t e) {
  static const uint16_t C[4] = { C565(0xe8, 0x50, 0x3a), C565(0xff, 0xcb, 0x05), C565(0x4f, 0x93, 0xc4), C565(0x58, 0xb8, 0x68) };
  for (int k = 0; k < 24; k++) {
    int x = (k * 53 + 40) % 400 + 33 + (int)(sinf(e * 0.004f + k) * 10);
    int y = 80 + (int)((e * (0.12f + (k % 5) * 0.02f)) + k * 17) % 300;
    gfx->fillRect(x, y, 6, 4, C[k % 4]);
  }
}
// what an action looks like, and what happens when it ends
static void drawPlaceFx() {
  extern uint8_t townRibbon, townScore;   // the contest's, defined with the town
  if (!placeFx) return;
  if (placeScene != placeFxScene) { placeFx = FX_NONE; return; }
  uint32_t now = millis(), e = now - placeFxAt;
  switch (placeFx) {
    case FX_HEAL: {                     // sparkles and hearts rise around it; the machine is in the scene
      if (e >= HEAL_MS) { placeFx = FX_NONE; placeSay(T(centerHpOnly ? S_CENTER_HP_ONLY : S_HEALED)); centerHpOnly = false; return; }
      if (e > 1700) {
        float t = (e - 1700) / 1800.0f;
        for (int k = 0; k < 7; k++) {
          int x = 150 + (int)(sinf(k * 2.1f + e * 0.003f) * 46);
          int y = FP_GROUND - 20 - (int)(fmodf(t * 160 + k * 23, 160));
          if (k % 2) drawHeartShape(x, y, 4);
          else fxSparkle(x, y, 6, C565(0xff, 0x9c, 0xc0));
        }
      }
      return;
    }
    case FX_PLANT: {                    // a watering can tips over the plot
      if (e >= 1500) { placeFx = FX_NONE; return; }
      int cx = CX - 70, cy = FP_GROUND - 90 + (int)(sinf(e * 0.01f) * 3);
      gfx->fillRoundRect(cx - 18, cy - 12, 36, 24, 6, C565(0x4f, 0x93, 0xc4));
      gfx->drawLine(cx + 18, cy - 6, cx + 40, cy + 10, C565(0x4f, 0x93, 0xc4));
      gfx->drawLine(cx + 18, cy - 5, cx + 40, cy + 11, C565(0x4f, 0x93, 0xc4));
      for (int k = 0; k < 6; k++) {
        int dy = (int)((e / 3 + k * 11) % 50);
        gfx->fillCircle(cx + 42 + (k % 3) * 6, cy + 14 + dy, 2, C565(0x9f, 0xd4, 0xf4));
      }
      return;
    }
    case FX_HARVEST: {                  // the fruits pop up and fall into the basket
      if (e >= 1200) { placeFx = FX_NONE; return; }
      static const uint16_t FC[3] = { UI_BAR_BAD, UI_BAR_WARN, C565(0xa0, 0x60, 0xc8) };
      for (int k = 0; k < 3; k++) {
        float t = e / 1200.0f;
        int x = CX - 30 + k * 30 + (int)(t * (k - 1) * 30);
        int y = FP_GROUND - 70 - (int)(sinf(t * 3.1416f) * 70) + k * 4;
        gfx->fillCircle(x, y, 9, FC[k]);
        fxSparkle(x + 10, y - 10, 4, UI_WHITE);
      }
      return;
    }
    case FX_CHEST: {                    // a chest opens with sparkles
      if (e >= 1400) { placeFx = FX_NONE; return; }
      int cx = CX, cy = 230;
      gfx->fillRoundRect(cx - 34, cy, 68, 36, 6, C565(0xb0, 0x7a, 0x45));
      gfx->drawRoundRect(cx - 34, cy, 68, 36, 6, UI_INK);
      int lift = e < 400 ? (int)(e / 400.0f * 18) : 18;
      gfx->fillRoundRect(cx - 36, cy - 14 - lift, 72, 16, 6, C565(0x9c, 0x5a, 0x34));
      gfx->drawRoundRect(cx - 36, cy - 14 - lift, 72, 16, 6, UI_INK);
      gfx->fillRect(cx - 5, cy + 6, 10, 10, UI_BAR_WARN);
      if (e > 350) for (int k = 0; k < 6; k++) fxSparkle(cx - 40 + k * 16, cy - 20 - (int)((e - 350) / 12 + k * 9) % 60, 5, C565(0xff, 0xd9, 0x5c));
      return;
    }
    case FX_CASTLE: {                   // the castle rises in three stages
      if (e >= 1500) { placeFx = FX_NONE; return; }
      int stage = 1 + (int)(e / 500), cx = 360, cy = 300;
      uint16_t sand = C565(0xe0, 0xc0, 0x80);
      gfx->fillRect(cx - 30, cy - 20, 60, 30, sand);
      if (stage >= 2) for (int k = 0; k < 3; k++) gfx->fillRect(cx - 30 + k * 24, cy - 34, 12, 14, sand);
      if (stage >= 3) { gfx->fillRect(cx - 2, cy - 54, 3, 22, UI_INK); gfx->fillTriangle(cx + 1, cy - 54, cx + 16, cy - 48, cx + 1, cy - 42, UI_BAR_BAD); }
      for (int k = 0; k < 4; k++) gfx->fillCircle(cx - 40 + k * 26, cy + 12 - (int)((e / 6 + k * 13) % 30), 2, sand);
      return;
    }
    case FX_SHELL: {                    // the shell flies up to the corner
      if (e >= 700) { placeFx = FX_NONE; return; }
      float t = e / 700.0f;
      int x = placeFxX + (int)((392 - placeFxX) * t), y = placeFxY + (int)((96 - placeFxY) * t) - (int)(sinf(t * 3.1416f) * 40);
      fpEllipse(x, y, 12 - (int)(t * 6), 9 - (int)(t * 4), C565(0xf8, 0xc8, 0xd0));
      fxSparkle(x, y, 8 + (int)(t * 6), UI_WHITE);
      return;
    }
    case FX_BOOK: {                     // the cover swings open over the page
      if (e >= 800) { placeFx = FX_NONE; return; }
      int w = (int)(150 * (1.0f - e / 800.0f));
      gfx->fillRoundRect(CX, 112, w, 170, 10, C565(0xb5, 0x32, 0x24));
      gfx->drawRoundRect(CX, 112, w, 170, 10, UI_INK);
      return;
    }
    case FX_JUDGES: {                   // three score cards, one after another, then confetti
      if (e >= 3200) { placeFx = FX_NONE; return; }
      for (int k = 0; k < 3; k++) {
        uint32_t at = 300 + k * 450;
        if (e < at) continue;
        float f = e - at < 250 ? (e - at) / 250.0f : 1.0f;             // the card flips up
        int x = 120 + k * 113, h = (int)(44 * f);
        gfx->fillRect(x - 20, 172 - h, 40, h, UI_WHITE);   // held up in front, above the ribbon counts
        gfx->drawRect(x - 20, 172 - h, 40, h, UI_INK);
        if (f >= 1.0f) {
          char n[4];
          int v = (int)townScore / 25 + (k == 1 ? 1 : 0) - (k == 2 ? 1 : 0);
          snprintf(n, sizeof(n), "%d", v < 1 ? 1 : v > 10 ? 10 : v);
          uiText(UIF_SMALL, x, 162, n, UI_INK, 1);
        }
      }
      if (e > 1700 && townRibbon) fxConfetti(e - 1700);
      return;
    }
    case FX_JOB: {                      // off to work: out of the door
      if (e >= JOB_WALK_MS) { placeFx = FX_NONE; placeScene = PLACE_NONE; return; }
      int x = 150 + (int)(e / (float)JOB_WALK_MS * 360);
      gfx->fillRect(400, FP_GROUND - 120, 46, 120, C565(0x7e, 0x55, 0x30));   // the door
      gfx->fillCircle(410, FP_GROUND - 60, 3, UI_BAR_WARN);
      fpDrawPet(x, FP_GROUND, PMD_WALKR, 3);
      return;
    }
  }
}

static void drawPlaceMsg() {
  drawPlaceFx();
  if (!placeMsgUntil) return;
  if (timeUp(millis(), placeMsgUntil)) { placeMsgUntil = 0; placeFriend = 0; return; }
  gfx->fillRoundRect(63, 112, 340, 52, 16, UI_WHITE);
  gfx->drawRoundRect(63, 112, 340, 52, 16, UI_INK);
  uiTextFit(UIF_SMALL, CX, uiMidY(UIF_SMALL, 112, 52), placeMsg, UI_INK, 1, 316);
}

static void drawTree(int x, int ground, int s) {
  gfx->fillRect(x - 3 * s, ground - 14 * s, 6 * s, 14 * s, C565(0x7e, 0x55, 0x30));
  gfx->fillCircle(x, ground - 22 * s, 13 * s, C565(0x3c, 0x8a, 0x4c));
  gfx->fillCircle(x - 7 * s, ground - 17 * s, 9 * s, C565(0x58, 0xb8, 0x68));
  gfx->fillCircle(x + 8 * s, ground - 19 * s, 8 * s, C565(0x4c, 0xa0, 0x5c));
}

static void drawIndoor(uint16_t wall, uint16_t floor) {
  for (int y = 0; y < FP_GROUND; y += 8) gfx->fillRect(0, y, 466, 8, lerp565(wall, UI_WHITE, y, FP_GROUND * 3));
  gfx->fillRect(0, FP_GROUND, 466, 466 - FP_GROUND, floor);
  for (int x = 0; x < 466; x += 40) gfx->drawFastVLine(x, FP_GROUND, 466 - FP_GROUND, lerp565(floor, UI_INK, 1, 8));
}

static void drawCounter(int y, uint16_t col) {
  gfx->fillRect(60, y, 346, 26, col);
  gfx->fillRect(60, y, 346, 6, lerp565(col, UI_WHITE, 3, 8));
  gfx->drawRect(60, y, 346, 26, UI_INK);
}

// ---------- the park ----------

static void parkScene(uint32_t now) {
  drawGameScene();
  drawTree(70, FP_GROUND, 3);
  drawTree(400, FP_GROUND, 3);
  drawTree(120, FP_GROUND - 10, 2);
  gfx->fillRoundRect(300, FP_GROUND - 34, 70, 10, 3, C565(0xb0, 0x7a, 0x45));   // bench
  gfx->fillRect(306, FP_GROUND - 24, 6, 24, C565(0x7e, 0x55, 0x30));
  gfx->fillRect(358, FP_GROUND - 24, 6, 24, C565(0x7e, 0x55, 0x30));
  for (int k = 0; k < 9; k++)                                                   // flowers
    gfx->fillCircle(150 + k * 23, FP_GROUND + 14 + (k % 3) * 9, 3, (k & 1) ? UI_BAR_BAD : UI_BAR_WARN);
  // the walk: across and back
  int x = CX;
  uint8_t act = PMD_IDLE;
  if (placeAnimUntil && timeOn(now, placeAnimUntil)) {
    float t = 1.0f - (placeAnimUntil - now) / 1800.0f;
    x = CX + (int)(sinf(t * 6.2832f) * 80);
    act = cosf(t * 6.2832f) > 0 ? PMD_WALKR : PMD_WALKL;
  } else if (placeAnimUntil) {                                                  // the walk just ended: what it found
    placeAnimUntil = 0;
    char b[48];
    if (placeEgg) { placeEgg = false; placeSay(T(S_EASTER_EGG)); sfxPlay(SFX_MEDAL); }
    else switch (placeWalk) {
      case PARK_COINS: snprintf(b, sizeof(b), T(S_PARK_COINS_FMT), pet.lastFind); sfxPlay(SFX_MEDAL); break;
      case PARK_BERRY: snprintf(b, sizeof(b), "%s", T(S_PARK_BERRY)); sfxPlay(SFX_EAT); break;
      case PARK_FRIEND: {
        int16_t d = 0;
        for (int t2 = 0; t2 < 40 && !d; t2++) {
          int16_t c = (int16_t)(1 + random(DEX_COUNT));
          if (regionAvailable(regionOfDex(c)) && thumbs.get(c)) d = c;
        }
        placeFriend = d ? d : 16;
        snprintf(b, sizeof(b), T(S_PARK_FRIEND_FMT), DEX_TBL[placeFriend].name);
        sfxPlay(SFX_HEART);
        break;
      }
      default: snprintf(b, sizeof(b), "%s", T(S_PARK_NOTHING)); break;
    }
    placeSay(b);
  }
  for (int k = 0; k < 5; k++) {                                                // leaves drift down
    int lx = 60 + k * 85 + (int)(sinf(now * 0.002f + k) * 18);
    int ly = 110 + (int)((now / (28 + k * 3) + k * 70) % 260);
    fpEllipse(lx, ly, 5, 3, (k & 1) ? C565(0xe8, 0xa0, 0x30) : C565(0x58, 0xb8, 0x68));
  }
  fpDrawPet(x, FP_GROUND, act, 4);
  if (placeFriend && placeMsgUntil) fpThumb(placeFriend, 340, FP_GROUND - 40, 2, false);
}

// ---------- the store, the center, the garden ----------

static void storeScene() {
  drawIndoor(C565(0xf0, 0xd8, 0xa8), C565(0xb0, 0x7a, 0x45));
  for (int r = 0; r < 2; r++) {                                                 // shelves full of things
    int sy = 150 + r * 62;
    gfx->fillRect(80, sy + 34, 306, 6, C565(0x7e, 0x55, 0x30));
    for (int k = 0; k < 6; k++) {
      const char *const *ic = r == 0 ? SPR_FOODS[k % FOOD_COUNT] : SPR_HATS[k % HAT_COUNT];
      drawMap(ic, 16, 92 + k * 48, sy, 2, false);
    }
  }
  fpThumb(DEX_MEOWTH, 360, 262 + (int)(sinf(millis() * 0.004f) * 3), 2, false);   // the shopkeeper bobs
  drawCounter(290, C565(0x9c, 0x5a, 0x34));
  drawCapsuleMachine();
  fpDrawPet(205, FP_GROUND, PMD_IDLE, 3);
}

static void centerScene() {
  uint32_t now = millis();
  drawIndoor(C565(0xf8, 0xc8, 0xd0), C565(0xe8, 0xe8, 0xf0));
  drawMap(SPR_PLACE_CROSS, 16, CX - 32, 120, 4, false);
  bool healing = placeFx == FX_HEAL && placeScene == placeFxScene;
  uint32_t e = healing ? now - placeFxAt : 0;
  int nod = healing && e < 500 ? (int)(sinf(e * 0.0126f) * 6) : 0;               // Chansey nods
  fpThumb(DEX_CHANSEY, 340, 262 + nod, 2, false);
  // the healing machine: six ball slots on the counter
  int mx = 225, my = 252;
  gfx->fillRoundRect(mx - 66, my - 4, 132, 40, 10, C565(0xd8, 0xd8, 0xe4));
  gfx->drawRoundRect(mx - 66, my - 4, 132, 40, 10, UI_INK);
  for (int i = 0; i < 6; i++) {
    int bx = mx - 50 + i * 20, by = my + 16;
    bool lit = healing ? (e < 1700 ? (int)(e / 260) % 6 == i || (int)(e / 260) >= 6 : (e / 150) % 2 == 0)
                       : (now / 500) % 6 == (uint32_t)i;                          // idle: a soft glow walks along
    gfx->fillCircle(bx, by, 7, UI_BAR_BAD);
    gfx->fillRect(bx - 7, by, 15, 7, UI_WHITE);
    gfx->drawCircle(bx, by, 7, UI_INK);
    if (lit) { gfx->fillCircle(bx, by, 5, C565(0xff, 0xf4, 0x90)); gfx->drawCircle(bx, by, 9, C565(0xff, 0xd9, 0x5c)); }
  }
  drawCounter(290, C565(0xe0, 0x50, 0x60));
  fpDrawPet(150, FP_GROUND, PMD_IDLE, 3);
}

static void gardenScene() {
  drawGameScene();
  drawTree(60, FP_GROUND, 2);
  drawTree(410, FP_GROUND, 2);
  // the plot
  gfx->fillRoundRect(170, FP_GROUND - 18, 126, 30, 10, C565(0x6a, 0x48, 0x2c));
  for (int k = 0; k < 4; k++) gfx->drawFastHLine(180, FP_GROUND - 12 + k * 7, 106, C565(0x52, 0x36, 0x20));
  uint8_t g = pet.gardenPercent();
  if (pet.plantEpoch) {
    int h = 10 + g * 70 / 100;                                                  // it grows
    gfx->fillRect(CX - 2, FP_GROUND - 18 - h, 5, h, C565(0x3c, 0x8a, 0x4c));
    if (g >= 30) { gfx->fillCircle(CX - 12, FP_GROUND - 18 - h / 2, 8, C565(0x58, 0xb8, 0x68)); gfx->fillCircle(CX + 13, FP_GROUND - 18 - h * 2 / 3, 8, C565(0x58, 0xb8, 0x68)); }
    if (g >= 100) {                                                             // ripe
      gfx->fillCircle(CX - 14, FP_GROUND - 22 - h, 9, UI_BAR_BAD);
      gfx->fillCircle(CX + 14, FP_GROUND - 26 - h, 9, UI_BAR_WARN);
      gfx->fillCircle(CX, FP_GROUND - 12 - h, 9, C565(0xa0, 0x60, 0xc8));
    } else {
      char b[24];
      snprintf(b, sizeof(b), T(S_GROWING_FMT), g);
      uiTextFit(UIF_SMALL, CX, 186, b, fpInk(), 1, 300);
    }
  }
  {                                                                            // butterflies
    uint32_t now = millis();
    for (int k = 0; k < 2; k++) {
      int bx = 120 + k * 200 + (int)(sinf(now * 0.0011f + k * 2) * 70), by = 150 + (int)(sinf(now * 0.0017f + k) * 30);
      int flap = (now / 120 + k) % 2 ? 7 : 3;
      uint16_t wc = k ? C565(0xff, 0xcb, 0x05) : C565(0xf0, 0x8a, 0xa4);
      gfx->fillTriangle(bx, by, bx - 9, by - flap, bx - 9, by + flap, wc);
      gfx->fillTriangle(bx, by, bx + 9, by - flap, bx + 9, by + flap, wc);
      gfx->drawFastVLine(bx, by - 4, 8, UI_INK);
    }
  }
  fpDrawPet(110, FP_GROUND, PMD_IDLE, 3);
  char sc[16];
  snprintf(sc, sizeof(sc), T(S_COUNT_FMT), (unsigned)pet.seedCount);
  drawMap(SPR_PLACE_SEED, 16, 330, 300, 2, false);
  uiText(UIF_SMALL, 366, 326, sc, fpInk(), 0);
}

void renderPlace() {
  if (renderPlaceExtra()) return;   // the school, brushing teeth
  uint32_t now = millis();
  StrId act = S_WALK;
  bool on = true;
  switch (placeScene) {
    case PLACE_PARK: parkScene(now); act = S_WALK; on = !placeAnimUntil; break;
    case PLACE_STORE: storeScene(); act = S_ENTER; break;
    case PLACE_CENTER: {
      centerScene();
      act = S_HEAL;
      if (!placeMsgUntil) {
        char b[24];
        if (pet.centerFreeToday()) snprintf(b, sizeof(b), "%s", T(S_FREE_TODAY));
        else snprintf(b, sizeof(b), "%u", (unsigned)CENTER_PRICE);
        uiTextFit(UIF_SMALL, PLACE_ACT_X + PLACE_BTN_W / 2, PLACE_BTN_Y - 8, b, UI_INK, 1, 200);
      }
      break;
    }
    case PLACE_GARDEN:
      gardenScene();
      act = pet.gardenReady() ? S_HARVEST : S_PLANT;
      on = pet.gardenReady() || (!pet.plantEpoch && pet.seedCount);
      if (!pet.gardenReady() && !pet.plantEpoch && !pet.seedCount) {   // no seed: buy one right here
        act = S_BUY;
        on = pet.coins >= SEED_PRICE;
        if (!placeMsgUntil) {
          char b[24];
          snprintf(b, sizeof(b), "%s %u", T(S_SEED), (unsigned)SEED_PRICE);
          uiTextFit(UIF_SMALL, PLACE_ACT_X + PLACE_BTN_W / 2, PLACE_BTN_Y - 8, b, fpInk(), 1, 200);
        }
      }
      break;
    default: placeScene = PLACE_NONE; return;
  }
  uint16_t ink = fpInk();
  StrId title = placeScene == PLACE_PARK ? S_PLACE_PARK : placeScene == PLACE_STORE ? S_SHOP
              : placeScene == PLACE_CENTER ? S_PLACE_CENTER : S_PLACE_GARDEN;
  uiTextFit(UIF_MID, CX, 52, T(title), placeScene == PLACE_STORE || placeScene == PLACE_CENTER ? UI_INK : ink, 1, 260);
  drawPlaceButtons(act, on);
  drawPlaceMsg();
  drawFpToast();
  gfx->flush();
}

void placeTap(int16_t x, int16_t y) {
  if (placeTapExtra(x, y)) return;
  bool inBtnRow = y >= PLACE_BTN_Y && y <= PLACE_BTN_Y + PLACE_BTN_H;
  if ((inBtnRow && x >= PLACE_BACK_X && x <= PLACE_BACK_X + PLACE_BTN_W) || y < 72) {
    sfxPlay(SFX_TAP);
    placeScene = PLACE_NONE;
    placeMsgUntil = 0;   // a message belongs to the place it was said in
    placeFriend = 0;
    placeAnimUntil = 0;
    return;
  }
  if (placeScene == PLACE_STORE && capsuleHit(x, y)) { spinCapsuleTap(); return; }
  if (!inBtnRow || x < PLACE_ACT_X || x > PLACE_ACT_X + PLACE_BTN_W) return;
  switch (placeScene) {
    case PLACE_PARK:
      if (placeAnimUntil) return;
      placeWalk = pet.parkWalk();
      if (placeWalk == PARK_TIRED) { sfxPlay(SFX_DENY); placeSay(T(S_TOO_TIRED)); return; }
      placeEgg = pet.findEasterEgg();
      sfxPlay(SFX_TAP);
      placeMsgUntil = 0; placeFriend = 0;
      placeAnimUntil = millis() + 1800;
      break;
    case PLACE_STORE:
      sfxPlay(SFX_TAP);
      shopOpen = true; shopCat = -1; catListPage = 0; shopPage = 0; shopConfirm = -1; mirrorItem = -1;   // the shop opens over the store
      break;
    case PLACE_CENTER: {
      if (placeFx == FX_HEAL) break;                 // already healing
      CenterResult r = pet.centerHeal();
      if (r == CENTER_NO_COINS) { sfxPlay(SFX_DENY); placeSay(T(S_NOT_ENOUGH)); }
      else {
        centerHpOnly = (r == CENTER_HP_ONLY); sfxPlay(SFX_HEAL); placeMsgUntil = 0; fxStart(FX_HEAL); }   // "Healed!" comes when the machine is done
      break;
    }
    case PLACE_GARDEN: {
      if (pet.gardenReady()) {
        int8_t f = pet.harvest();
        fxStart(FX_HARVEST);
        char b[48];
        snprintf(b, sizeof(b), T(S_GOT_FOOD_FMT), T(f >= FRUIT_FOOD_BASE ? fruitName((uint8_t)(f - FRUIT_FOOD_BASE)) : foodName((uint8_t)f)));
        sfxPlay(SFX_MEDAL);
        placeSay(b);
      } else if (!pet.plantEpoch) {
        if (!pet.seedCount && !pet.buySeed()) { sfxPlay(SFX_DENY); placeSay(T(S_NOT_ENOUGH)); }
        else if (pet.plantSeed()) { sfxPlay(SFX_TAP); fxStart(FX_PLANT); }
        else { sfxPlay(SFX_DENY); placeSay(T(S_NEED_SEED)); }
      }
      break;
    }
  }
}

// ---------- the seasonal gift and the weather ----------

void checkHolidayGift() {
  GiftKind g = pet.claimHolidayGift();
  if (g == GIFT_NONE) return;
  static const StrId MSG[5] = { S_GIFT_HALLOWEEN, S_GIFT_HALLOWEEN, S_GIFT_CHRISTMAS, S_GIFT_NEWYEAR, S_GIFT_VALENTINE };
  sfxPlay(SFX_MEDAL);
  fpShowToast(MSG[g], UI_BAR_OK);
}

// One weather a day, the same all day (from the date): mostly fair, sometimes
// rain, snow in the winter months. It is only the sky; the pet does not mind.
static uint8_t weatherToday() {   // 0 fair, 1 rain, 2 snow
  // the real weather when the Wi-Fi has fetched it; otherwise a made-up one, ~1 day in 5
  uint8_t real = weatherShown(millis());
  if (real != WX_NONE) return wxIsSnow(real) ? 2 : (real == WX_RAIN || real == WX_STORM) ? 1 : 0;
  // With Wi-Fi set up, no fresh data means a normal sky, never an invented rain
  // (it used to rain all day after every restart, or whenever a sync failed).
  if (wifiNetwork()[0]) return 0;
  uint32_t d = pet.lastSeenEpoch / 86400;
  if (!d) return 0;
  uint32_t h = d * 2654435761UL;
  uint8_t r = (uint8_t)((h >> 24) % 100);
  if (r >= 22) return 0;
  // a rainy day is a 1-2 hour spell somewhere between 08:00 and 18:00, not all day
  int hr = (int)((pet.lastSeenEpoch / 3600) % 24), start = 8 + (int)((h >> 8) % 10), len = 1 + (int)((h >> 16) % 2);
  if (hr < start || hr >= start + len) return 0;
  int y, m, dd;
  Pet::civilDate(d, y, m, dd);
  bool winter = (m == 12 || m <= 2);
  return winter ? 2 : 1;
}

void drawWeather() {
  if (weatherShown(millis()) != WX_NONE) return;      // the real weather draws itself, behind the creature
  uint8_t w = weatherToday();
  if (!w || pet.sceneryPick == SCENERY_ROOM || pet.sceneryPick == SCENERY_XMAS_HOME) return;   // indoors: no rain on the carpet
  uint32_t now = millis();
  for (int i = 0; i < 36; i++) {
    int x = (i * 53 + (int)(now / (w == 1 ? 3 : 25))) % 466;
    int y = 104 + (i * 97 + (int)(now / (w == 1 ? 2 : 12))) % 200;
    if (w == 1) gfx->drawLine(x, y, x - 3, y + 10, C565(0x9f, 0xc4, 0xe8));
    else gfx->fillCircle(x + (int)(sinf(now * 0.002f + i) * 4), y, 2, UI_WHITE);
  }
}

// ===========================================================================
// Phases 8 and 9: the capsule machine in the store, the school (homework time
// and the math quiz), brushing teeth, trophies, the parents' settings page and
// the little things it says. The rules live in Pet (spinCapsule, studyDone,
// quizDone, teethDone, checkTrophies, parentBlock); extras_test drives them.
// ===========================================================================

#define CAPM_X 44                 // the capsule machine, left of the store counter
#define CAPM_Y 176
#define CAPM_W 72
#define CAPM_H 150
#define SCH_BTN_W 104
#define SCH_BTN_X(i) (CX - 162 + (i) * 110)   // three buttons: STUDY, MATH, BACK
#define STUDY_TEETH_MS 120000UL   // two minutes, as the dentist says

// ---------- the capsule machine ----------

uint32_t capShakeUntil = 0;

void drawCapsuleMachine() {
  uint32_t now = millis();
  int sx = (timeOn(now, capShakeUntil)) ? (int)(sinf(now * 0.08f) * 3) : 0;
  int x = CAPM_X + sx, y = CAPM_Y;
  // the dome full of capsules
  gfx->fillCircle(x + CAPM_W / 2, y + 36, 34, C565(0xe8, 0xf4, 0xff));
  static const uint16_t BALL[5] = { C565(0xe8, 0x50, 0x3a), C565(0x4f, 0x93, 0xc4), C565(0xff, 0xcb, 0x05), C565(0x58, 0xb8, 0x68), C565(0xc0, 0x70, 0xe0) };
  for (int k = 0; k < 7; k++)
    gfx->fillCircle(x + 16 + (k * 13) % 42, y + 30 + (k * 7) % 26, 8, BALL[k % 5]);
  gfx->drawCircle(x + CAPM_W / 2, y + 36, 34, UI_INK);
  // the body, the coin slot and the chute
  gfx->fillRoundRect(x, y + 64, CAPM_W, CAPM_H - 64, 10, C565(0xe0, 0x40, 0x40));
  gfx->drawRoundRect(x, y + 64, CAPM_W, CAPM_H - 64, 10, UI_INK);
  gfx->fillCircle(x + CAPM_W / 2, y + 92, 12, UI_WHITE);
  gfx->drawCircle(x + CAPM_W / 2, y + 92, 12, UI_INK);
  gfx->fillRect(x + CAPM_W / 2 - 10, y + 90, 20, 4, UI_INK);
  gfx->fillRoundRect(x + 14, y + 114, CAPM_W - 28, 22, 6, C565(0x40, 0x20, 0x20));
  char p[8];
  snprintf(p, sizeof(p), "%u", (unsigned)CAPSULE_PRICE);
  drawMap(SPR_ICON_COIN, 16, x + 8, y + CAPM_H + 4, 1, false);
  uiText(UIF_SMALL, x + 28, y + CAPM_H + 18, p, UI_INK, 0);
}

bool capsuleHit(int16_t x, int16_t y) {
  return x >= CAPM_X - 6 && x <= CAPM_X + CAPM_W + 6 && y >= CAPM_Y && y <= CAPM_Y + CAPM_H + 24;
}

void spinCapsuleTap() {
  CapsuleResult r = pet.spinCapsule();
  char b[48];
  switch (r) {
    case CAP_NO_COINS: sfxPlay(SFX_DENY); placeSay(T(S_NOT_ENOUGH)); return;
    case CAP_LIMIT:    sfxPlay(SFX_DENY); placeSay(T(S_CAP_LIMIT)); return;
    case CAP_HAT:   snprintf(b, sizeof(b), T(S_CAP_GOT_FMT), T(hatName((uint8_t)pet.capWhat))); break;
    case CAP_DECOR: snprintf(b, sizeof(b), T(S_CAP_GOT_FMT), T(decorName((uint8_t)pet.capWhat))); break;
    case CAP_FOOD:  snprintf(b, sizeof(b), T(S_CAP_GOT_FMT), T(foodName((uint8_t)pet.capWhat))); break;
    case CAP_SOAP:  snprintf(b, sizeof(b), "%s", T(S_CAP_SOAP)); break;
    case CAP_SEED:  snprintf(b, sizeof(b), "%s", T(S_CAP_SEED)); break;
    default:        snprintf(b, sizeof(b), T(S_CAP_COINS_FMT), (unsigned)pet.capWhat); break;
  }
  capShakeUntil = millis() + 600;
  sfxPlay((r == CAP_HAT || r == CAP_DECOR) ? SFX_LEVEL : SFX_MEDAL);
  placeSay(b);
}

// ---------- the school: homework time and the math quiz ----------

enum : uint8_t { SCH_ROOM = 0, SCH_PICK, SCH_STUDY, SCH_QUIZ, SCH_QUIZ_END };
uint8_t schoolMode = SCH_ROOM;
uint32_t studyEnd = 0;            // millis the homework session ends, 0 = none
uint8_t studyMin = 0;
static const uint8_t STUDY_CHOICES[3] = { 10, 20, 30 };

// the quiz: QUIZ_QUESTIONS questions, three answers each, harder as it goes
uint8_t quizQ = 0, quizRight = 0, quizCorrect = 0;
int16_t quizA = 0, quizB = 0, quizAns[3] = { 0 };
char quizOp = '+';
int8_t quizPicked = -1;
uint32_t quizFlashUntil = 0;
uint8_t quizCoins = 0;

static void quizNewQuestion() {
  int a, b, ans;
  if (quizQ < 3) { a = 1 + random(9); b = 1 + random(10 - a); quizOp = '+'; ans = a + b; }
  else if (quizQ < 6) {
    if (random(2)) { a = 2 + random(14); b = 1 + random(20 - a); quizOp = '+'; ans = a + b; }
    else { a = 5 + random(15); b = 1 + random(a); quizOp = '-'; ans = a - b; }
  } else if (quizQ < 8) {
    if (random(2)) { a = 10 + random(30); b = 5 + random(20); quizOp = '+'; ans = a + b; }
    else { a = 20 + random(30); b = 5 + random(a - 10); quizOp = '-'; ans = a - b; }
  } else { a = 2 + random(9); b = 2 + random(9); quizOp = 'x'; ans = a * b; }
  quizA = a; quizB = b;
  quizRight = (uint8_t)random(3);
  for (int i = 0; i < 3; i++) {
    if (i == quizRight) { quizAns[i] = ans; continue; }
    int w;
    bool clash;
    do {                                                   // a near miss, never a repeat
      int d = 1 + random(quizOp == 'x' ? 6 : 3);
      w = random(2) ? ans + d : ans - d;
      if (w < 0) w = ans + d + 1;
      clash = (w == ans);
      for (int j = 0; j < i; j++) if (j != quizRight && quizAns[j] == w) clash = true;
      if (i > quizRight) for (int j = quizRight + 1; j < i; j++) if (quizAns[j] == w) clash = true;
    } while (clash);
    quizAns[i] = w;
  }
  quizPicked = -1;
  quizFlashUntil = 0;
}

static void quizStart() {
  quizQ = 0; quizCorrect = 0; quizCoins = 0;
  schoolMode = SCH_QUIZ;
  sfxPlay(SFX_PLAY);
  quizNewQuestion();
}

void finishStudy() {
  if (!studyEnd) return;
  studyEnd = 0;
  uint8_t c = pet.studyDone(studyMin);
  char b[48];
  if (c) snprintf(b, sizeof(b), T(S_STUDY_DONE_FMT), (unsigned)c);
  else snprintf(b, sizeof(b), "%s", T(S_STUDY_DONE));
  sfxPlay(SFX_LEVEL);
  placeScene = PLACE_SCHOOL;
  schoolMode = SCH_ROOM;
  placeSay(b);
}

void studyTick() { if (studyEnd && timeUp(millis(), studyEnd)) finishStudy(); }

// entering the school: back to the room, unless homework is still running
void schoolReset() { if (!studyEnd) schoolMode = SCH_ROOM; }

static void drawChalkboard(const char *text) {
  gfx->fillRoundRect(98, 108, 270, 112, 8, C565(0x7e, 0x55, 0x30));
  gfx->fillRect(108, 118, 250, 92, C565(0x2e, 0x5a, 0x40));
  if (text) uiTextFit(UIF_BIG, CX, 178, text, UI_WHITE, 1, 236);
}

static void drawSchoolButton(int i, StrId label, uint16_t fill, uint16_t ink) {
  int x = SCH_BTN_X(i);
  gfx->fillRoundRect(x, PLACE_BTN_Y, SCH_BTN_W, PLACE_BTN_H, 12, fill);
  gfx->drawRoundRect(x, PLACE_BTN_Y, SCH_BTN_W, PLACE_BTN_H, 12, UI_INK);
  uiTextFit(UIF_SMALL, x + SCH_BTN_W / 2, uiMidY(UIF_SMALL, PLACE_BTN_Y, PLACE_BTN_H), T(label), ink, 1, SCH_BTN_W - 10);
}

static int schoolButtonHit(int16_t x, int16_t y) {
  if (y < PLACE_BTN_Y || y > PLACE_BTN_Y + PLACE_BTN_H) return -1;
  for (int i = 0; i < 3; i++) if (x >= SCH_BTN_X(i) && x <= SCH_BTN_X(i) + SCH_BTN_W) return i;
  return -1;
}

// the three answers / the three durations: big tiles over the floor
#define SCH_TILE_Y 250
#define SCH_TILE_H 60
static int schoolTileHit(int16_t x, int16_t y) {
  if (y < SCH_TILE_Y || y > SCH_TILE_Y + SCH_TILE_H) return -1;
  return schoolButtonHit(x, PLACE_BTN_Y);
}
static void drawSchoolTile(int i, const char *label, uint16_t fill) {
  int x = SCH_BTN_X(i);
  gfx->fillRoundRect(x, SCH_TILE_Y, SCH_BTN_W, SCH_TILE_H, 14, fill);
  gfx->drawRoundRect(x, SCH_TILE_Y, SCH_BTN_W, SCH_TILE_H, 14, UI_INK);
  uiTextFit(UIF_MID, x + SCH_BTN_W / 2, uiMidY(UIF_MID, SCH_TILE_Y, SCH_TILE_H), label, UI_INK, 1, SCH_BTN_W - 12);
}

static void renderSchool() {
  uint32_t now = millis();
  drawIndoor(C565(0xd8, 0xe8, 0xc8), C565(0xc8, 0x9a, 0x60));
  char b[32];
  switch (schoolMode) {
    case SCH_ROOM:
      {
        static const char SUM[] = "1 + 2 = 3";                // written out a stroke at a time
        char part[12];
        uint32_t n = (now / 350) % 14;
        strncpy(part, SUM, sizeof(part) - 1);
        part[n < 9 ? n : 9] = 0;
        drawChalkboard(part);
        int kx = 400, ky = 96;                                  // the classroom clock
        gfx->fillCircle(kx, ky, 18, UI_WHITE);
        gfx->drawCircle(kx, ky, 18, UI_INK);
        float a = now * 0.0006f;
        gfx->drawLine(kx, ky, kx + (int)(sinf(a) * 14), ky - (int)(cosf(a) * 14), UI_INK);
        gfx->drawLine(kx, ky, kx + (int)(sinf(a / 12) * 9), ky - (int)(cosf(a / 12) * 9), UI_INK);
      }
      fpDrawPet(CX, FP_GROUND, PMD_IDLE, 3);
      drawSchoolButton(0, S_STUDY, UI_BAR_OK, UI_WHITE);
      drawSchoolButton(1, S_QUIZ, UI_BAR_WARN, UI_INK);
      drawSchoolButton(2, S_LEAVE, UI_WHITE, UI_INK);
      if (pet.quizHi) {
        snprintf(b, sizeof(b), T(S_REC_FMT), (unsigned)pet.quizHi);
        uiTextFit(UIF_TINY, SCH_BTN_X(1) + SCH_BTN_W / 2, PLACE_BTN_Y - 8, b, UI_INK, 1, 120);
      }
      break;
    case SCH_PICK:
      drawChalkboard(nullptr);
      uiTextFit(UIF_MID, CX, 172, T(S_STUDY_PICK), UI_WHITE, 1, 236);
      for (int i = 0; i < 3; i++) {
        snprintf(b, sizeof(b), T(S_MIN_FMT), (unsigned)STUDY_CHOICES[i]);
        drawSchoolTile(i, b, UI_BG_DAY);
      }
      drawSchoolButton(2, S_LEAVE, UI_WHITE, UI_INK);
      break;
    case SCH_STUDY: {
      uint32_t left = timeOn(now, studyEnd) ? (studyEnd - now + 999) / 1000 : 0;
      snprintf(b, sizeof(b), "%02u:%02u", (unsigned)(left / 60), (unsigned)(left % 60));
      drawChalkboard(b);
      uiTextFit(UIF_SMALL, CX, 240, T(S_STUDYING), UI_INK, 1, 300);
      fpDrawPet(CX - 40, FP_GROUND, PMD_IDLE, 3);
      // its book, open on the desk
      gfx->fillRoundRect(CX + 30, FP_GROUND - 40, 70, 40, 4, C565(0x4f, 0x93, 0xc4));
      gfx->fillRect(CX + 34, FP_GROUND - 36, 30, 32, UI_WHITE);
      gfx->fillRect(CX + 66, FP_GROUND - 36, 30, 32, UI_WHITE);
      for (int k = 0; k < 4; k++) {
        gfx->drawFastHLine(CX + 38, FP_GROUND - 30 + k * 7, 22, UI_TRACK_TEXT);
        gfx->drawFastHLine(CX + 70, FP_GROUND - 30 + k * 7, 22, UI_TRACK_TEXT);
      }
      int total = studyMin * 60, done = total - (int)left;
      gfx->fillRoundRect(110, 256, 246, 12, 5, UI_TRACK_TEXT);
      if (total > 0 && done > 0) gfx->fillRoundRect(112, 258, 242 * done / total, 8, 4, UI_BAR_OK);
      drawSchoolButton(2, S_STOP, UI_WHITE, UI_INK);
      if (!left) finishStudy();
      break;
    }
    case SCH_QUIZ: {
      snprintf(b, sizeof(b), "%d %c %d = ?", quizA, quizOp, quizB);
      drawChalkboard(b);
      char n[12];
      snprintf(n, sizeof(n), "%u/%u", (unsigned)(quizQ + 1), (unsigned)QUIZ_QUESTIONS);
      uiText(UIF_SMALL, CX, 100, n, UI_INK, 1);
      for (int i = 0; i < 3; i++) {
        snprintf(b, sizeof(b), "%d", quizAns[i]);
        uint16_t fill = UI_BG_DAY;
        if (quizPicked >= 0 && i == quizRight) fill = UI_BAR_OK;
        else if (quizPicked == i) fill = UI_BAR_BAD;
        drawSchoolTile(i, b, fill);
      }
      fpDrawPet(CX, FP_GROUND, PMD_IDLE, 2);
      drawSchoolButton(2, S_LEAVE, UI_WHITE, UI_INK);
      if (quizPicked >= 0 && timeUp(now, quizFlashUntil)) {       // on to the next one
        quizQ++;
        if (quizQ >= QUIZ_QUESTIONS) {
          quizCoins = pet.quizDone(quizCorrect);
          schoolMode = SCH_QUIZ_END;
          sfxPlay(quizCorrect >= 7 ? SFX_VICTORY : SFX_MEDAL);
        } else quizNewQuestion();
      }
      break;
    }
    default: {                                             // SCH_QUIZ_END
      snprintf(b, sizeof(b), T(S_QUIZ_RESULT_FMT), (unsigned)quizCorrect);
      drawChalkboard(b);
      if (quizCoins) {
        snprintf(b, sizeof(b), "+%u", (unsigned)quizCoins);
        drawMap(SPR_ICON_COIN, 16, CX - 44, 236, 2, false);
        uiText(UIF_MID, CX - 6, 262, b, UI_INK, 0);
      }
      fpDrawPet(CX, FP_GROUND, PMD_IDLE, 3);
      drawSchoolButton(1, S_QUIZ, UI_BAR_WARN, UI_INK);
      drawSchoolButton(2, S_LEAVE, UI_WHITE, UI_INK);
      break;
    }
  }
  if (schoolMode == SCH_ROOM) uiTextFit(UIF_MID, CX, 52, T(S_PLACE_SCHOOL), UI_INK, 1, 260);
}

static void schoolTap(int16_t x, int16_t y) {
  int btn = schoolButtonHit(x, y);
  if (btn == 2 || y < 72) {                               // BACK / STOP: out one level
    sfxPlay(SFX_TAP);
    if (schoolMode == SCH_ROOM) placeScene = PLACE_NONE;
    else { studyEnd = 0; schoolMode = SCH_ROOM; }
    return;
  }
  switch (schoolMode) {
    case SCH_ROOM:
      if (btn == 0) { sfxPlay(SFX_TAP); schoolMode = SCH_PICK; placeMsgUntil = 0; }
      else if (btn == 1) {
        if (pet.isEgg() || pet.sleeping) { sfxPlay(SFX_DENY); return; }
        if (parentBlocksPlay()) return;
        placeMsgUntil = 0;
        quizStart();
      }
      break;
    case SCH_PICK: {
      int t = schoolTileHit(x, y);
      if (t < 0) return;
      sfxPlay(SFX_TAP);
      studyMin = STUDY_CHOICES[t];
      studyEnd = millis() + (uint32_t)studyMin * 60000UL;
      schoolMode = SCH_STUDY;
      break;
    }
    case SCH_QUIZ: {
      int t = schoolTileHit(x, y);
      if (t < 0 || quizPicked >= 0) return;
      quizPicked = (int8_t)t;
      if (t == quizRight) { quizCorrect++; sfxPlay(SFX_PLAY); quizFlashUntil = millis() + 500; }
      else { sfxPlay(SFX_DENY); quizFlashUntil = millis() + 1200; }   // long enough to see the right one
      break;
    }
    case SCH_QUIZ_END:
      if (btn == 1) { if (!parentBlocksPlay()) quizStart(); }
      break;
  }
}

// ---------- brushing teeth ----------

uint32_t teethEnd = 0;            // millis the brushing ends; 0 = done / not started
uint32_t teethTapAt = 0;

bool teethAllowed() {
  if (pet.isEgg() || pet.sleeping) { sfxPlay(SFX_DENY); return false; }
  if (!pet.teethLeftToday()) { sfxPlay(SFX_DENY); fpShowToast(S_TEETH_ENOUGH, UI_BAR_WARN); return false; }
  return true;
}

void startTeeth() {
  placeScene = PLACE_TEETH;
  teethEnd = millis() + STUDY_TEETH_MS;
  teethTapAt = 0;
  placeMsgUntil = 0;
  sfxPlay(SFX_TAP);
}

static void renderTeeth() {
  uint32_t now = millis();
  // a tiled bathroom
  drawIndoor(C565(0xd8, 0xf0, 0xf8), C565(0xe8, 0xe8, 0xf0));
  for (int y = 96; y < FP_GROUND; y += 28) gfx->drawFastHLine(0, y, 466, C565(0xb8, 0xd8, 0xe8));
  for (int x = 14; x < 466; x += 28) gfx->drawFastVLine(x, 96, FP_GROUND - 96, C565(0xb8, 0xd8, 0xe8));
  gfx->fillRoundRect(CX - 60, 104, 120, 60, 10, C565(0xc8, 0xe0, 0xf0));   // the mirror
  gfx->drawRoundRect(CX - 60, 104, 120, 60, 10, UI_INK);
  fpDrawPet(CX, FP_GROUND, PMD_IDLE, 4);
  bool brushing = teethEnd && timeOn(now, teethEnd);
  if (brushing) {
    // the toothbrush scrubs side to side, faster after a tap
    float sp = (now - teethTapAt < 600) ? 0.03f : 0.012f;
    int bx = CX + 36 + (int)(sinf(now * sp) * 12), by = FP_GROUND - 32;
    gfx->fillRoundRect(bx, by, 64, 10, 4, C565(0x4f, 0x93, 0xc4));
    gfx->fillRect(bx - 14, by - 8, 16, 12, UI_WHITE);
    gfx->drawRect(bx - 14, by - 8, 16, 12, UI_INK);
    for (int k = 0; k < 6; k++)                                          // foam
      gfx->fillCircle(bx - 18 + (int)(sinf(now * 0.004f + k) * 12), by - 14 - (k * 7) % 22, 4 + k % 3, UI_WHITE);
    uint32_t left = (teethEnd - now + 999) / 1000;
    char b[8];
    snprintf(b, sizeof(b), "%u:%02u", (unsigned)(left / 60), (unsigned)(left % 60));
    uiText(UIF_BIG, CX, 150, b, UI_INK, 1);
    int done = (int)(STUDY_TEETH_MS / 1000 - left);
    gfx->fillRoundRect(110, 176, 246, 12, 5, UI_TRACK_TEXT);
    if (done > 0) gfx->fillRoundRect(112, 178, 242 * done / (int)(STUDY_TEETH_MS / 1000), 8, 4, UI_BAR_OK);
    uiTextFit(UIF_SMALL, CX, 210, T(S_TEETH_TAP), UI_INK, 1, 300);
  } else if (teethEnd) {                                                 // just finished
    teethEnd = 0;
    if (pet.teethDone()) { sfxPlay(SFX_MEDAL); pet.shineUntil = now + SHINE_MS; }
    placeSay(T(S_TEETH_DONE));
  }
  uiTextFit(UIF_MID, CX, 52, T(S_TEETH), UI_INK, 1, 260);
  int x = PLACE_BACK_X - 64;
  gfx->fillRoundRect(x, PLACE_BTN_Y, PLACE_BTN_W, PLACE_BTN_H, 12, UI_WHITE);
  gfx->drawRoundRect(x, PLACE_BTN_Y, PLACE_BTN_W, PLACE_BTN_H, 12, UI_INK);
  uiTextFit(UIF_SMALL, x + PLACE_BTN_W / 2, uiMidY(UIF_SMALL, PLACE_BTN_Y, PLACE_BTN_H), T(S_LEAVE), UI_INK, 1, PLACE_BTN_W - 10);
}

static void teethTap(int16_t x, int16_t y) {
  int bx = PLACE_BACK_X - 64;
  if (y < 72 || (y >= PLACE_BTN_Y && y <= PLACE_BTN_Y + PLACE_BTN_H && x >= bx && x <= bx + PLACE_BTN_W)) {
    sfxPlay(SFX_TAP);
    teethEnd = 0;                                          // stopped early: no reward
    placeScene = PLACE_NONE;
    return;
  }
  if (teethEnd) { teethTapAt = millis(); sfxPlay(SFX_PLAY); }
}

// the scenes added after the garden: one entry point for each of render / tap
bool renderPlaceExtra() {
  if (renderPlaceTown()) return true;     // beach, library, music, contest, jobs
  if (renderPlaceFamily()) return true;   // the lake, adventures, the kitchen
  if (placeScene == PLACE_SCHOOL) renderSchool();
  else if (placeScene == PLACE_TEETH) renderTeeth();
  else return false;
  drawPlaceMsg();
  drawFpToast();
  gfx->flush();
  return true;
}

bool placeTapExtra(int16_t x, int16_t y) {
  if (placeTapTown(x, y)) return true;
  if (placeTapFamily(x, y)) return true;
  if (placeScene == PLACE_SCHOOL) { schoolTap(x, y); return true; }
  if (placeScene == PLACE_TEETH) { teethTap(x, y); return true; }
  return false;
}

// ---------- parent limits ----------

// the games' gate: the parents' bedtime and daily limit, before sickness
bool parentBlocksPlay() {
  ParentBlock b = pet.parentBlock();
  if (b == PB_NONE) return false;
  sfxPlay(SFX_DENY);
  fpShowToast(b == PB_BEDTIME ? S_BLOCK_BED : S_BLOCK_LIMIT, UI_BAR_BAD);
  return true;
}

#define PAR_ROW_X 83
#define PAR_ROW_W 300
#define PAR_ROW_H 52
#define PAR_ROW_Y(i) (130 + (i) * 60)

void renderParentPage() {
  settingsTitle(T(S_SET_PARENT));
  char v[16];
  for (int i = 0; i < 3; i++) {
    int y = PAR_ROW_Y(i);
    gfx->fillRoundRect(PAR_ROW_X, y, PAR_ROW_W, PAR_ROW_H, 14, UI_WHITE);
    gfx->drawRoundRect(PAR_ROW_X, y, PAR_ROW_W, PAR_ROW_H, 14, UI_INK);
    if (i == 2) {                      // the evening doze: 21:00, 22:00, 23:00 or 00:00
      uiTextFit(UIF_SMALL, PAR_ROW_X + 16, y + 22, T(S_DOZE_AT), UI_INK, 0, 190);
      snprintf(v, sizeof(v), "%02u:00", (unsigned)pet.dozeStart);
      uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 16, y + 38, v, UI_BAR_OK, 2);
      continue;
    }
    uiTextFit(UIF_SMALL, PAR_ROW_X + 16, y + 22, T(i == 0 ? S_PARENT_BED : S_PARENT_GAMES), UI_INK, 0, 190);
    uint8_t val = i == 0 ? pet.parentBed : pet.parentGames;
    if (!val) snprintf(v, sizeof(v), "%s", T(S_OFF_LBL));
    else if (i == 0) snprintf(v, sizeof(v), "%u:00", (unsigned)val);
    else snprintf(v, sizeof(v), "%u", (unsigned)val);
    uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 16, y + 38, v, val ? UI_BAR_OK : UI_TRACK_TEXT, 2);
    if (i == 1 && pet.parentGames) {
      char t[16];
      snprintf(t, sizeof(t), "%u/%u", (unsigned)pet.gamesToday, (unsigned)pet.parentGames);
      uiText(UIF_TINY, PAR_ROW_X + 16, y + 42, t, UI_TRACK_TEXT, 0);
    }
  }
}

void parentPageTap(int16_t x, int16_t y) {
  if (x < PAR_ROW_X || x > PAR_ROW_X + PAR_ROW_W) return;
  for (int i = 0; i < 3; i++) {
    int ry = PAR_ROW_Y(i);
    if (y < ry || y > ry + PAR_ROW_H) continue;
    sfxPlay(SFX_TAP);
    if (i == 0) pet.parentBed = !pet.parentBed ? PARENT_BED_MIN : pet.parentBed >= PARENT_BED_MAX ? 0 : pet.parentBed + 1;
    else if (i == 1) pet.parentGames = pet.parentGames >= 30 ? 0 : pet.parentGames + 10;
    else pet.dozeStart = pet.dozeStart == 21 ? 22 : pet.dozeStart == 22 ? 23 : pet.dozeStart == 23 ? 0 : 21;
    pet.saveParentLimits();
    return;
  }
}

// The Care page: how fast the needs move, and the screen-off power saver. Same rows
// as the Parent page; tapping a row cycles it.
static const char *carePaceName() {
  return T(pet.carePace == 1 ? S_PACE_RELAXED : pet.carePace == 2 ? S_PACE_SLOW : S_PACE_NORMAL);
}

static const char *saverModeName() { return T(gSaverMode == BSM_OFF ? S_OFF_LBL : gSaverMode == BSM_ALWAYS ? S_BS_ALWAYS : S_BS_AUTO); }

// Five rows on the Care page: they are tighter than the Parent page's so the battery lines still fit.
#define CARE_ROWS 5
#define CARE_ROW_H 38
#define CARE_ROW_Y(i) (112 + (i) * 42)

static const char *screenTimeoutName(char *buf, size_t n) {
  const uint32_t ms = screenTimeoutBaseMs(gScreenTimeout);
  if (!ms) return T(S_NEVER);
  if (ms >= 60000UL) snprintf(buf, n, "%u min", (unsigned)(ms / 60000UL));
  else snprintf(buf, n, "%u s", (unsigned)(ms / 1000UL));
  return buf;
}

// Settings > Regions: a switch per region, two columns. Eggs, trips and visitors only come
// from the regions that are on (pet.cpp, regionAvailable). A region without its pack is shown dim.
#define RGN_ROW_Y(i) (104 + (i) * 46)
#define RGN_ROW_H 40
#define RGN_COL_W 146
static void regionCell(uint8_t r, int16_t *x, int16_t *y) {
  const uint8_t i = r < REGION_ALL ? r : 0;
  *x = PAR_ROW_X + (i % 2) * (RGN_COL_W + 8);
  *y = RGN_ROW_Y(i / 2);
}
void renderRegionsPage() {
  settingsTitle(T(S_REGIONS_TITLE));
  for (uint8_t r = 0; r < REGION_ALL; r++) {
    int16_t x, y;
    regionCell(r, &x, &y);
    const bool on = !(gRegionOff & (1u << r)), pack = regionHasPack(r);
    gfx->fillRoundRect(x, y, RGN_COL_W, RGN_ROW_H, 14, on ? (pack ? UI_BAR_OK : UI_TRACK_TEXT) : UI_WHITE);
    gfx->drawRoundRect(x, y, RGN_COL_W, RGN_ROW_H, 14, UI_INK);
    uiTextFit(UIF_SMALL, x + RGN_COL_W / 2, y + 27, REGIONS[r].name, on ? UI_INK : UI_TRACK_TEXT, 1, RGN_COL_W - 16);
  }
  uiTextFit(UIF_TINY, CX, RGN_ROW_Y((REGION_ALL + 1) / 2) + 14, T(S_REGIONS_HINT), UI_TRACK_TEXT, 1, 300);
}
void regionsPageTap(int16_t x, int16_t y) {
  for (uint8_t r = 0; r < REGION_ALL; r++) {
    int16_t cx, cy;
    regionCell(r, &cx, &cy);
    if (x < cx || x > cx + RGN_COL_W || y < cy || y > cy + RGN_ROW_H) continue;
    setRegionOn(r, (gRegionOff & (1u << r)) != 0);
    sfxPlay(SFX_TAP);
    return;
  }
}

static_assert(RGN_ROW_Y((REGION_ALL + 1) / 2) + 14 <= 320, "the region switches must stay above the page dots");

#define MODE_ROW_Y 108
#define MODE_ROW_H 60
#define EVO_ROW_Y 278
#define EVO_ROW_H 34
// 0 = Classic (a Pokemon never changes by itself), 1..3 = One a day with that many days each
static uint8_t modeChoice() { return pet.daily() ? pet.dailyCycle : 0; }
static const char *modeChoiceName(char *b, size_t n, uint8_t c) {
  if (c == 0) return T(S_NEVER);
  if (c == 1) return T(S_MODE_DAY1);
  snprintf(b, n, T(S_MODE_DAYS_FMT), (int)c);
  return b;
}
void renderModePage() {
  settingsTitle(T(S_MODE_TITLE));
  const uint8_t c = modeChoice();
  char nb[24];
  gfx->fillRoundRect(PAR_ROW_X, MODE_ROW_Y, PAR_ROW_W, MODE_ROW_H, 16, UI_WHITE);
  gfx->drawRoundRect(PAR_ROW_X, MODE_ROW_Y, PAR_ROW_W, MODE_ROW_H, 16, UI_INK);
  uiTextFit(UIF_SMALL, PAR_ROW_X + 16, MODE_ROW_Y + 38, T(S_MODE_EVERY), UI_INK, 0, 150);
  uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 16, MODE_ROW_Y + 40, modeChoiceName(nb, sizeof(nb), c), c ? UI_BAR_OK : UI_TRACK_TEXT, 2);
  if (c == 0) {
    uiTextFit(UIF_SMALL, CX, 216, T(S_MODE_CLASSIC_DESC), UI_INK, 1, 320);
    uiTextFit(UIF_TINY, CX, 244, T(S_MODE_CLASSIC_DESC2), UI_TRACK_TEXT, 1, 320);
  } else {
    char hb[64];
    if (c == 1) snprintf(hb, sizeof(hb), "%s", T(S_MODE_HINT));
    else snprintf(hb, sizeof(hb), T(S_MODE_HINT_FMT), (int)c);
    uiTextFit(UIF_SMALL, CX, 216, hb, UI_INK, 1, 320);
    uiTextFit(UIF_TINY, CX, 244, T(S_MODE_EGG), UI_TRACK_TEXT, 1, 320);
    if (c == 1) uiText(UIF_TINY, CX, 268, "8:00  -  14:00  -  20:00", UI_TRACK_TEXT, 1);
    else uiTextFit(UIF_TINY, CX, 268, T(c == 2 ? S_MODE_EVOS_TWO : S_MODE_EVOS_LONG), UI_TRACK_TEXT, 1, 320);
  }
  gfx->fillRoundRect(PAR_ROW_X, EVO_ROW_Y, PAR_ROW_W, EVO_ROW_H, 14, UI_WHITE);   // evolution: by itself or asking first
  gfx->drawRoundRect(PAR_ROW_X, EVO_ROW_Y, PAR_ROW_W, EVO_ROW_H, 14, UI_INK);
  uiTextFit(UIF_SMALL, PAR_ROW_X + 16, EVO_ROW_Y + 24, T(S_EVO_MODE), UI_INK, 0, 140);
  uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 16, EVO_ROW_Y + 26, T(pet.evoAsk ? S_EVO_ASKME : S_EVO_AUTO), pet.evoAsk ? UI_BAR_OK : UI_TRACK_TEXT, 2);
}

void modePageTap(int16_t x, int16_t y) {
  if (x >= PAR_ROW_X && x <= PAR_ROW_X + PAR_ROW_W && y >= EVO_ROW_Y && y <= EVO_ROW_Y + EVO_ROW_H) {
    pet.evoAsk = pet.evoAsk ? 0 : 1;
    pet.saveNow();
    evoAskAt = 0;                       // switching it on asks at once if something is ready
    sfxPlay(SFX_TAP);
    return;
  }
  if (x < PAR_ROW_X || x > PAR_ROW_X + PAR_ROW_W || y < MODE_ROW_Y || y > MODE_ROW_Y + MODE_ROW_H) return;
  const uint8_t next = (uint8_t)((modeChoice() + 1) % (DAILY_CYCLE_MAX + 1));
  if (next == 0) pet.setGameMode(0);
  else { if (!pet.daily()) pet.setGameMode(1); pet.setDailyCycle(next); }
  sfxPlay(SFX_TAP);
}

// Settings > Walking: how far the road to the gym and the tall grass are, and the
// week between new badges. Same rows as the Care page; tapping a row cycles it.
#define WALK_ROWS 3
static const char *stepPresetName(uint8_t p) {
  return T(p == STEPS_HALF ? S_PRESET_HALF : p == STEPS_QUARTER ? S_PRESET_QUARTER : p == STEPS_NONE ? S_PRESET_NONE : S_PACE_NORMAL);
}
void renderWalkPage() {
  settingsTitle(T(S_WALK_TITLE));
  for (int i = 0; i < WALK_ROWS; i++) {
    int y = CARE_ROW_Y(i);
    gfx->fillRoundRect(PAR_ROW_X, y, PAR_ROW_W, CARE_ROW_H, 14, UI_WHITE);
    gfx->drawRoundRect(PAR_ROW_X, y, PAR_ROW_W, CARE_ROW_H, 14, UI_INK);
    const int ly = y + 26, vy = y + 28;
    if (i == 1) {
      uiTextFit(UIF_SMALL, PAR_ROW_X + 16, ly, T(S_WALK_WEEK), UI_INK, 0, 170);
      uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 16, vy, T(pet.gymWeekOn ? S_SND_ON : S_SND_OFF), pet.gymWeekOn ? UI_TRACK_TEXT : UI_BAR_OK, 2);
    } else {
      const uint8_t pr = i == 0 ? pet.gymPreset : pet.grassPreset;
      uiTextFit(UIF_SMALL, PAR_ROW_X + 16, ly, T(i == 0 ? S_WALK_GYM : S_PLACE_GRASS), UI_INK, 0, 170);
      uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 16, vy, stepPresetName(pr), pr ? UI_BAR_OK : UI_TRACK_TEXT, 2);
    }
  }
  char b[64];                                        // what the settings come to, in steps
  const int8_t gi = pet.gymChallengeIdx();
  if (gi >= 0) {
    snprintf(b, sizeof(b), T(S_WALK_GYM_FMT), (unsigned)pet.gymStepsNeed((uint8_t)gi));
    uiTextFit(UIF_TINY, CX, CARE_ROW_Y(WALK_ROWS) + 14, b, UI_TRACK_TEXT, 1, 300);
  }
  if (pet.wildUnlimited()) snprintf(b, sizeof(b), "%s", T(S_WALK_GRASS_FREE));
  else snprintf(b, sizeof(b), T(S_WALK_GRASS_FMT), (unsigned)pet.wildStepsPer());
  uiTextFit(UIF_TINY, CX, CARE_ROW_Y(WALK_ROWS) + 36, b, UI_TRACK_TEXT, 1, 300);
  snprintf(b, sizeof(b), T(S_WALK_FINDS_FMT), (unsigned)pet.findsTodayCount(), (unsigned)FINDS_PER_DAY);
  uiTextFit(UIF_TINY, CX, CARE_ROW_Y(WALK_ROWS) + 58, b, UI_TRACK_TEXT, 1, 300);
}
static_assert(CARE_ROW_Y(WALK_ROWS) + 58 <= 320, "the walking hints must stay above the page dots");

void walkPageTap(int16_t x, int16_t y) {
  if (x < PAR_ROW_X || x > PAR_ROW_X + PAR_ROW_W) return;
  for (int i = 0; i < WALK_ROWS; i++) {
    int ry = CARE_ROW_Y(i);
    if (y < ry || y > ry + CARE_ROW_H) continue;
    sfxPlay(SFX_TAP);
    if (i == 0) pet.setGymPreset((uint8_t)((pet.gymPreset + 1) % STEP_PRESETS));
    else if (i == 1) pet.setGymWeek(!pet.gymWeekOn);
    else pet.setGrassPreset((uint8_t)((pet.grassPreset + 1) % STEP_PRESETS));
    return;
  }
}

// The desk page: which way up the picture is (for a stand that needs the cable elsewhere), and desk mode. On (the default) a pet that is plugged in and left alone stays in view by day,
// dimmed and without the buttons, instead of the standby clock; games and care then count as steps.
void renderDeskPage() {
  settingsTitle(T(S_DESK_TITLE));
  for (int i = 0; i < 2; i++) {
    const int y = PAR_ROW_Y(i);
    gfx->fillRoundRect(PAR_ROW_X, y, PAR_ROW_W, PAR_ROW_H, 14, UI_WHITE);
    gfx->drawRoundRect(PAR_ROW_X, y, PAR_ROW_W, PAR_ROW_H, 14, UI_INK);
    uiTextFit(UIF_SMALL, PAR_ROW_X + 16, y + 34, T(i ? S_DESK_MODE : S_DESK_TURN), UI_INK, 0, 180);
    if (i) { uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 16, y + 36, T(gDesk ? S_SND_ON : S_SND_OFF), gDesk ? UI_BAR_OK : UI_TRACK_TEXT, 2); continue; }
    char v[8]; snprintf(v, sizeof(v), "%d", turnValid(gTurn, GLASS_W, GLASS_H) * 90);
    const uint16_t c = gTurn ? UI_BAR_OK : UI_TRACK_TEXT;
    uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 26, y + 36, v, c, 2);
    gfx->drawCircle(PAR_ROW_X + PAR_ROW_W - 20, y + 22, 3, c);   // the degree sign, which the font lacks
    gfx->drawCircle(PAR_ROW_X + PAR_ROW_W - 20, y + 22, 4, c);
  }
  char h[64];
  if (gStandbyClock) snprintf(h, sizeof(h), "%s: %s", T(S_STBY_CLOCK), T(S_SND_ON));   // what shows when it is left alone: the clock...
  else snprintf(h, sizeof(h), "%s", T(S_DESK_HINT1));                                 // ...or the pet
  uiTextFit(UIF_TINY, CX, 276, h, UI_INK, 1, 310);
  uiTextFit(UIF_TINY, CX, 298, T(S_DESK_HINT2), UI_INK, 1, 310);
}

void deskPageTap(int16_t x, int16_t y) {
  if (x < PAR_ROW_X || x > PAR_ROW_X + PAR_ROW_W) return;
  if (y >= PAR_ROW_Y(0) && y <= PAR_ROW_Y(0) + PAR_ROW_H) {
    gTurn = turnNext(gTurn, GLASS_W, GLASS_H);
  } else if (y >= PAR_ROW_Y(1) && y <= PAR_ROW_Y(1) + PAR_ROW_H) {
    gDesk = !gDesk;
    pet.deskMode = gDesk;
  } else return;
  saveScreenOffSaver();
  sfxPlay(SFX_TAP);
}

#if defined(TP_BOARD_206) || defined(TP_LAYOUT_206)
// The charge current page: one row that steps 100 ... 500 mA, and the warning that goes with it.
void renderChargePage() {
  settingsTitle(T(S_CHG_TITLE));
  const int y = PAR_ROW_Y(0);
  gfx->fillRoundRect(PAR_ROW_X, y, PAR_ROW_W, PAR_ROW_H, 14, UI_WHITE);
  gfx->drawRoundRect(PAR_ROW_X, y, PAR_ROW_W, PAR_ROW_H, 14, UI_INK);
  char v[24];
  const int ma = batChargeMa();
  if (ma > 0) snprintf(v, sizeof(v), "%d mA", ma); else snprintf(v, sizeof(v), "?");
  uiTextFit(UIF_SMALL, PAR_ROW_X + 16, y + 34, T(S_CHG_NOW), UI_INK, 0, 140);
  uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 16, y + 36, v, gChargeSet ? UI_BAR_OK : UI_TRACK_TEXT, 2);
  if (!gChargeSet) uiTextFit(UIF_TINY, CX, y + PAR_ROW_H + 18, T(S_CHG_DEFAULT), UI_TRACK_TEXT, 1, 280);
  uiTextFit(UIF_SMALL, CX, 250, T(S_CHG_WARN), UI_BAR_WARN, 1, 300);
  uiTextFit(UIF_TINY, CX, 280, T(S_CHG_HOT), UI_TRACK_TEXT, 1, 300);
}

void chargePageTap(int16_t x, int16_t y) {
  if (x < PAR_ROW_X || x > PAR_ROW_X + PAR_ROW_W || y < PAR_ROW_Y(0) || y > PAR_ROW_Y(0) + PAR_ROW_H) return;
  const int next = chargeNextMa(batChargeMa());
  if (!batSetChargeMa(next)) { sfxPlay(SFX_DENY); return; }
  gChargeSet = (uint8_t)(next / CHARGE_STEP_MA);
  saveScreenOffSaver();
  sfxPlay(SFX_TAP);
}
#endif

// The class page. Class mode keeps the sound off, and the settings and every
// "let go" button locked behind the four digits the teacher chose.
#define CLS_KEY_W 80
#define CLS_KEY_H 46
#define CLS_KEY_X(c) (CX - 128 + (c) * 88)
#define CLS_KEY_Y(r) (136 + (r) * 52)
static const char CLS_KEYS[13] = "123456789<0 ";

void classSet(uint16_t code) {
  gClassCode = code;
  gClassMode = code != 0;
  classPad = 0; classTyped[0] = 0;
  releaseConfirm = false; confirmUntil = 0;
  Preferences bp;
  if (bp.begin("tamapoke", false)) { bp.putUShort("cls", code); bp.end(); }
}

void renderClassPage() {
  if (classPad) {
    settingsTitle(T(classPad == 1 ? S_CLASS_NEW : S_CLASS_ASK));
    for (int i = 0, n = strlen(classTyped); i < 4; i++) {          // the digits: shown while choosing, hidden after
      const int x = CX - 54 + i * 36;
      if (i < n && classPad == 1) { const char d[2] = { classTyped[i], 0 }; uiText(UIF_BIG, x, 114, d, UI_INK, 1); }
      else if (i < n) gfx->fillCircle(x, 104, 7, UI_INK);
      gfx->fillRect(x - 12, 120, 24, 3, i < n ? UI_INK : UI_TRACK_TEXT);
    }
    for (int k = 0; k < 11; k++) {
      const int x = CLS_KEY_X(k % 3), y = CLS_KEY_Y(k / 3);
      gfx->fillRoundRect(x, y, CLS_KEY_W, CLS_KEY_H, 12, UI_WHITE);
      gfx->drawRoundRect(x, y, CLS_KEY_W, CLS_KEY_H, 12, UI_INK);
      const char d[2] = { CLS_KEYS[k], 0 };
      uiText(UIF_BIG, x + CLS_KEY_W / 2, uiMidY(UIF_BIG, y, CLS_KEY_H), d, UI_INK, 1);
    }
    return;
  }
  settingsTitle(T(S_CLASS_TITLE));
  const int y = PAR_ROW_Y(0);
  gfx->fillRoundRect(PAR_ROW_X, y, PAR_ROW_W, PAR_ROW_H, 14, UI_WHITE);
  gfx->drawRoundRect(PAR_ROW_X, y, PAR_ROW_W, PAR_ROW_H, 14, UI_INK);
  gfx->drawRoundRect(PAR_ROW_X + 19, y + 12, 14, 18, 7, UI_INK);    // a padlock
  gfx->drawRoundRect(PAR_ROW_X + 20, y + 13, 12, 16, 6, UI_INK);
  gfx->fillRoundRect(PAR_ROW_X + 15, y + 22, 22, 17, 4, gClassMode ? UI_BAR_OK : UI_TRACK_TEXT);
  uiTextFit(UIF_SMALL, PAR_ROW_X + 48, y + 34, T(S_CLASS_TITLE), UI_INK, 0, 150);
  uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 16, y + 36, T(gClassMode ? S_SND_ON : S_SND_OFF), gClassMode ? UI_BAR_OK : UI_TRACK_TEXT, 2);
  uiTextFit(UIF_SMALL, CX, 216, T(S_CLASS_H1), UI_INK, 1, 330);
  uiTextFit(UIF_SMALL, CX, 244, T(S_CLASS_H2), UI_INK, 1, 330);
  uiTextFit(UIF_TINY, CX, 276, T(S_CLASS_FORGOT), UI_TRACK_TEXT, 1, 320);
}

void classPadOk() {                                                // the OK button under the keypad
  if (strlen(classTyped) < 4) { classPad = 0; classTyped[0] = 0; return; }   // nothing chosen: back to the page
  const uint16_t code = (uint16_t)(atoi(classTyped) + 1);
  if (classPad == 1) classSet(code);
  else if (code == gClassCode) { classSet(0); sfxPlay(SFX_TAP); }
  else { classTyped[0] = 0; fpShowToast(S_CLASS_LOCKED, UI_BAR_BAD); }
}

void classPageTap(int16_t x, int16_t y) {
  if (!classPad) {
    if (x < PAR_ROW_X || x > PAR_ROW_X + PAR_ROW_W || y < PAR_ROW_Y(0) || y > PAR_ROW_Y(0) + PAR_ROW_H) return;
    classPad = gClassMode ? 2 : 1; classTyped[0] = 0;
    sfxPlay(SFX_TAP);
    return;
  }
  for (int k = 0; k < 11; k++) {
    const int kx = CLS_KEY_X(k % 3), ky = CLS_KEY_Y(k / 3);
    if (x < kx || x > kx + CLS_KEY_W || y < ky || y > ky + CLS_KEY_H) continue;
    const size_t n = strlen(classTyped);
    if (CLS_KEYS[k] == '<') { if (n) classTyped[n - 1] = 0; }
    else if (n < 4) { classTyped[n] = CLS_KEYS[k]; classTyped[n + 1] = 0; }
    sfxPlay(SFX_TAP);
    return;
  }
}

void renderCarePage() {
  settingsTitle(T(S_CARE_TITLE));
  for (int i = 0; i < CARE_ROWS; i++) {
    int y = CARE_ROW_Y(i);
    gfx->fillRoundRect(PAR_ROW_X, y, PAR_ROW_W, CARE_ROW_H, 14, UI_WHITE);
    gfx->drawRoundRect(PAR_ROW_X, y, PAR_ROW_W, CARE_ROW_H, 14, UI_INK);
    const int ly = y + 26, vy = y + 28;
    if (i == 0) {
      uiTextFit(UIF_SMALL, PAR_ROW_X + 16, ly, T(S_CARE_PACE), UI_INK, 0, 160);
      uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 16, vy, carePaceName(), pet.carePace ? UI_BAR_OK : UI_TRACK_TEXT, 2);
    } else if (i == 1) {
      uiTextFit(UIF_SMALL, PAR_ROW_X + 16, ly, T(S_SAVER), UI_INK, 0, 160);
      uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 16, vy, T(gScreenOffSaver ? S_SND_ON : S_SND_OFF), gScreenOffSaver ? UI_BAR_OK : UI_TRACK_TEXT, 2);
    } else if (i == 2) {
      uiTextFit(UIF_SMALL, PAR_ROW_X + 16, ly, T(S_BSAVER), UI_INK, 0, 160);
      uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 16, vy, saverModeName(), gSaverMode == BSM_OFF ? UI_TRACK_TEXT : UI_BAR_OK, 2);
    } else if (i == 3) {
      char tb[16];
      uiTextFit(UIF_SMALL, PAR_ROW_X + 16, ly, T(S_SCR_TIMEOUT), UI_INK, 0, 160);
      uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 16, vy, screenTimeoutName(tb, sizeof(tb)), gScreenTimeout ? UI_BAR_OK : UI_TRACK_TEXT, 2);
    } else {
      uiTextFit(UIF_SMALL, PAR_ROW_X + 16, ly, T(S_STBY_CLOCK), UI_INK, 0, 160);
      uiText(UIF_MID, PAR_ROW_X + PAR_ROW_W - 16, vy, T(gStandbyClock ? S_SND_ON : S_SND_OFF), gStandbyClock ? UI_BAR_OK : UI_TRACK_TEXT, 2);
    }
  }
  {                                                  // the battery: charge, voltage and the saver level
    int pc = batPercent(), mv = batSmoothMv();
    char b[64];
    const char *lvn = T(gPowerLevel == PL_CRITICAL ? S_PL_CRIT : gPowerLevel == PL_LOW ? S_PL_LOW : S_PL_NORMAL);
    if (mv > 0) snprintf(b, sizeof(b), T(S_BS_INFO_FMT), pc < 0 ? 0 : pc, mv / 1000, (mv % 1000) / 10, lvn);
    else snprintf(b, sizeof(b), "%d%%  %s", pc < 0 ? 0 : pc, lvn);      // no voltage reading while charging
    PowerRate r[PST_COUNT]; powerRates(gPowerLog, r);
    int h = usbPresent() ? -1 : powerHoursLeft(r, pc);
    if (h >= 0) { size_t n = strlen(b); snprintf(b + n, sizeof(b) - n, "  ~%dh", h); }
    uiTextFit(UIF_SMALL, CX, 98, b, gPowerLevel == PL_NORMAL ? UI_INK : UI_BAR_WARN, 1, 280);
  }
}

void carePageTap(int16_t x, int16_t y) {
  if (x < PAR_ROW_X || x > PAR_ROW_X + PAR_ROW_W) return;
  for (int i = 0; i < CARE_ROWS; i++) {
    int ry = CARE_ROW_Y(i);
    if (y < ry || y > ry + CARE_ROW_H) continue;
    sfxPlay(SFX_TAP);
    if (i == 2) {
      gSaverMode = (uint8_t)((gSaverMode + 1) % 3);
      gPowerLevel = powerLevel(batPercent(), usbPresent(), gSaverMode, PL_NORMAL);
      saveScreenOffSaver();
    } else if (i == 0) {
      pet.carePace = (uint8_t)((pet.carePace + 1) % 3);
      pet.saveParentLimits();
    } else if (i == 3) {
      gScreenTimeout = (uint8_t)((gScreenTimeout + 1) % STO_COUNT);
      saveScreenOffSaver();
    } else if (i == 4) {
      gStandbyClock = gStandbyClock ? 0 : 1;
      saveScreenOffSaver();
    } else {
      gScreenOffSaver = gScreenOffSaver ? 0 : 1;
      saveScreenOffSaver();
    }
    return;
  }
}

// ---------- trophies (from the purse) ----------

// trophyOpen / trophyPage are declared with the other menus
#define TRO_PER_PAGE 4
#define TRO_PAGES ((TRO_COUNT + TRO_PER_PAGE - 1) / TRO_PER_PAGE)

static StrId trophyName(uint8_t t) {
  static const StrId T_[TRO_COUNT] = {
    S_TRO_MEALS, S_TRO_GAMES, S_TRO_BATHS, S_TRO_WALKS, S_TRO_HARVEST, S_TRO_COINS, S_TRO_HATS,
    S_TRO_DECOR, S_TRO_STREAK, S_TRO_LEVEL, S_TRO_STUDY, S_TRO_TEETH, S_TRO_PERFECT, S_TRO_CAPSULE,
    S_TRO_FISH, S_TRO_ROUTE, S_TRO_GOLD, S_TRO_PRIZES, S_TRO_STADIUM
  };
  return T_[t % TRO_COUNT];
}

// a little gold cup, drawn: filled when won, an outline when not
static void drawCup(int x, int y, bool won) {
  uint16_t gold = C565(0xff, 0xcb, 0x05), c = won ? gold : UI_TRACK_TEXT;
  gfx->fillRoundRect(x + 4, y, 20, 16, 6, c);
  gfx->drawCircle(x + 3, y + 6, 4, c);
  gfx->drawCircle(x + 25, y + 6, 4, c);
  gfx->fillRect(x + 12, y + 16, 4, 6, c);
  gfx->fillRoundRect(x + 6, y + 22, 16, 5, 2, c);
  if (won) gfx->fillCircle(x + 14, y + 7, 3, UI_WHITE);
}

void renderTrophies() {
  drawPanelBase();
  uint8_t won = 0;
  for (uint8_t t = 0; t < TRO_COUNT; t++) won += pet.hasTrophy(t);
  char ttl[32];
  snprintf(ttl, sizeof(ttl), "%s %u/%u", T(S_TROPHIES), (unsigned)won, (unsigned)TRO_COUNT);
  uiTextFit(UIF_MID, CX, PANEL_Y + 34, ttl, UI_INK, 1, PANEL_W - 80);
  for (int i = 0; i < TRO_PER_PAGE; i++) {
    int t = trophyPage * TRO_PER_PAGE + i;
    if (t >= TRO_COUNT) break;
    int y = SHOP_ROW_Y(i);
    bool has = pet.hasTrophy(t);
    gfx->fillRoundRect(PANEL_X + 14, y, PANEL_W - 28, SHOP_ROW_H, 12, has ? lerp565(UI_BAR_OK, UI_WHITE, 5, 8) : UI_BG_DAY);
    gfx->drawRoundRect(PANEL_X + 14, y, PANEL_W - 28, SHOP_ROW_H, 12, UI_INK);
    drawCup(PANEL_X + 24, y + 10, has);
    uiTextFit(UIF_SMALL, PANEL_X + 66, uiMidY(UIF_SMALL, y, SHOP_ROW_H), T(trophyName(t)), UI_INK, 0, 170);
    uint32_t cur, goal;
    pet.trophyProgress(t, cur, goal);
    char p[16];
    snprintf(p, sizeof(p), "%lu/%lu", (unsigned long)cur, (unsigned long)goal);
    uiTextFit(UIF_TINY, PANEL_X + PANEL_W - 26, uiMidY(UIF_TINY, y, SHOP_ROW_H), p, has ? UI_BAR_OK : UI_INK, 2, 80);
  }
  drawPageNav(trophyPage, TRO_PAGES);
  gfx->flush();
}

void trophyTap(int16_t x, int16_t y) {
  int a = pageNavHit(x, y, TRO_PAGES);
  if (a) { trophyPage = (uint8_t)((trophyPage + TRO_PAGES + a) % TRO_PAGES); sfxPlay(SFX_TAP); return; }
  if (!inPanel(x, y)) { trophyOpen = false; return; }
}

// a trophy reached anywhere is announced on the main screen
void checkTrophyToast() {
  if (pet.checkTrophies() < 0) return;
  photoPending = true;
  sfxPlay(SFX_VICTORY);
  fpShowToast(S_TROPHY_NEW, UI_BAR_OK);
}

// ---------- what it says ----------

uint32_t talkUntil = 0, talkNextAt = 30000;
StrId talkMsg = S_TALK_HAPPY;

static StrId wishTalk() {
  static const StrId W[WISH_KINDS] = { S_TALK_HAPPY, S_WISH_FOOD_FMT, S_WISH_PLAY, S_WISH_PARK, S_WISH_BATH, S_WISH_FISH, S_WISH_PET };
  return W[pet.wishKind % WISH_KINDS];
}

static uint32_t talkRnd(uint32_t n) { return n ? (uint32_t)random(n) : 0; }

// What it says: the pet and the clock into a TalkCtx, the choice in talk.cpp.
static StrId pickTalk() {
  if (!pet.isSick() && pet.hasWish()) return wishTalk();   // a wish is said first
  TalkCtx c;
  c.sick = pet.isSick();
  c.lonely = pet.isLonely();
  c.hungry = pet.fullness < 30;
  c.dirty = pet.hygiene < 30 || pet.poops >= 2;
  c.sleepy = pet.energy < 25;
  c.bored = pet.isBored();
  uint8_t real = weatherShown(millis());
  if (real != WX_NONE) { c.wx = real; c.hasTemp = true; c.tempC = weatherLast().tempC; }
  else { uint8_t w = weatherToday(); c.wx = w == 1 ? WX_RAIN : w == 2 ? WX_SNOW : 0; }
  c.hour = (uint8_t)((pet.lastSeenEpoch / 3600) % 24);
  c.garden = pet.gardenReady();
  c.mail = pet.hasMail();
  c.quest = pet.questStepReady();
  c.nursery = pet.nurseryReady();
  c.arcade = true;
  c.study = c.hour >= 15 && c.hour < 20;
  c.job = pet.jobDoneToday() && !pet.atWork();
  c.birthday = pet.birthdayMonths() > 0;
  c.event = pet.eventToday();
  c.bondHigh = pet.bond >= 80;
  c.evolve = false;   // it grows by itself now, there is nothing to ask for
  c.joy = pet.joy;
  return talkPick(c, talkRnd);
}

void drawTalk() {
  if (pet.isEgg() || pet.sleeping || pet.ceremony || bathUntil || sweepUntil || uiCurrentScreen() != SCR_MAIN) { talkUntil = 0; return; }
  uint32_t now = millis();
  if (!talkUntil && timeUp(now, talkNextAt)) {
    talkMsg = pickTalk();
    talkUntil = now + 4000;
  }
  if (!talkUntil) return;
  if (timeUp(now, talkUntil)) { talkUntil = 0; talkNextAt = now + 45000 + random(30000); return; }
  // a speech bubble over the creature, with its tail pointing down at it
  char wb[48];
  const char *m = T(talkMsg);
  if (talkMsg == S_WISH_FOOD_FMT) { snprintf(wb, sizeof(wb), T(S_WISH_FOOD_FMT), T(foodName(pet.wishArg))); m = wb; }
  int w = uiTextWidth(UIF_SMALL, m) + 32;
  if (w > 300) w = 300;
  int x = CX - w / 2, y = 148;
  gfx->fillRoundRect(x, y, w, 40, 16, UI_WHITE);
  gfx->drawRoundRect(x, y, w, 40, 16, UI_INK);
  gfx->fillTriangle(CX + 20, y + 39, CX + 36, y + 39, CX + 22, y + 52, UI_WHITE);
  gfx->drawLine(CX + 20, y + 40, CX + 22, y + 52, UI_INK);
  gfx->drawLine(CX + 36, y + 40, CX + 22, y + 52, UI_INK);
  uiTextFit(UIF_SMALL, CX, uiMidY(UIF_SMALL, y, 40), m, UI_INK, 1, w - 20);
}

// ===========================================================================
// Phases 10 and 11: the lake (fishing), step adventures, the kitchen; chores,
// the piggy bank, the diary and the alarm clock. The map and the purse became
// grids of tiles to make room. The rules live in Pet (fishCatch, advClaim,
// cook, doChore, piggy*, diary*, alarmDue); family_test drives them.
// ===========================================================================

// ---------- tile grids: the map and the purse ----------

#define TILE_W 148
#define TILE_H 52
#define TILE_X(c) ((c) ? CX + 4 : CX - 152)
#define MAP_TILE_Y(r) (PANEL_Y + 52 + (r) * 58)
#define HUB_TILE_Y(r) (PANEL_Y + 74 + (r) * 58)
#define MAP_TILES 8
#define HUB_TILES 8

static void drawTile(int x, int y, const char *const *icon, StrId label, uint16_t fill) {
  gfx->fillRoundRect(x, y, TILE_W, TILE_H, 12, fill);
  gfx->drawRoundRect(x, y, TILE_W, TILE_H, 12, UI_INK);
  if (icon) drawMap(icon, 16, x + 8, y + (TILE_H - 32) / 2, 2, false);
  uiTextFit(UIF_SMALL, x + (icon ? 44 : 10), uiMidY(UIF_SMALL, y, TILE_H), T(label), UI_INK, 0, TILE_W - (icon ? 50 : 20));
}

static int tileHit(int16_t x, int16_t y, int n, bool hub) {
  for (int i = 0; i < n; i++) {
    int tx = TILE_X(i % 2), ty = hub ? HUB_TILE_Y(i / 2) : MAP_TILE_Y(i / 2);
    if (x >= tx && x <= tx + TILE_W && y >= ty && y <= ty + TILE_H) return i;
  }
  return -1;
}

#define MAP_PAGES 3
// the Stadium's tile: a podium with a star
static const char *const SPR_PLACE_STADIUM[16] = {
  "................",
  "................",
  ".......f........",
  "......fff.......",
  ".....fffff......",
  "......fff.......",
  "......f.f.......",
  "................",
  ".....kkkkk......",
  ".....kfffk......",
  ".....kfffk......",
  "kkkkkkfffkkkkk..",
  "kbbbkkfffkooook.",
  "kbbbkkfffkooook.",
  "kbbbkkfffkooook.",
  "kkkkkkkkkkkkkk..",
};
// the Mine's tile: a gem in a rock
static const char *const SPR_PLACE_MINE[16] = {
  "................",
  "................",
  ".......bb.......",
  "......bwBb......",
  ".....bwBBBb.....",
  "......bBBb......",
  ".......bb.......",
  "....kkkkkkkk....",
  "...kllllllllk...",
  "..kllllklllllk..",
  "..kllllllklllk..",
  ".kllklllllllllk.",
  ".klllllllklllkk.",
  ".kkkkkkkkkkkkkk.",
  "................",
  "................",
};
static const uint8_t MAP_PLACE[MAP_PAGES][MAP_TILES] = {
  { PLACE_PARK, PLACE_STORE, PLACE_CENTER, PLACE_GARDEN, PLACE_SCHOOL, PLACE_LAKE, PLACE_ADVENTURE, PLACE_KITCHEN },
  { PLACE_BEACH, PLACE_LIBRARY, PLACE_MUSIC, PLACE_CONTEST, PLACE_ARCADE, PLACE_JOBS, PLACE_NURSERY, PLACE_GRASS },
  { PLACE_TRIP, PLACE_STADIUM, PLACE_MINE, PLACE_NONE, PLACE_NONE, PLACE_NONE, PLACE_NONE, PLACE_NONE },
};

void renderMapGrid() {
  drawMenuTitle(S_MAP_TITLE);
  static const char *const *const ICON[MAP_PAGES][MAP_TILES] = {
    { SPR_PLACE_TREE, SPR_ICON_COIN, SPR_PLACE_CROSS, SPR_PLACE_SPROUT, SPR_ICON_MISSION, SPR_PLACE_FISH, SPR_PLACE_FLAG, SPR_PLACE_POT },
    { SPR_DEC_DUCK, SPR_ICON_DIARY, SPR_CARE_NOTE, SPR_ACC_MEDAL, SPR_CAT_ARCADE, SPR_FURN_CLOCK, SPR_PLACE_NURSERY, SPR_PLACE_GRASS },
    { SPR_PLACE_TRIP, SPR_PLACE_STADIUM, SPR_PLACE_MINE },
  };
  static const StrId NAME[MAP_PAGES][MAP_TILES] = {
    { S_PLACE_PARK, S_SHOP, S_CENTER_SHORT, S_PLACE_GARDEN, S_PLACE_SCHOOL, S_PLACE_LAKE, S_PLACE_ADVENTURE, S_PLACE_KITCHEN },
    { S_PLACE_BEACH, S_PLACE_LIBRARY, S_PLACE_MUSIC, S_PLACE_CONTEST, S_PLACE_ARCADE, S_PLACE_JOBS, S_PLACE_NURSERY, S_PLACE_GRASS },
    { S_PLACE_TRIP, S_PLACE_STADIUM, S_PLACE_MINE },
  };
  uint16_t lit = lerp565(UI_BAR_OK, UI_WHITE, 4, 8);
  uint8_t pg = mapPage % MAP_PAGES;
  for (int i = 0; i < MAP_TILES; i++) {
    if (MAP_PLACE[pg][i] == PLACE_NONE) continue;
    bool hot = (pg == 0 && ((i == 3 && pet.gardenReady()) || (i == 6 && pet.advReady()))) || (pg == 1 && i == 6 && pet.nurseryReady());
    if (MAP_PLACE[pg][i] == PLACE_GRASS) hot = pet.wildAvailable();
    if (MAP_PLACE[pg][i] == PLACE_TRIP) hot = pet.tripsLeft() > 0 && !pet.tripBlocked() && !Pet::tripTooLate(pet.lastSeenEpoch);
    drawTile(TILE_X(i % 2), MAP_TILE_Y(i / 2), ICON[pg][i], NAME[pg][i], hot ? lit : UI_BG_DAY);
    if ((MAP_PLACE[pg][i] == PLACE_GRASS || MAP_PLACE[pg][i] == PLACE_TRIP) && hot &&
        !(MAP_PLACE[pg][i] == PLACE_GRASS && pet.wildUnlimited())) {   // how many are waiting (no count when it is always open)
      int bx = TILE_X(i % 2) + TILE_W - 8, by = MAP_TILE_Y(i / 2) + 8;
      gfx->fillCircle(bx, by, 10, UI_BAR_BAD);
      char n[4];
      snprintf(n, sizeof(n), "%u", (unsigned)(MAP_PLACE[pg][i] == PLACE_TRIP ? pet.tripsLeft() : pet.wildCount()));
      uiText(UIF_TINY, bx, by + 5, n, UI_WHITE, 1);
    }
  }
  drawPageNav(pg, MAP_PAGES);
  gfx->flush();
}

// -1 outside the panel (close), -2 inside on nothing, else the PLACE_*
int mapGridHit(int16_t x, int16_t y) {
  int nav = pageNavHit(x, y, MAP_PAGES);
  if (nav) { mapPage = (uint8_t)((mapPage + MAP_PAGES + nav) % MAP_PAGES); sfxPlay(SFX_TAP); return -2; }
  if (!inPanel(x, y)) return -1;
  int i = tileHit(x, y, MAP_TILES, false);
  if (i < 0 || MAP_PLACE[mapPage % MAP_PAGES][i] == PLACE_NONE) return -2;
  return MAP_PLACE[mapPage % MAP_PAGES][i];
}

// the purse: SHOP, BAG, CHORES, PIGGY BANK, TROPHIES, DIARY, HOW TO EARN
// choresOpen / piggyOpen / diaryOpen / diaryPage are declared with the other menus

void renderHubGrid() {
  drawPanelBase();
  drawMap(SPR_ICON_COIN, 16, CX - 84, PANEL_Y + 16, 3, false);
  char c[12];
  snprintf(c, sizeof(c), "%lu", (unsigned long)pet.coins);
  uiText(UIF_BIG, CX - 30, PANEL_Y + 54, c, UI_INK, 0);
  static const char *const *const ICON[HUB_TILES] = { SPR_ICON_COIN, SPR_DEC_GIFT, SPR_ICON_CHORES, SPR_ICON_PIGGY, nullptr, SPR_ICON_DIARY, nullptr, SPR_ICON_MISSION };
  static const StrId NAME[HUB_TILES] = { S_SHOP, S_BAG, S_CHORES, S_PIGGY, S_TROPHIES, S_DIARY, S_EARN_TITLE, S_MAIL };
  for (int i = 0; i < HUB_TILES; i++)
    drawTile(TILE_X(i % 2), HUB_TILE_Y(i / 2), ICON[i], NAME[i], i == 0 ? UI_BAR_WARN : (i == 7 && pet.hasMail()) ? lerp565(UI_BAR_OK, UI_WHITE, 4, 8) : UI_BG_DAY);
  if (pet.hasMail()) { int bx = TILE_X(1) + TILE_W - 10, by = HUB_TILE_Y(3) + 8; gfx->fillCircle(bx, by, 8, UI_BAR_BAD); uiText(UIF_TINY, bx, by + 5, "1", UI_WHITE, 1); }
  gfx->flush();
}

int hubGridHit(int16_t x, int16_t y) {
  if (!inPanel(x, y)) return -1;
  return tileHit(x, y, HUB_TILES, true);
}

// ---------- chores (for the parents to tick) ----------

static StrId choreName(uint8_t c) {
  static const StrId T_[CHORE_COUNT] = { S_CHORE_BED, S_CHORE_HOMEWORK, S_CHORE_TIDY, S_CHORE_HELP, S_CHORE_READ, S_CHORE_TEETH };
  return T_[c % CHORE_COUNT];
}

// Phase 37: six rows ran to the panel's edge and the round screen cut the last one.
#define CHORE_PER_PAGE 4
#define CHORE_PAGES ((CHORE_COUNT + CHORE_PER_PAGE - 1) / CHORE_PER_PAGE)
#define CHORE_ROW_Y(i) (PANEL_Y + 60 + (i) * 54)
#define CHORE_ROW_H 48
static_assert(CHORE_ROW_Y(CHORE_PER_PAGE - 1) + CHORE_ROW_H <= PANEL_Y + 300, "the chores must clear the page arrows and the round edge");

void renderChores() {
  drawPanelBase();
  uint8_t doneN = 0;
  for (int i = 0; i < CHORE_COUNT; i++) if (pet.choreDoneToday(i)) doneN++;
  char t[32];
  snprintf(t, sizeof(t), "%s %u/%u", T(S_CHORES), (unsigned)doneN, (unsigned)CHORE_COUNT);
  uiTextFit(UIF_MID, CX, PANEL_Y + 34, t, UI_INK, 1, PANEL_W - 80);
  if (chorePage >= CHORE_PAGES) chorePage = 0;
  for (int r = 0; r < CHORE_PER_PAGE; r++) {
    int i = chorePage * CHORE_PER_PAGE + r;
    if (i >= CHORE_COUNT) break;
    int y = CHORE_ROW_Y(r);
    bool done = pet.choreDoneToday(i);
    gfx->fillRoundRect(PANEL_X + 14, y, PANEL_W - 28, CHORE_ROW_H, 12, done ? lerp565(UI_BAR_OK, UI_WHITE, 5, 8) : UI_BG_DAY);
    gfx->drawRoundRect(PANEL_X + 14, y, PANEL_W - 28, CHORE_ROW_H, 12, UI_INK);
    int bx = PANEL_X + 26, by = y + 13;                    // the tick box
    gfx->fillRoundRect(bx, by, 22, 22, 5, UI_WHITE);
    gfx->drawRoundRect(bx, by, 22, 22, 5, UI_INK);
    if (done) { gfx->drawLine(bx + 4, by + 11, bx + 9, by + 17, UI_BAR_OK); gfx->drawLine(bx + 9, by + 17, bx + 18, by + 5, UI_BAR_OK);
                gfx->drawLine(bx + 4, by + 12, bx + 9, by + 18, UI_BAR_OK); gfx->drawLine(bx + 9, by + 18, bx + 18, by + 6, UI_BAR_OK); }
    uiTextFit(UIF_SMALL, PANEL_X + 60, uiMidY(UIF_SMALL, y, CHORE_ROW_H), T(choreName(i)), UI_INK, 0, 200);
    if (!done) {
      char p[6];
      snprintf(p, sizeof(p), "+%u", (unsigned)CHORE_COINS);
      uiText(UIF_TINY, PANEL_X + PANEL_W - 26, uiMidY(UIF_TINY, y, CHORE_ROW_H), p, UI_INK, 2);
    }
  }
  drawPageNav(chorePage, CHORE_PAGES);
  drawFpToast();
  gfx->flush();
}

void choresTap(int16_t x, int16_t y) {
  int nav = pageNavHit(x, y, CHORE_PAGES);
  if (nav) { chorePage = (uint8_t)((chorePage + CHORE_PAGES + nav) % CHORE_PAGES); sfxPlay(SFX_TAP); return; }
  if (!inPanel(x, y)) { choresOpen = false; return; }
  if (x < PANEL_X + 14 || x > PANEL_X + PANEL_W - 14) return;
  for (int r = 0; r < CHORE_PER_PAGE; r++) {
    int i = chorePage * CHORE_PER_PAGE + r;
    int ry = CHORE_ROW_Y(r);
    if (i >= CHORE_COUNT || y < ry || y > ry + CHORE_ROW_H) continue;
    if (pet.doChore(i)) { sfxPlay(SFX_MEDAL); fpShowToast(S_CHORE_THANKS, UI_BAR_OK); }
    else sfxPlay(SFX_DENY);
    return;
  }
}

// ---------- the piggy bank ----------

#define PIG_BTN_Y (PANEL_Y + 232)
#define PIG_BTN_H 46
#define PIG_BTN_W 94
#define PIG_BTN_X(i) (CX - 147 + (i) * 100)

void renderPiggy() {
  drawPanelBase();
  uiTextFit(UIF_MID, CX, PANEL_Y + 34, T(S_PIGGY), UI_INK, 1, PANEL_W - 80);
  drawMap(SPR_ICON_PIGGY, 16, CX - 120, PANEL_Y + 56, 4, false);
  char b[32];
  uiTextFit(UIF_SMALL, CX + 30, PANEL_Y + 82, T(S_PIGGY_SAVED), UI_TRACK_TEXT, 1, 150);
  snprintf(b, sizeof(b), "%lu", (unsigned long)pet.piggy);
  uiText(UIF_BIG, CX + 30, PANEL_Y + 120, b, UI_INK, 1);
  if (pet.piggy) {
    snprintf(b, sizeof(b), T(S_PIGGY_NEXT_FMT), (unsigned)pet.piggyNextInterest(), (unsigned)pet.piggyDaysLeft());
    uiTextFit(UIF_SMALL, CX, PANEL_Y + 162, b, UI_BAR_OK, 1, PANEL_W - 60);
  }
  uiTextFit(UIF_TINY, CX, PANEL_Y + 196, T(S_PIGGY_HINT), UI_TRACK_TEXT, 1, PANEL_W - 60);
  for (int i = 0; i < 3; i++) {
    int x = PIG_BTN_X(i);
    bool on = i == 2 ? pet.piggy > 0 : pet.coins >= (i == 0 ? 10u : 50u);
    gfx->fillRoundRect(x, PIG_BTN_Y, PIG_BTN_W, PIG_BTN_H, 12, on ? (i == 2 ? UI_BAR_WARN : UI_BAR_OK) : UI_TRACK_TEXT);
    gfx->drawRoundRect(x, PIG_BTN_Y, PIG_BTN_W, PIG_BTN_H, 12, UI_INK);
    if (i < 2) snprintf(b, sizeof(b), "+%u", i == 0 ? 10u : 50u);
    else snprintf(b, sizeof(b), "%s", T(S_TAKE_OUT));
    uiTextFit(UIF_SMALL, x + PIG_BTN_W / 2, uiMidY(UIF_SMALL, PIG_BTN_Y, PIG_BTN_H), b, i == 2 ? UI_INK : UI_WHITE, 1, PIG_BTN_W - 8);
  }
  drawCoinsLine(PANEL_Y + 296);
  gfx->flush();
}

void piggyTap(int16_t x, int16_t y) {
  if (!inPanel(x, y)) { piggyOpen = false; return; }
  if (y < PIG_BTN_Y || y > PIG_BTN_Y + PIG_BTN_H) return;
  for (int i = 0; i < 3; i++) {
    int bx = PIG_BTN_X(i);
    if (x < bx || x > bx + PIG_BTN_W) continue;
    bool ok = i == 2 ? pet.piggyWithdraw() > 0 : pet.piggyDeposit(i == 0 ? 10 : 50);
    sfxPlay(ok ? SFX_MEDAL : SFX_DENY);
    return;
  }
}

// ---------- the diary ----------

static uint8_t diaryPages() {
  uint8_t n = 0;
  for (int i = 0; i < DIARY_DAYS; i++) if (pet.diary[i].day) n = (uint8_t)(i + 1);
  return n ? n : 1;
}

void renderDiary() {
  pet.diaryRoll();
  drawPanelBase();
  uint8_t pages = diaryPages();
  if (diaryPage >= pages) diaryPage = 0;
  const DiaryDay &d = pet.diary[diaryPage];
  char b[48];
  if (diaryPage == 0) snprintf(b, sizeof(b), "%s", T(S_DIARY_TODAY));
  else if (diaryPage == 1) snprintf(b, sizeof(b), "%s", T(S_DIARY_YESTERDAY));
  else { int yy, mm, dd; Pet::civilDate(d.day, yy, mm, dd); snprintf(b, sizeof(b), "%02d/%02d", dd, mm); }
  for (int i = 0; i < 2; i++) {                            // phase 37: DIARY | ALBUM, nothing over the title
    gfx->fillRoundRect(MTAB_X(i), MTAB_Y, MTAB_W, MTAB_H, 12, i ? UI_BAR_WARN : UI_BAR_OK);
    gfx->drawRoundRect(MTAB_X(i), MTAB_Y, MTAB_W, MTAB_H, 12, UI_INK);
    if (!i) gfx->drawRoundRect(MTAB_X(i) + 1, MTAB_Y + 1, MTAB_W - 2, MTAB_H - 2, 11, UI_INK);
    uiTextFit(UIF_TINY, MTAB_X(i) + MTAB_W / 2, uiMidY(UIF_TINY, MTAB_Y, MTAB_H), T(i ? S_ALBUM : S_DIARY), UI_INK, 1, MTAB_W - 10);
  }
  uiTextFit(UIF_SMALL, CX, PANEL_Y + 70, b, UI_TRACK_TEXT, 1, PANEL_W - 80);
  int y = PANEL_Y + 96, lines = 0;
  auto line = [&](const char *t) { if (lines < 8) { uiTextFit(UIF_SMALL, PANEL_X + 30, y, t, UI_INK, 0, PANEL_W - 60); y += 26; lines++; } };
  struct { uint8_t v; StrId fmt; } rows[] = {
    { d.meals, S_D_MEALS_FMT }, { d.games, S_D_GAMES_FMT }, { d.baths, S_D_BATHS_FMT }, { d.walks, S_D_WALKS_FMT },
    { d.fish, S_D_FISH_FMT }, { d.study, S_D_STUDY_FMT }, { d.chores, S_D_CHORES_FMT },
  };
  for (auto &r : rows) if (r.v) { snprintf(b, sizeof(b), T(r.fmt), (unsigned)r.v); line(b); }
  if (d.flags & DF_COOKED) line(T(S_D_COOKED));
  if (d.flags & DF_ADVENTURE) line(T(S_D_ADVENTURE));
  if (d.flags & DF_TROPHY) line(T(S_D_TROPHY));
  if (d.flags & DF_RARE) line(T(S_D_RARE));
  uint16_t coins = pet.diaryCoins(diaryPage);
  if (coins) { snprintf(b, sizeof(b), T(S_D_COINS_FMT), (unsigned)coins); line(b); }
  if (!lines) line(T(S_D_EMPTY));
  if (diaryPage == 0 && !pet.isEgg()) {
    static const StrId PN[PERS_COUNT] = { S_PERS_PLAYFUL, S_PERS_LAZY, S_PERS_HUNGRY, S_PERS_SHY };
    snprintf(b, sizeof(b), T(S_PERSONALITY_FMT), T(PN[pet.personality()]));
    line(b);
  }
  drawPageNav(diaryPage, pages);
  gfx->flush();
}

void diaryTap(int16_t x, int16_t y) {
  uint8_t pages = diaryPages();
  int a = pageNavHit(x, y, pages);
  if (a) { diaryPage = (uint8_t)((diaryPage + pages + a) % pages); sfxPlay(SFX_TAP); return; }
  if (!inPanel(x, y)) { diaryOpen = false; return; }
  if (missionTabHit(x, y) == 1) { sfxPlay(SFX_TAP); albumOpen = true; albumIdx = 0; albumShown = 255; albumDlg = 0; return; }
}

// ---------- the lake: fishing ----------

enum : uint8_t { FISH_IDLE = 0, FISH_WAITING, FISH_BITING };
uint8_t fishPhase = FISH_IDLE;
uint32_t fishBiteAt = 0;
int16_t fishShow = 0;              // the Pokemon caught, shown with the message
#define FISH_BITE_WINDOW 800       // ms to react to a bite
#define DEX_MAGIKARP 129
#define DEX_GOLDEEN 118

static void fishSay(StrId s) { placeSay(T(s)); }

static void lakeScene(uint32_t now) {
  // sky, a far shore, the water and a little pier
  for (int y = 0; y < 200; y += 8) gfx->fillRect(0, y, 466, 8, lerp565(C565(0x9f, 0xd4, 0xf4), UI_WHITE, y, 400));
  gfx->fillRect(0, 200, 466, 20, C565(0x58, 0xb8, 0x68));
  for (int y = 220; y < 466; y += 6) gfx->fillRect(0, y, 466, 6, lerp565(C565(0x4f, 0x93, 0xc4), C565(0x2a, 0x52, 0x78), y - 220, 246));
  for (int k = 0; k < 8; k++)                                                    // ripples
    gfx->drawFastHLine(40 + (k * 61 + (int)(now / 40)) % 420, 250 + (k * 37) % 110, 24, C565(0x9f, 0xd4, 0xf4));
  gfx->fillRect(0, 300, 170, 18, C565(0xb0, 0x7a, 0x45));                        // the pier
  for (int x = 20; x < 170; x += 50) gfx->fillRect(x, 318, 8, 60, C565(0x7e, 0x55, 0x30));
  fpDrawPet(96, 300, PMD_IDLE, 3);
  // the rod and the line, and the float that dips on a bite
  int fx = 300, fy = 290;
  bool biting = fishPhase == FISH_BITING;
  if (fishPhase != FISH_IDLE) {
    int dip = biting ? 6 + (int)(sinf(now * 0.05f) * 4) : (int)(sinf(now * 0.004f) * 2);
    gfx->drawLine(130, 230, 200, 170, C565(0x7e, 0x55, 0x30));
    gfx->drawLine(200, 170, fx, fy + dip, UI_INK);
    gfx->fillCircle(fx, fy + dip, 6, UI_BAR_BAD);
    gfx->fillRect(fx - 6, fy + dip, 13, 6, UI_WHITE);
    if (biting) uiText(UIF_BIG, fx, fy - 30, "!", UI_BAR_BAD, 1);
  }
  if (fishShow && placeMsgUntil) fpThumb(fishShow, 330, 330, 2, false);
}

static void lakeTick(uint32_t now) {
  if (fishPhase == FISH_WAITING && timeUp(now, fishBiteAt)) { fishPhase = FISH_BITING; sfxPlay(SFX_TAP); }
  else if (fishPhase == FISH_BITING && now - fishBiteAt > FISH_BITE_WINDOW) { fishPhase = FISH_IDLE; fishShow = 0; fishSay(S_FISH_AWAY); }
}

static void lakeAction() {
  uint32_t now = millis();
  if (fishPhase == FISH_IDLE) {                            // cast
    fishPhase = FISH_WAITING;
    fishBiteAt = now + 1500 + random(2500);
    placeMsgUntil = 0; fishShow = 0;
    sfxPlay(SFX_TAP);
    return;
  }
  if (fishPhase == FISH_WAITING) { fishPhase = FISH_IDLE; fishSay(S_FISH_SOON); sfxPlay(SFX_DENY); return; }
  // a bite, and in time
  fishPhase = FISH_IDLE;
  FishResult r = pet.fishCatch();
  char what[32], b[48];
  fishShow = 0;
  switch (r) {
    case FISH_KARP:    snprintf(what, sizeof(what), "%s", DEX_TBL[DEX_MAGIKARP].name); fishShow = DEX_MAGIKARP; break;
    case FISH_GOLDEEN: snprintf(what, sizeof(what), "%s", DEX_TBL[DEX_GOLDEEN].name); fishShow = DEX_GOLDEEN; break;
    case FISH_BOOT:    snprintf(what, sizeof(what), "%s", T(S_ITEM_BOOT)); break;
    case FISH_SNACK:   snprintf(what, sizeof(what), "%s", T(foodName(FOOD_ONIGIRI))); break;
    case FISH_SHELL:   snprintf(what, sizeof(what), "%s", T(S_ITEM_SHELL)); break;
    default:           snprintf(what, sizeof(what), "%s", T(S_ITEM_PEARL)); break;
  }
  int n = snprintf(b, sizeof(b), T(S_FISH_GOT_FMT), what);
  if (pet.lastFishCoins && n > 0 && n < (int)sizeof(b) - 6) snprintf(b + n, sizeof(b) - n, " +%u", (unsigned)pet.lastFishCoins);
  sfxPlay(r == FISH_BOOT ? SFX_DENY : SFX_MEDAL);
  placeSay(b);
}

// ---------- step adventures ----------

static StrId routeName(uint8_t r) {
  static const StrId T_[ROUTE_COUNT] = { S_ROUTE_1, S_ROUTE_2, S_ROUTE_3, S_ROUTE_4 };
  return T_[r % ROUTE_COUNT];
}
static uint8_t routeBiome(uint8_t r) {   // forest, beach, mountain, volcano
  static const uint8_t B_[ROUTE_COUNT] = { 2, 1, 4, 3 };
  return B_[r % ROUTE_COUNT];
}

// where along the path a step count is: the stops sit on a gentle S-curve
static void advPoint(float t, int &x, int &y) {
  x = 80 + (int)(t * 306);
  y = 300 - (int)(sinf(t * 3.14159f) * 70) + (int)(sinf(t * 9.0f) * 8);
}

static void adventureScene(uint32_t now) {
  drawScene(routeBiome(pet.advRoute), now, false);
  gfx->fillRect(0, 312, 466, 154, UI_BG_DAY);
  // the path, then the stops: claimed ones ticked, the next one glowing when reached
  int px = 0, py = 0;
  for (int k = 0; k <= 40; k++) { int x, y; advPoint(k / 40.0f, x, y); if (k) gfx->drawLine(px, py, x, y, C565(0xc8, 0x9a, 0x60)), gfx->drawLine(px, py + 1, x, y + 1, C565(0xc8, 0x9a, 0x60)); px = x; py = y; }
  uint32_t total = Pet::advNeed(ROUTE_STOPS - 1);
  for (int s = 0; s < ROUTE_STOPS; s++) {
    int x, y;
    advPoint((float)Pet::advNeed(s) / total, x, y);
    bool claimed = s < pet.advStop, ready = s == pet.advStop && pet.advReady();
    uint16_t col = claimed ? UI_BAR_OK : ready ? UI_BAR_WARN : UI_WHITE;
    if (ready) gfx->fillCircle(x, y, 13 + (int)(sinf(now * 0.008f) * 3), lerp565(UI_BAR_WARN, UI_WHITE, 4, 8));
    gfx->fillCircle(x, y, 10, col);
    gfx->drawCircle(x, y, 10, UI_INK);
    if (s == ROUTE_STOPS - 1) drawMap(SPR_PLACE_FLAG, 16, x - 8, y - 30, 1, false);
  }
  // the creature, where the steps have taken it
  uint32_t at = pet.advSteps > total ? total : pet.advSteps;
  int x, y;
  advPoint((float)at / total, x, y);
  fpDrawPet(x, y - 6, PMD_WALKR, 2);
  char b[40];
  if (pet.advReady()) snprintf(b, sizeof(b), "%s", T(S_CLAIM));
  else snprintf(b, sizeof(b), T(S_STEPS_TO_FMT), (unsigned)(Pet::advNeed(pet.advStop) - pet.advSteps));
  uiTextFit(UIF_SMALL, CX, 342, b, UI_INK, 1, 300);
  uiTextFit(UIF_TINY, CX, 366, T(S_ADV_HINT), UI_TRACK_TEXT, 1, 300);
}

static void adventureClaim() {
  AdvResult r = pet.advClaim();
  if (r != ADV_NONE) fxStart(FX_CHEST);
  char b[48];
  switch (r) {
    case ADV_NONE: sfxPlay(SFX_DENY); placeSay(T(S_ADV_HINT)); return;
    case ADV_COINS: snprintf(b, sizeof(b), T(S_ADV_COINS_FMT), (unsigned)pet.advWhat); break;
    case ADV_FOOD: snprintf(b, sizeof(b), T(S_ADV_FOOD_FMT), T(foodName((uint8_t)pet.advWhat))); break;
    case ADV_SEEDS: snprintf(b, sizeof(b), "%s", T(S_CAP_SEED)); break;
    case ADV_FRIEND: {
      int16_t d = 0;
      for (int t = 0; t < 40 && !d; t++) { int16_t c = (int16_t)(1 + random(DEX_COUNT)); if (regionAvailable(regionOfDex(c)) && thumbs.get(c)) d = c; }
      placeFriend = d ? d : 16;
      snprintf(b, sizeof(b), T(S_PARK_FRIEND_FMT), DEX_TBL[placeFriend].name);
      break;
    }
    default: snprintf(b, sizeof(b), "%s", T(S_ADV_DONE)); break;
  }
  sfxPlay(r == ADV_DONE ? SFX_VICTORY : SFX_MEDAL);
  placeSay(b);
}

// ---------- the kitchen ----------

uint8_t cookRecipe = 0, cookStirs = 0;
bool cooking = false;
#define COOK_STIRS 8
#define KIT_ROW_Y(i) (110 + (i) * 64)
#define KIT_ROW_H 56

static void kitchenScene(uint32_t now) {
  drawIndoor(C565(0xf8, 0xe0, 0xc0), C565(0xc8, 0xb0, 0x90));
  if (cooking) {
    // the pot on the stove, steaming more with every stir
    gfx->fillRect(CX - 90, 300, 180, 76, C565(0x78, 0x7e, 0x8c));
    gfx->fillRoundRect(CX - 70, 220, 140, 84, 16, C565(0xaa, 0xb0, 0xbc));
    gfx->drawRoundRect(CX - 70, 220, 140, 84, 16, UI_INK);
    gfx->fillRoundRect(CX - 60, 214, 120, 16, 6, C565(0xe0, 0x90, 0x50));
    for (int k = 0; k < 2 + cookStirs; k++)
      gfx->fillCircle(CX - 50 + (k * 23) % 100, 200 - (int)((now / 12 + k * 40) % 80), 4 + k % 3, UI_WHITE);
    int sx = CX + (int)(sinf(now * 0.01f * (1 + cookStirs)) * 30);     // the spoon
    gfx->drawLine(sx, 222, sx + 30, 150, C565(0x7e, 0x55, 0x30));
    gfx->drawLine(sx + 1, 222, sx + 31, 150, C565(0x7e, 0x55, 0x30));
    gfx->fillRoundRect(110, 112, 246, 12, 5, UI_TRACK_TEXT);
    if (cookStirs) gfx->fillRoundRect(112, 114, 242 * cookStirs / COOK_STIRS, 8, 4, UI_BAR_OK);
    uiTextFit(UIF_SMALL, CX, 150, T(S_COOK_STIR), UI_INK, 1, 300);
    return;
  }
  for (int i = 0; i < RECIPE_COUNT; i++) {                // a + b = dish
    const Recipe &r = Pet::recipe(i);
    int y = KIT_ROW_Y(i);
    bool can = pet.canCook(i);
    gfx->fillRoundRect(73, y, 320, KIT_ROW_H, 14, can ? UI_BG_DAY : UI_TRACK_TEXT);
    gfx->drawRoundRect(73, y, 320, KIT_ROW_H, 14, UI_INK);
    drawMap(SPR_FOODS[r.a], 16, 88, y + 12, 2, false);
    uiText(UIF_MID, 134, y + 38, "+", UI_INK, 1);
    drawMap(SPR_FOODS[r.b], 16, 148, y + 12, 2, false);
    uiText(UIF_MID, 196, y + 38, "=", UI_INK, 1);
    drawMap(SPR_FOODS[r.out], 16, 210, y + 12, 2, false);
    uiTextFit(UIF_TINY, 250, uiMidY(UIF_TINY, y, KIT_ROW_H), T(foodName(r.out)), UI_INK, 0, 136);
  }
  fpDrawPet(CX, FP_GROUND, PMD_IDLE, 2);
}

static void kitchenTap(int16_t x, int16_t y) {
  if (cooking) {
    if (++cookStirs >= COOK_STIRS) {
      cooking = false;
      if (pet.cook(cookRecipe)) {
        char b[48];
        snprintf(b, sizeof(b), T(S_COOK_DONE_FMT), T(foodName(Pet::recipe(cookRecipe).out)));
        sfxPlay(SFX_LEVEL);
        placeSay(b);
      }
    } else sfxPlay(SFX_PLAY);
    return;
  }
  for (int i = 0; i < RECIPE_COUNT; i++) {
    int ry = KIT_ROW_Y(i);
    if (x < 73 || x > 393 || y < ry || y > ry + KIT_ROW_H) continue;
    if (!pet.canCook(i)) { sfxPlay(SFX_DENY); placeSay(T(S_COOK_MISSING)); return; }
    sfxPlay(SFX_TAP);
    cooking = true; cookRecipe = (uint8_t)i; cookStirs = 0; placeMsgUntil = 0;
    return;
  }
}

// ---------- the mine ----------

uint8_t mineHits = 0;
uint32_t mineHitAt = 0, mineBreakAt = 0;
int8_t mineHitDx = 0;
#define MINE_ROCK_X 322
#define MINE_ROCK_Y 318          // the rock's centre
#define MINE_SHAKE_MS 160
#define MINE_BREAK_MS 700

static void mineScene(uint32_t now) {
  // a cave: dark rock above, a lit floor, stalactites and a lantern glow on the left
  for (int y = 0; y < FP_GROUND; y += 8) gfx->fillRect(0, y, 466, 8, lerp565(C565(0x2c, 0x26, 0x38), C565(0x5a, 0x4c, 0x62), y, FP_GROUND));
  gfx->fillRect(0, FP_GROUND, 466, 466 - FP_GROUND, C565(0x4a, 0x3c, 0x34));
  for (int x = 0; x < 466; x += 46) gfx->drawFastVLine(x, FP_GROUND, 466 - FP_GROUND, C565(0x3a, 0x2e, 0x28));
  for (int k = 0; k < 9; k++) {                                   // stalactites
    int x = 30 + k * 52 + (k * 17) % 14, h = 26 + (k * 29) % 40;
    gfx->fillTriangle(x - 14, 70, x + 14, 70, x, 70 + h, C565(0x3c, 0x34, 0x4a));
  }
  uint16_t glow = lerp565(C565(0x5a, 0x4c, 0x62), C565(0xff, 0xcb, 0x05), 2 + (int)(sinf(now * 0.004f) * 1), 12);
  gfx->fillCircle(70, 230, 54, glow);                              // the lantern's glow
  gfx->fillCircle(70, 230, 30, lerp565(glow, UI_WHITE, 1, 4));
  gfx->fillRect(68, 150, 4, 60, C565(0x7e, 0x55, 0x30));
  gfx->fillRoundRect(60, 208, 20, 26, 5, C565(0xff, 0xcb, 0x05));
  fpDrawPet(130, FP_GROUND, PMD_IDLE, 3);
  // the rock: shakes when hit, cracks with every hit, bursts when it breaks
  uint32_t since = now - mineBreakAt;
  bool breaking = mineBreakAt && since < MINE_BREAK_MS;
  int dx = (mineHitAt && now - mineHitAt < MINE_SHAKE_MS) ? mineHitDx * (int)(1 + (MINE_SHAKE_MS - (now - mineHitAt)) / 40) : 0;
  int rx = MINE_ROCK_X + dx, ry = MINE_ROCK_Y;
  uint8_t need = pet.mineTaps();
  if (breaking) {
    for (int k = 0; k < 14; k++) {                                // flying chunks
      float a = k * 0.45f + 0.3f, d = since * 0.22f * (0.6f + (k % 4) * 0.2f);
      int cx = rx + (int)(cosf(a) * d), cy = ry - 20 + (int)(sinf(a) * d * 0.8f + since * since * 0.0003f);
      gfx->fillRect(cx - 5, cy - 5, 10 - (int)(since / 120), 8, k % 3 ? C565(0x9a, 0x92, 0xa8) : C565(0x6a, 0x62, 0x78));
    }
    fxSparkle(rx, ry - 30, 12 + (int)(since / 40), C565(0xff, 0xff, 0xff));
  } else {
    uint16_t rock = C565(0x8c, 0x84, 0x9c), rockL = C565(0xb4, 0xac, 0xc4), rockD = C565(0x5c, 0x54, 0x6c);
    gfx->fillCircle(rx, ry, 62, rockD);
    gfx->fillCircle(rx - 6, ry - 6, 58, rock);
    gfx->fillCircle(rx - 22, ry - 24, 22, rockL);
    gfx->fillCircle(rx + 28, ry + 22, 16, rockD);
    // the gem inside shows through the cracks
    uint16_t gem = lerp565(C565(0x7c, 0xc4, 0xea), UI_WHITE, (int)(sinf(now * 0.006f) * 2) + 2, 8);
    gfx->fillTriangle(rx + 12, ry - 28, rx + 30, ry - 14, rx + 8, ry - 8, gem);
    int cracks = need ? (int)mineHits * 8 / need : 0;             // 0..7 crack lines, growing
    static const int8_t CR[8][4] = { { -10, -40, -4, -10 }, { 20, -50, 10, -20 }, { -40, -4, -8, 6 }, { 40, 10, 8, 4 },
                                     { -20, 40, -4, 12 }, { 30, 44, 12, 12 }, { -4, -10, 4, 20 }, { -30, -28, -10, -14 } };
    for (int c = 0; c < cracks && c < 8; c++) {
      gfx->drawLine(rx + CR[c][0], ry + CR[c][1], rx + CR[c][2], ry + CR[c][3], UI_INK);
      gfx->drawLine(rx + CR[c][0] + 1, ry + CR[c][1], rx + CR[c][2] + 1, ry + CR[c][3], UI_INK);
    }
    // sparks where the pickaxe struck
    if (mineHitAt && now - mineHitAt < 220) {
      int e = (int)(now - mineHitAt);
      for (int k = 0; k < 6; k++) fxSparkle(rx - 50 + (k * 19) % 60, ry - 20 - e / 6 + (k * 13) % 30, 3 + k % 3, k % 2 ? C565(0xff, 0xcb, 0x05) : UI_WHITE);
    }
    // the pickaxe, swinging in
    if (mineHitAt && now - mineHitAt < 160) {
      int sw = (int)(now - mineHitAt);
      gfx->drawLine(rx - 100 + sw / 2, ry - 70, rx - 44, ry - 24, C565(0x7e, 0x55, 0x30));
      gfx->drawLine(rx - 99 + sw / 2, ry - 70, rx - 43, ry - 24, C565(0x7e, 0x55, 0x30));
      gfx->fillRect(rx - 56, ry - 34, 24, 8, C565(0xb4, 0xb8, 0xc4));
    }
  }
}

static void mineTap() {
  uint32_t now = millis();
  if (mineBreakAt && now - mineBreakAt < MINE_BREAK_MS) return;     // wait for the rock to fall
  if (!pet.canMine()) {
    sfxPlay(SFX_DENY);
    placeSay(T(pet.mineDigsLeft() ? S_MINE_TIRED : S_MINE_NONE));
    return;
  }
  mineHits++;
  mineHitAt = now; mineHitDx = (mineHits & 1) ? 5 : -5;
  if (mineHits < pet.mineTaps()) { sfxPlay(SFX_PICK); return; }
  sfxPlay(SFX_HIT);                                  // the last strike: the rock cracks apart
  // it breaks
  mineHits = 0;
  mineBreakAt = now;
  Pet::MineFind f = pet.mineDig();
  char b[48];
  switch (f.kind) {
    case ML_SHARD:  snprintf(b, sizeof(b), "%s", T(f.stone ? S_MINE_STONE : S_MINE_SHARD)); break;
    case ML_FOSSIL: snprintf(b, sizeof(b), T(S_MINE_FOSSIL_FMT), DEX_TBL[f.dex].name); break;
    case ML_SEEDS:  snprintf(b, sizeof(b), "%s", T(S_CAP_SEED)); break;
    case ML_SNACK:  snprintf(b, sizeof(b), T(S_ADV_FOOD_FMT), T(foodName(FOOD_ONIGIRI))); break;
    default:        snprintf(b, sizeof(b), "+%u %s", (unsigned)f.coins, T(S_COINS)); break;
  }
  sfxPlay(f.stone || f.kind == ML_FOSSIL ? SFX_VICTORY : f.kind == ML_SHARD ? SFX_LEVEL : SFX_MEDAL);
  placeSay(b);
}

// ---------- the three new places, through the shared place buttons ----------

void enterPlaceFamily() { fishPhase = FISH_IDLE; fishShow = 0; cooking = false; mineHits = 0; mineHitAt = mineBreakAt = 0; }

bool renderPlaceFamily() {
  uint32_t now = millis();
  StrId act = S_FISH, title = S_PLACE_LAKE;
  bool on = true;
  if (placeScene == PLACE_LAKE) { lakeTick(now); lakeScene(now); }
  else if (placeScene == PLACE_ADVENTURE) { adventureScene(now); act = S_CLAIM; on = pet.advReady(); title = routeName(pet.advRoute); }
  else if (placeScene == PLACE_KITCHEN) { kitchenScene(now); title = S_PLACE_KITCHEN; }
  else if (placeScene == PLACE_MINE) { mineScene(now); title = S_PLACE_MINE; }
  else return false;
  uiTextFit(UIF_MID, CX, 52, T(title), placeScene == PLACE_MINE ? UI_WHITE : UI_INK, 1, 300);
  if (placeScene == PLACE_LAKE) {
    char b[32];
    uint8_t left = pet.fishPaidLeft();
    if (left) snprintf(b, sizeof(b), T(S_FISH_LEFT_FMT), (unsigned)left);
    else snprintf(b, sizeof(b), "%s", T(S_FISH_FUN));
    uiTextFit(UIF_TINY, CX, 80, b, UI_INK, 1, 260);
    if (fishPhase == FISH_WAITING) uiTextFit(UIF_SMALL, CX, 360, T(S_FISH_WAIT), UI_WHITE, 1, 260);
    if (fishPhase == FISH_BITING) uiTextFit(UIF_SMALL, CX, 360, T(S_FISH_BITE), UI_BAR_WARN, 1, 260);
  }
  if (placeScene == PLACE_MINE) {
    char b[40];
    snprintf(b, sizeof(b), T(S_MINE_LEFT_FMT), (unsigned)pet.mineDigsLeft());
    uiTextFit(UIF_TINY, CX, 80, b, UI_WHITE, 1, 260);
    snprintf(b, sizeof(b), T(S_MINE_SHARDS_FMT), (unsigned)pet.mineShards);
    uiTextFit(UIF_TINY, CX, 98, b, C565(0x7c, 0xc4, 0xea), 1, 260);
    if (!mineHits && !placeMsgUntil) uiTextFit(UIF_SMALL, CX, 140, T(S_MINE_TAP), UI_WHITE, 1, 300);
  }
  if (placeScene == PLACE_KITCHEN || placeScene == PLACE_MINE) {
    // only BACK in the kitchen and the mine: the recipes / the rock are the buttons
    int x = PLACE_BACK_X - 64;
    gfx->fillRoundRect(x, PLACE_BTN_Y, PLACE_BTN_W, PLACE_BTN_H, 12, UI_WHITE);
    gfx->drawRoundRect(x, PLACE_BTN_Y, PLACE_BTN_W, PLACE_BTN_H, 12, UI_INK);
    uiTextFit(UIF_SMALL, x + PLACE_BTN_W / 2, uiMidY(UIF_SMALL, PLACE_BTN_Y, PLACE_BTN_H), T(S_LEAVE), UI_INK, 1, PLACE_BTN_W - 10);
  } else drawPlaceButtons(act, on);
  if (placeScene == PLACE_ADVENTURE && placeFriend && placeMsgUntil) fpThumb(placeFriend, 340, 230, 2, false);
  drawPlaceMsg();
  drawFpToast();
  gfx->flush();
  return true;
}

bool placeTapFamily(int16_t x, int16_t y) {
  if (placeScene != PLACE_LAKE && placeScene != PLACE_ADVENTURE && placeScene != PLACE_KITCHEN && placeScene != PLACE_MINE) return false;
  bool inBtnRow = y >= PLACE_BTN_Y && y <= PLACE_BTN_Y + PLACE_BTN_H;
  if (placeScene == PLACE_KITCHEN || placeScene == PLACE_MINE) {
    int bx = PLACE_BACK_X - 64;
    if (y < 72 || (inBtnRow && x >= bx && x <= bx + PLACE_BTN_W)) { sfxPlay(SFX_TAP); cooking = false; placeScene = PLACE_NONE; return true; }
    if (placeScene == PLACE_MINE) mineTap(); else kitchenTap(x, y);
    return true;
  }
  if (y < 72 || (inBtnRow && x >= PLACE_BACK_X && x <= PLACE_BACK_X + PLACE_BTN_W)) {
    sfxPlay(SFX_TAP); fishPhase = FISH_IDLE; placeScene = PLACE_NONE; return true;
  }
  if (placeScene == PLACE_LAKE) {
    // the FISH button casts; once a line is out, a tap anywhere strikes
    if (fishPhase != FISH_IDLE || (inBtnRow && x >= PLACE_ACT_X && x <= PLACE_ACT_X + PLACE_BTN_W)) lakeAction();
    return true;
  }
  if (inBtnRow && x >= PLACE_ACT_X && x <= PLACE_ACT_X + PLACE_BTN_W) adventureClaim();
  return true;
}

// ---------- the alarm clock ----------

// alarmRinging is declared with the other menus
uint32_t alarmStartAt = 0, alarmNextTune = 0;
#define ALARM_RING_MS 60000UL

static void wakeScreenForAlarm(uint32_t now) {
  if (screenOff) pet.setScreenOff(false);
  screenOff = false;
  lastInteract = now;
}

// once a second from the loop: the alarm, and the parents' bedtime reminder
void alarmTick() {
  static uint32_t last = 0;
  uint32_t now = millis();
  if (alarmRinging) {
    if (now - alarmStartAt > ALARM_RING_MS) alarmRinging = false;
    else if (timeUp(now, alarmNextTune)) { audioMusic(MUS_VICTORY); alarmNextTune = now + 7000; }
    lastInteract = now;                                    // keep the screen up while it rings
    return;
  }
  if (now - last < 1000) return;
  last = now;
  if (pet.alarmDue()) {
    pet.alarmRang();
    alarmRinging = true;
    alarmStartAt = now;
    alarmNextTune = now;
    wakeScreenForAlarm(now);
  } else if (pet.bedReminderDue()) {
    pet.bedReminded();
    wakeScreenForAlarm(now);
    lastTouchAt = now;                   // asked for by a parent: it sounds at night
    audioSetQuiet(gClassMode);           // the loop set the quiet before this second's tick: lift it now or the cue is lost
    sfxPlay(SFX_HEART);
    talkMsg = S_BED_REMINDER;
    talkUntil = now + 8000;
  }
}

void renderAlarm() {
  uint32_t now = millis();
  drawGameScene();
  // a big sun, the time, and the creature waking up
  int r = 46 + (int)(sinf(now * 0.004f) * 4);
  gfx->fillCircle(CX, 150, r + 12, lerp565(UI_BAR_WARN, UI_WHITE, 5, 8));
  gfx->fillCircle(CX, 150, r, UI_BAR_WARN);
  char t[8];
  snprintf(t, sizeof(t), "%02u:%02u", (unsigned)pet.alarmH, (unsigned)pet.alarmM);
  uiText(UIF_BIG, CX, 162, t, UI_INK, 1);
  uiTextFit(UIF_BIG, CX, 250, T(S_GOOD_MORNING), fpInk(), 1, 340);
  fpDrawPet(CX, FP_GROUND, PMD_IDLE, 3);
  uiTextFit(UIF_SMALL, CX, 420, T(S_ALARM_STOP), fpInk(), 1, 260);
  gfx->flush();
}

// the settings page: the alarm time and ON / OFF
#define ALM_SW_X 163
#define ALM_SW_Y 286
#define ALM_SW_W 140
#define ALM_SW_H 48

void renderAlarmPage() {
  settingsTitle(T(S_SET_ALARM));
  char t[8];
  snprintf(t, sizeof(t), "%02u:%02u", (unsigned)pet.alarmH, (unsigned)pet.alarmM);
  uiText(UIF_HUGE, CX, 160, t, pet.alarmOn ? UI_INK : UI_TRACK_TEXT, 1);
  drawClockBtn(104, 190, "-");
  drawClockBtn(170, 190, "+");
  drawClockBtn(252, 190, "-");
  drawClockBtn(318, 190, "+");
  uiTextFit(UIF_SMALL, 166, 270, T(S_HOUR), UI_TRACK_TEXT, 1, 120);
  uiTextFit(UIF_SMALL, 314, 270, T(S_MIN), UI_TRACK_TEXT, 1, 120);
  gfx->fillRoundRect(ALM_SW_X, ALM_SW_Y, ALM_SW_W, ALM_SW_H, 24, pet.alarmOn ? UI_BAR_OK : UI_TRACK_TEXT);
  gfx->drawRoundRect(ALM_SW_X, ALM_SW_Y, ALM_SW_W, ALM_SW_H, 24, UI_INK);
  uiTextFit(UIF_MID, CX, uiMidY(UIF_MID, ALM_SW_Y, ALM_SW_H), T(pet.alarmOn ? S_ON_LBL : S_OFF_LBL), UI_WHITE, 1, ALM_SW_W - 20);
}

void alarmPageTap(int16_t x, int16_t y) {
  if (y >= 190 && y <= 248) {
    if (x >= 104 && x < 162) pet.alarmH = (uint8_t)((pet.alarmH + 23) % 24);
    else if (x >= 170 && x < 228) pet.alarmH = (uint8_t)((pet.alarmH + 1) % 24);
    else if (x >= 252 && x < 310) pet.alarmM = (uint8_t)((pet.alarmM + 55) % 60);   // five minutes at a time
    else if (x >= 318 && x < 376) pet.alarmM = (uint8_t)((pet.alarmM + 5) % 60);
    else return;
    pet.alarmOn = true;                                    // setting a time means you want it
  } else if (y >= ALM_SW_Y && y <= ALM_SW_Y + ALM_SW_H && x >= ALM_SW_X && x <= ALM_SW_X + ALM_SW_W) {
    pet.alarmOn = !pet.alarmOn;
  } else return;
  pet.alarmDay = 0;                                        // a changed alarm may ring today
  pet.saveAlarm();
  sfxPlay(SFX_TAP);
}

// ===========================================================================
// Phase 12: four more minigames, in the Fun Pack framework (fpScore, fpLives,
// fpFinish, fpHeader). MEMORY and SIMON train DEFENCE, FLAPPY trains SPEED and
// the tilt MAZE trains STRENGTH; their rewards are rows of MINI_REWARDS.
// ===========================================================================

// ---------- memory: find the pairs ----------

#define MEM_COLS 4
#define MEM_ROWS_MAX 4
uint8_t memRows = 3;              // 3 rows on the first board, 4 on every board after it
#define MEM_CARDS (MEM_COLS * memRows)
#define MEM_W 70
#define MEM_H (memRows == 3 ? 58 : 50)
#define MEM_X(c) (CX - 2 * 76 + (c) * 76 + 3)
#define MEM_Y(r) (memRows == 3 ? 132 + (r) * 66 : 120 + (r) * 56)
#define MEM_GAME_MS 60000UL
int16_t memDex[MEM_COLS * MEM_ROWS_MAX];
uint8_t memState[MEM_COLS * MEM_ROWS_MAX];      // 0 face down, 1 face up (being looked at), 2 matched
int8_t memFirst = -1, memSecond = -1;
uint32_t memHideAt = 0;

void memDeal() {
  int16_t picks[MEM_COLS * MEM_ROWS_MAX / 2];
  for (int i = 0; i < MEM_CARDS / 2; i++) {
    int16_t d = 0;
    for (int t = 0; t < 60 && !d; t++) {
      int16_t c = (int16_t)(1 + random(DEX_COUNT));
      if (!regionAvailable(regionOfDex(c)) || !thumbs.get(c)) continue;
      bool dup = false;
      for (int j = 0; j < i; j++) if (picks[j] == c) dup = true;
      if (!dup) d = c;
    }
    picks[i] = d ? d : (int16_t)(1 + i * 3);
  }
  for (int i = 0; i < MEM_CARDS; i++) { memDex[i] = picks[i / 2]; memState[i] = 0; }
  for (int i = MEM_CARDS - 1; i > 0; i--) { int j = random(i + 1); int16_t t = memDex[i]; memDex[i] = memDex[j]; memDex[j] = t; }
  memFirst = memSecond = -1;
  memHideAt = 0;
}

void memStart() { memRows = 3; memDeal(); fpEndAt = millis() + MEM_GAME_MS; }

static void memTap(int16_t x, int16_t y) {
  if (memSecond >= 0) return;                              // two are up: wait
  for (int i = 0; i < MEM_CARDS; i++) {
    int cx = MEM_X(i % MEM_COLS), cy = MEM_Y(i / MEM_COLS);
    if (x < cx || x > cx + MEM_W || y < cy || y > cy + MEM_H || memState[i]) continue;
    memState[i] = 1;
    sfxPlay(SFX_TAP);
    if (memFirst < 0) { memFirst = (int8_t)i; return; }
    memSecond = (int8_t)i;
    if (memDex[memFirst] == memDex[memSecond]) {         // a pair
      memState[memFirst] = memState[memSecond] = 2;
      memFirst = memSecond = -1;
      fpPoint(2);
      bool all = true;
      for (int k = 0; k < MEM_CARDS; k++) if (memState[k] != 2) all = false;
      if (all) { fpPoint(4); memRows = MEM_ROWS_MAX; memDeal(); }   // the whole board: a bonus, and a bigger deal
    } else memHideAt = millis() + (memRows == 3 ? 700 : 520);   // a shorter look on the big board
    return;
  }
}

static void memRender(uint32_t now) {
  if (fpReached(now, fpEndAt)) { fpFinish(MINI_MEMORY); return; }
  if (memSecond >= 0 && memHideAt && fpReached(now, memHideAt)) {
    memState[memFirst] = memState[memSecond] = 0;
    memFirst = memSecond = -1;
    memHideAt = 0;
  }
  drawGameScene();
  fpHeader(MINI_MEMORY, S_MEMORY_HINT);
  for (int i = 0; i < MEM_CARDS; i++) {
    int cx = MEM_X(i % MEM_COLS), cy = MEM_Y(i / MEM_COLS);
    if (memState[i]) {
      gfx->fillRoundRect(cx, cy, MEM_W, MEM_H, 10, memState[i] == 2 ? lerp565(UI_BAR_OK, UI_WHITE, 5, 8) : UI_WHITE);
      gfx->drawRoundRect(cx, cy, MEM_W, MEM_H, 10, UI_INK);
      fpThumb(memDex[i], cx + MEM_W / 2, cy + MEM_H / 2, 1, false);
    } else {                                               // a card back: a little ball
      gfx->fillRoundRect(cx, cy, MEM_W, MEM_H, 10, C565(0x4f, 0x93, 0xc4));
      gfx->drawRoundRect(cx, cy, MEM_W, MEM_H, 10, UI_INK);
      gfx->fillCircle(cx + MEM_W / 2, cy + MEM_H / 2, 13, UI_WHITE);
      gfx->fillRect(cx + MEM_W / 2 - 13, cy + MEM_H / 2 - 13, 27, 13, UI_BAR_BAD);
      gfx->drawCircle(cx + MEM_W / 2, cy + MEM_H / 2, 13, UI_INK);
      gfx->drawFastHLine(cx + MEM_W / 2 - 13, cy + MEM_H / 2, 27, UI_INK);
    }
  }
  fpTimeBar(now, fpEndAt, MEM_GAME_MS, 344);
  gfx->flush();
}

// ---------- simon says: repeat the sequence ----------

#define SIM_MAX 32
#define SIM_R 44
static const int16_t SIM_PX[4] = { CX, CX + 92, CX, CX - 92 };
static const int16_t SIM_PY[4] = { 168, 252, 336, 252 };
static const uint16_t SIM_COL[4] = { C565(0xe8, 0x50, 0x3a), C565(0x4f, 0x93, 0xc4), C565(0x58, 0xb8, 0x68), C565(0xff, 0xcb, 0x05) };
static const uint8_t SIM_SFX[4] = { SFX_TAP, SFX_PLAY, SFX_EAT, SFX_HEART };
uint8_t simSeq[SIM_MAX], simLen = 0, simPos = 0;
bool simShowing = false;
uint32_t simStepAt = 0;
int8_t simLit = -1;
uint32_t simLitUntil = 0;

static uint16_t simStepMs() { return simLen < 5 ? 600 : simLen < 9 ? 480 : 380; }   // quicker as it grows

static void simShow(uint32_t now) { simShowing = true; simPos = 0; simStepAt = now + 700; }

void simStart() {
  simLen = 1;
  simSeq[0] = (uint8_t)random(4);
  simLit = -1;
  simShow(millis());
}

static void simTap(int16_t x, int16_t y) {
  if (simShowing) return;
  for (int i = 0; i < 4; i++) {
    int dx = x - SIM_PX[i], dy = y - SIM_PY[i];
    if (dx * dx + dy * dy > (SIM_R + 8) * (SIM_R + 8)) continue;
    uint32_t now = millis();
    simLit = (int8_t)i; simLitUntil = now + 250;
    if (simSeq[simPos] != i) {                             // wrong: a life, and the same tune again
      fpLoseLife(MINI_SIMON);
      if (!fpOverUntil) simShow(now + 400);
      return;
    }
    sfxPlay(SIM_SFX[i]);
    if (++simPos >= simLen) {                              // the whole tune: one longer
      fpScore = simLen;
      if (simLen < SIM_MAX) simSeq[simLen++] = (uint8_t)random(4);
      simShow(now + 300);
    }
    return;
  }
}

static void simRender(uint32_t now) {
  if (simShowing && fpReached(now, simStepAt)) {
    if (simPos >= simLen) { simShowing = false; simPos = 0; }
    else {
      simLit = (int8_t)simSeq[simPos];
      simLitUntil = now + simStepMs() - 120;
      sfxPlay(SIM_SFX[simLit]);
      simPos++;
      simStepAt = now + simStepMs();
    }
  }
  if (simLit >= 0 && fpReached(now, simLitUntil)) simLit = -1;
  drawGameScene();
  fpHeader(MINI_SIMON, simShowing ? S_SIMON_WATCH : S_SIMON_HINT);
  for (int i = 0; i < 4; i++) {
    bool lit = simLit == i;
    gfx->fillCircle(SIM_PX[i], SIM_PY[i], SIM_R, lit ? lerp565(SIM_COL[i], UI_WHITE, 5, 8) : lerp565(SIM_COL[i], UI_INK, 2, 8));
    gfx->drawCircle(SIM_PX[i], SIM_PY[i], SIM_R, UI_INK);
    if (lit) gfx->drawCircle(SIM_PX[i], SIM_PY[i], SIM_R + 5, UI_WHITE);
  }
  fpDrawPet(CX, 290, PMD_IDLE, 1);
  gfx->flush();
}

// ---------- flappy flight: tap to stay up, through the gaps ----------

#define FLY_X 150
#define FLY_TOP 104
#define FLY_BOTTOM 372
#define FLY_GAP_MAX 118
static int16_t flyGapH[3];         // each pipe's opening, set when it appears: 118 px, down to 86
static int16_t flyNextGap() { int g = FLY_GAP_MAX - (fpScore > 16 ? 32 : fpScore * 2); return (int16_t)g; }
#define FLY_PIPES 3
#define FLY_PIPE_W 46
float flyY = 230, flyV = 0;
float flyPipeX[FLY_PIPES];
int16_t flyGapY[FLY_PIPES];
bool flyPassed[FLY_PIPES];
uint32_t flyLastMs = 0, flySafeUntil = 0;

static void flyResetPipes(uint32_t now) {
  for (int i = 0; i < FLY_PIPES; i++) {
    flyPipeX[i] = 420 + i * 170;
    flyGapH[i] = flyNextGap();
    flyGapY[i] = (int16_t)(FLY_TOP + 40 + random(FLY_BOTTOM - FLY_TOP - flyGapH[i] - 80));
    flyPassed[i] = false;
  }
  flyY = 230; flyV = 0;
  flyLastMs = now;
  flySafeUntil = now + 1200;
}

void flyStart() { flyResetPipes(millis()); }

static void flyTap(int16_t, int16_t) { flyV = -0.42f; sfxPlay(SFX_TAP); }

static void flyRender(uint32_t now) {
  uint32_t dt = now - flyLastMs;
  if (dt > 60) dt = 60;
  flyLastMs = now;
  float speed = 0.12f + fpScore * 0.004f;                  // px per ms, faster as it goes
  if (speed > 0.26f) speed = 0.26f;
  bool safe = !fpReached(now, flySafeUntil);
  if (!safe) {
    flyV += 0.0012f * dt;
    flyY += flyV * dt;
  }
  for (int i = 0; i < FLY_PIPES; i++) {
    flyPipeX[i] -= speed * dt;
    if (flyPipeX[i] < -FLY_PIPE_W) {                       // round again, a new gap
      float far = 0;
      for (int k = 0; k < FLY_PIPES; k++) if (flyPipeX[k] > far) far = flyPipeX[k];
      flyPipeX[i] = far + 170;
      flyGapH[i] = flyNextGap();
    flyGapY[i] = (int16_t)(FLY_TOP + 40 + random(FLY_BOTTOM - FLY_TOP - flyGapH[i] - 80));
      flyPassed[i] = false;
    }
    if (!flyPassed[i] && flyPipeX[i] + FLY_PIPE_W < FLY_X - 14) { flyPassed[i] = true; fpPoint(1); }
  }
  // a crash: the floor, the ceiling or a trunk
  bool hit = flyY < FLY_TOP || flyY > FLY_BOTTOM;
  for (int i = 0; i < FLY_PIPES && !hit; i++)
    if (FLY_X + 14 > flyPipeX[i] && FLY_X - 14 < flyPipeX[i] + FLY_PIPE_W && (flyY - 12 < flyGapY[i] || flyY + 12 > flyGapY[i] + flyGapH[i])) hit = true;
  if (hit && !safe) {
    fpLoseLife(MINI_FLAPPY);
    if (fpOverUntil) return;
    flyResetPipes(now);
  }
  drawGameScene();
  for (int i = 0; i < FLY_PIPES; i++) {                    // tree trunks, top and bottom
    int x = (int)flyPipeX[i];
    gfx->fillRect(x, FLY_TOP - 20, FLY_PIPE_W, flyGapY[i] - FLY_TOP + 20, C565(0x7e, 0x55, 0x30));
    gfx->fillRect(x - 4, flyGapY[i] - 12, FLY_PIPE_W + 8, 12, C565(0x3c, 0x8a, 0x4c));
    gfx->fillRect(x, flyGapY[i] + flyGapH[i], FLY_PIPE_W, FLY_BOTTOM + 40 - flyGapY[i] - flyGapH[i], C565(0x7e, 0x55, 0x30));
    gfx->fillRect(x - 4, flyGapY[i] + flyGapH[i], FLY_PIPE_W + 8, 12, C565(0x3c, 0x8a, 0x4c));
  }
  if (!safe || (now / 120) % 2) fpThumb(pet.isEgg() ? 16 : pet.speciesId, FLY_X, (int)flyY, 1, false);
  fpHeader(MINI_FLAPPY, S_FLAPPY_HINT);
  gfx->flush();
}

// ---------- tilt maze: roll the berry to the flag ----------

#define MZ_NMAX 9
uint8_t mzN = 5;                  // 5x5 at first, one bigger for every maze solved, up to 9x9
int mzCell = 49;                  // the board stays 245 px: the cells shrink as the maze grows
#define MZ_X0 (CX - mzN * mzCell / 2)
#define MZ_Y0 114
#define MZ_GAME_MS 60000UL
#define MZ_BALL_R 9
uint8_t mzWalls[MZ_NMAX][MZ_NMAX];      // bit 0 right wall, bit 1 bottom wall
float mzBX, mzBY, mzVX, mzVY;
uint32_t mzLastMs = 0;
// gAccX / gAccY / gAccFresh: the last accelerometer sample, kept by the loop

// a perfect maze by depth-first carving from the top left
void mzBuild() {
  for (int y = 0; y < mzN; y++) for (int x = 0; x < mzN; x++) mzWalls[y][x] = 3;
  mzCell = 245 / mzN;
  bool seen[MZ_NMAX][MZ_NMAX] = {};
  int8_t stack[MZ_NMAX * MZ_NMAX][2];
  int sp = 0;
  stack[sp][0] = 0; stack[sp][1] = 0; sp++;
  seen[0][0] = true;
  while (sp) {
    int cx = stack[sp - 1][0], cy = stack[sp - 1][1];
    int opts[4], n = 0;
    const int DX[4] = { 1, -1, 0, 0 }, DY[4] = { 0, 0, 1, -1 };
    for (int d = 0; d < 4; d++) {
      int nx = cx + DX[d], ny = cy + DY[d];
      if (nx >= 0 && ny >= 0 && nx < mzN && ny < mzN && !seen[ny][nx]) opts[n++] = d;
    }
    if (!n) { sp--; continue; }
    int d = opts[random(n)], nx = cx + DX[d], ny = cy + DY[d];
    if (d == 0) mzWalls[cy][cx] &= ~1;
    else if (d == 1) mzWalls[ny][nx] &= ~1;
    else if (d == 2) mzWalls[cy][cx] &= ~2;
    else mzWalls[ny][nx] &= ~2;
    seen[ny][nx] = true;
    stack[sp][0] = (int8_t)nx; stack[sp][1] = (int8_t)ny; sp++;
  }
  mzBX = MZ_X0 + mzCell / 2; mzBY = MZ_Y0 + mzCell / 2;
  mzVX = mzVY = 0;
}

void mazeStart() { mzN = 5; mzBuild(); fpEndAt = millis() + MZ_GAME_MS; mzLastMs = millis(); }

static bool mzWallRight(int cx, int cy) { return cx >= mzN - 1 || (mzWalls[cy][cx] & 1); }
static bool mzWallDown(int cx, int cy) { return cy >= mzN - 1 || (mzWalls[cy][cx] & 2); }

// moves the berry one axis at a time, stopping at walls of its cell
static void mzMove(float dx, float dy) {
  int cx = (int)((mzBX - MZ_X0) / mzCell), cy = (int)((mzBY - MZ_Y0) / mzCell);
  float left = MZ_X0 + cx * mzCell, top = MZ_Y0 + cy * mzCell;
  float nx = mzBX + dx;
  if (dx > 0 && nx + MZ_BALL_R > left + mzCell && mzWallRight(cx, cy)) { nx = left + mzCell - MZ_BALL_R; mzVX = 0; }
  if (dx < 0 && nx - MZ_BALL_R < left && (cx == 0 || mzWallRight(cx - 1, cy))) { nx = left + MZ_BALL_R; mzVX = 0; }
  // never cut a corner: stay inside the row while crossing into the next cell
  if (nx > left + mzCell || nx < left) mzBY = top + mzCell / 2 + (mzBY - top - mzCell / 2) * 0.5f;
  mzBX = nx;
  cx = (int)((mzBX - MZ_X0) / mzCell);
  left = MZ_X0 + cx * mzCell;
  float ny = mzBY + dy;
  if (dy > 0 && ny + MZ_BALL_R > top + mzCell && mzWallDown(cx, cy)) { ny = top + mzCell - MZ_BALL_R; mzVY = 0; }
  if (dy < 0 && ny - MZ_BALL_R < top && (cy == 0 || mzWallDown(cx, cy - 1))) { ny = top + MZ_BALL_R; mzVY = 0; }
  if (ny > top + mzCell || ny < top) mzBX = left + mzCell / 2 + (mzBX - left - mzCell / 2) * 0.5f;
  mzBY = ny;
}

static void mazeTap(int16_t, int16_t) {}                    // steering is by tilt, or a held finger

static void mazeRender(uint32_t now) {
  if (fpReached(now, fpEndAt)) { fpFinish(MINI_MAZE); return; }
  uint32_t dt = now - mzLastMs;
  if (dt > 50) dt = 50;
  mzLastMs = now;
  // steer: a finger held on the board pulls the berry towards it; otherwise the tilt
  float ax = 0, ay = 0;
  if (wasPressed) {
    float dx = tXl - mzBX, dy = tYl - mzBY, d = sqrtf(dx * dx + dy * dy);
    if (d > 6) { ax = dx / d * 0.0016f; ay = dy / d * 0.0016f; }
  } else if (gAccFresh) {
    ax = -tiltX() * 0.0022f;                                 // tilt towards a side: it rolls that way
    ay = tiltY() * 0.0022f;
  }
  mzVX = (mzVX + ax * dt) * 0.96f;
  mzVY = (mzVY + ay * dt) * 0.96f;
  for (int k = 0; k < 4; k++) mzMove(mzVX * dt / 4, mzVY * dt / 4);   // small steps: no tunnelling
  int cx = (int)((mzBX - MZ_X0) / mzCell), cy = (int)((mzBY - MZ_Y0) / mzCell);
  if (cx == mzN - 1 && cy == mzN - 1) { fpPoint(1); sfxPlay(SFX_MEDAL); if (mzN < MZ_NMAX) mzN++; mzBuild(); }   // the flag: a new, bigger maze
  drawGameScene();
  fpHeader(MINI_MAZE, S_MAZE_HINT);
  gfx->fillRect(MZ_X0, MZ_Y0, mzN * mzCell, mzN * mzCell, C565(0xf0, 0xe4, 0xc0));
  uint16_t wall = C565(0x7e, 0x55, 0x30);
  gfx->fillRect(MZ_X0 - 3, MZ_Y0 - 3, mzN * mzCell + 6, 3, wall);
  gfx->fillRect(MZ_X0 - 3, MZ_Y0, 3, mzN * mzCell + 3, wall);
  for (int y = 0; y < mzN; y++) for (int x = 0; x < mzN; x++) {
    int px = MZ_X0 + x * mzCell, py = MZ_Y0 + y * mzCell;
    if (mzWalls[y][x] & 1) gfx->fillRect(px + mzCell - 2, py - 2, 4, mzCell + 4, wall);
    if (mzWalls[y][x] & 2) gfx->fillRect(px - 2, py + mzCell - 2, mzCell + 4, 4, wall);
  }
  { const int fs = mzCell >= 38 ? 2 : 1, fo = (mzCell - 16 * fs) / 2;   // the flag fits its cell
    drawMap(SPR_PLACE_FLAG, 16, MZ_X0 + (mzN - 1) * mzCell + fo, MZ_Y0 + (mzN - 1) * mzCell + fo, fs, false); }
  gfx->fillCircle((int)mzBX, (int)mzBY, MZ_BALL_R, UI_BAR_BAD);
  gfx->drawCircle((int)mzBX, (int)mzBY, MZ_BALL_R, UI_INK);
  gfx->fillCircle((int)mzBX - 3, (int)mzBY - 3, 2, UI_WHITE);
  fpTimeBar(now, fpEndAt, MZ_GAME_MS, 372);
  gfx->flush();
}

// ---------- the framework's entry points for these four ----------

bool fpTapPhase12(int16_t x, int16_t y) {
  switch (fpGame) {
    case MINI_MEMORY: memTap(x, y); return true;
    case MINI_SIMON: simTap(x, y); return true;
    case MINI_FLAPPY: flyTap(x, y); return true;
    case MINI_MAZE: mazeTap(x, y); return true;
  }
  return false;
}

bool fpRenderPhase12(uint32_t now) {
  switch (fpGame) {
    case MINI_MEMORY: memRender(now); return true;
    case MINI_SIMON: simRender(now); return true;
    case MINI_FLAPPY: flyRender(now); return true;
    case MINI_MAZE: mazeRender(now); return true;
  }
  return false;
}

// ===========================================================================
// Phase 13: the room. The free MY ROOM scenery draws a wall and a wooden floor
// instead of the landscape, with the furniture the player put out: two pieces
// on the wall, two standing at the back, a rug under the creature, and the
// wallpaper. The rules live in Pet (buyFurn / placeFurn).
// ===========================================================================

#define ROOM_WALL_Y 228               // where the wall meets the floor
#define ROOM_WALL_LX 150             // clear of the step plate and the map button
#define ROOM_WALL_RX 316
#define ROOM_BACK_LX 122
#define ROOM_BACK_RX 344

void drawRoom(bool night) {
  uint16_t wall = C565(0xf4, 0xe8, 0xd0), accent = C565(0xe6, 0xd2, 0xb0);
  if (pet.wallpaper == FURN_PAPER_BLUE) { wall = C565(0xc4, 0xdc, 0xf4); accent = C565(0xa8, 0xc8, 0xec); }
  else if (pet.wallpaper == FURN_PAPER_PINK) { wall = C565(0xf8, 0xd4, 0xdc); accent = C565(0xf0, 0xb8, 0xc8); }
  else if (pet.wallpaper == FURN_PAPER_MINT) { wall = C565(0xd0, 0xf0, 0xe0); accent = C565(0xb4, 0xe2, 0xcc); }
  if (night) { wall = lerp565(wall, C565(0x20, 0x28, 0x48), 4, 8); accent = lerp565(accent, C565(0x20, 0x28, 0x48), 4, 8); }
  gfx->fillRect(0, 0, 466, ROOM_WALL_Y, wall);
  for (int x = 18; x < 466; x += 36) gfx->fillRect(x, 0, 10, ROOM_WALL_Y, accent);     // stripes
  gfx->fillRect(0, ROOM_WALL_Y - 10, 466, 10, night ? C565(0x50, 0x3c, 0x30) : C565(0xb0, 0x7a, 0x45));   // skirting
  uint16_t wood = night ? C565(0x5a, 0x40, 0x2c) : C565(0xc8, 0x9a, 0x60);
  gfx->fillRect(0, ROOM_WALL_Y, 466, 466 - ROOM_WALL_Y, wood);   // the floor runs to the bottom edge, behind the buttons
  for (int y = ROOM_WALL_Y + 14; y < 466; y += 16) gfx->drawFastHLine(0, y, 466, lerp565(wood, UI_INK, 1, 6));
  for (int k = 0; k < 30; k++) gfx->drawFastVLine((k * 83 + (k % 3) * 40) % 466, ROOM_WALL_Y + (k % 15) * 16, 16, lerp565(wood, UI_INK, 1, 6));
  if (pet.rugOn) {
    fpEllipse(CX, PET_GROUND - 2, 120, 16, C565(0xe8, 0x50, 0x3a));
    fpEllipse(CX, PET_GROUND - 2, 100, 11, C565(0xff, 0xcb, 0x05));
    fpEllipse(CX, PET_GROUND - 2, 82, 7, C565(0xe8, 0x50, 0x3a));
  }
  // on the wall
  const int8_t wallSpot[2] = { pet.furnWallL, pet.furnWallR };
  for (int k = 0; k < 2; k++) {
    if (wallSpot[k] < 0) continue;
    const char *const *m = SPR_FURN[wallSpot[k]];
    int cx = k ? ROOM_WALL_RX : ROOM_WALL_LX;
    if (wallSpot[k] == FURN_WINDOW && night) {             // the night outside
      drawMap(m, 16, cx - 24, 110, 3, false);
      gfx->fillRect(cx - 15, 116, 33, 25, C565(0x18, 0x20, 0x40));
      gfx->fillCircle(cx + 8, 124, 4, UI_WHITE);
    } else drawMap(m, 16, cx - 24, 110, 3, false);
  }
  // standing at the back
  const int8_t backSpot[2] = { pet.furnBackL, pet.furnBackR };
  for (int k = 0; k < 2; k++) {
    if (backSpot[k] < 0) continue;
    const char *const *m = SPR_FURN[backSpot[k]];
    int cx = k ? ROOM_BACK_RX : ROOM_BACK_LX;
    drawMap(m, 16, cx - 32, ROOM_WALL_Y + 18 - (mapBottomRow(m) + 1) * 4, 4, false);
    if (backSpot[k] == FURN_FIREPLACE) {                   // the fire flickers
      int f = (int)(millis() / 120) % 3;
      gfx->fillCircle(cx - 2 + f, ROOM_WALL_Y - 12, 5 + f, UI_BAR_WARN);
    }
  }
}

// ===========================================================================
// Phase 14: a livelier pet. Its wish floats in a thought cloud beside it, a
// birthday brings confetti for the day, and the Easter week and the summer
// festival dress the main screen. The rules live in Pet (wishTick / grantWish,
// claimBirthday, eventToday); family_test drives them.
// ===========================================================================

static bool mainSceneQuiet() {
  return !pet.isEgg() && !pet.sleeping && !pet.ceremony && !bathUntil && !sweepUntil && uiCurrentScreen() == SCR_MAIN;
}

void drawWish() {
  if (!pet.hasWish() || !mainSceneQuiet()) return;
  uint32_t now = millis();
  int bob = (int)(sinf(now * 0.003f) * 3);
  int cx = CX + 104, cy = 196 + bob;
  gfx->fillCircle(CX + 52, 250 + bob, 4, UI_WHITE);           // the little trail of a thought
  gfx->fillCircle(CX + 68, 232 + bob, 7, UI_WHITE);
  gfx->fillCircle(cx, cy, 27, UI_WHITE);
  gfx->drawCircle(cx, cy, 27, UI_INK);
  const char *const *ic = nullptr;
  switch (pet.wishKind) {
    case WISH_FOOD: ic = SPR_FOODS[pet.wishArg % FOOD_COUNT]; break;
    case WISH_PLAY: ic = SPR_DEC_BALL; break;
    case WISH_PARK: ic = SPR_PLACE_TREE; break;
    case WISH_BATH: ic = SPR_CARE_SOAP; break;
    case WISH_FISH: ic = SPR_PLACE_FISH; break;
    default: break;
  }
  if (ic) drawMap(ic, 16, cx - 16, cy - 16, 2, false);
  else drawMap(SPR_HEART, 32, cx - 16, cy - 16, 1, false);     // a cuddle
}

void drawBirthday() {
  uint8_t months = pet.birthdayMonths();
  if (!months || !mainSceneQuiet()) return;
  uint32_t now = millis();
  static const uint16_t COL[5] = { C565(0xe8, 0x50, 0x3a), C565(0x4f, 0x93, 0xc4), C565(0xff, 0xcb, 0x05), C565(0x58, 0xb8, 0x68), C565(0xc0, 0x70, 0xe0) };
  for (int i = 0; i < 28; i++) {                              // confetti
    int x = (i * 67 + (int)(sinf(now * 0.002f + i) * 10)) % 466;
    int y = 104 + (i * 41 + (int)(now / 18)) % 200;
    gfx->fillRect(x, y, 4, 6, COL[i % 5]);
  }
  char b[24];
  snprintf(b, sizeof(b), T(S_BIRTHDAY_FMT), (unsigned)months);
  int w = uiTextWidth(UIF_SMALL, b) + 56;
  gfx->fillRoundRect(CX - w / 2, 108, w, 34, 14, UI_WHITE);
  gfx->drawRoundRect(CX - w / 2, 108, w, 34, 14, UI_INK);
  drawMap(SPR_FOOD_CAKE, 16, CX - w / 2 + 8, 110, 2, false);
  uiText(UIF_SMALL, CX - w / 2 + 46, 132, b, UI_INK, 0);
}

void drawEvents() {
  if (pet.isEgg() || pet.sceneryPick == SCENERY_ROOM) return;
  EventId e = pet.eventToday();
  uint32_t now = millis();
  if (e == EVENT_EASTER) {                                    // eggs hidden in the grass
    static const int16_t EX[5] = { 70, 150, 318, 396, 230 };
    static const uint16_t EC[5] = { C565(0xf0, 0x8a, 0xa4), C565(0x7c, 0xc4, 0xea), C565(0xff, 0xd9, 0x5e), C565(0x8f, 0xd6, 0xb4), C565(0xc0, 0x90, 0xe8) };
    for (int i = 0; i < 4; i++) {
      int x = EX[i], y = PET_GROUND - 4 + (i % 2) * 4;
      fpEllipse(x, y, 7, 10, EC[i]);
      gfx->drawFastHLine(x - 6, y, 13, UI_WHITE);
    }
  } else if (e == EVENT_SUMMER) {                             // a string of lanterns, fireworks at night
    for (int x = 30; x < 436; x += 4) {
      float t = (x - 30) / 406.0f;
      gfx->fillRect(x, 112 + (int)(sinf(t * 3.14159f) * 22), 3, 2, UI_INK);
    }
    static const uint16_t LC[3] = { C565(0xe8, 0x50, 0x3a), C565(0xff, 0xcb, 0x05), C565(0xf0, 0x8a, 0xa4) };
    for (int k = 0; k < 9; k++) {
      int x = 60 + k * 43;
      float t = (x - 30) / 406.0f;
      int y = 120 + (int)(sinf(t * 3.14159f) * 22);
      gfx->fillRoundRect(x - 7, y, 14, 18, 5, LC[k % 3]);
      gfx->fillRect(x - 3, y - 2, 7, 3, UI_INK);
    }
    if (gNight) {
      uint32_t ph = now % 2400;
      if (ph < 900) {
        int fx = 110 + (int)((now / 2400) * 97 % 250), fy = 170 + (int)((now / 2400) * 53 % 40);
        int r = (int)(ph / 12);
        for (int a = 0; a < 12; a++) {
          float ang = a * 0.5236f;
          gfx->fillCircle(fx + (int)(cosf(ang) * r), fy + (int)(sinf(ang) * r), 2, LC[a % 3]);
        }
      }
    }
  }
}

// ===========================================================================
// Phase 15: the games menu as a grid of six categories, and eight more games.
// BALLOON trains STRENGTH, SHAKE trains SPEED, CATCH and BALANCE train DEFENCE;
// the type QUIZ, the SLIDE puzzle, BUBBLES and DRAW are for joy and bond.
// ===========================================================================

// ---------- the games menu: six tiles, then a list ----------

#define GM_TILE_W 148
#define GM_TILE_H 70
#define GM_TILE_X(c) ((c) ? CX + 4 : CX - 152)
#define GM_TILE_Y(r) (PANEL_Y + 56 + (r) * 80)
#define GL_ROW_Y(i) (PANEL_Y + 56 + (i) * 50)
#define GL_ROW_H 44
// a category's list: two columns of four tiles
#define FM_W ((PANEL_W - 34) / 2)
#define FM_H 58
#define FM_X(i) (PANEL_X + 14 + ((i) % 2) * (FM_W + 6))
#define FM_Y(i) (PANEL_Y + 54 + ((i) / 2) * 62)
static_assert(FM_Y(FPM_ROWS - 1) + FM_H <= PANEL_Y + 302, "four rows of games must stay inside the panel");
static_assert(GL_ROW_Y(4) + GL_ROW_H <= PANEL_Y + 300, "five game rows must stay off the round edge");

static const char *const *catIconOf(uint8_t c) {
  static const char *const *const I[FP_CAT_COUNT] = { SPR_CAT_STRENGTH, SPR_CAT_SPEED, SPR_CAT_DEFENCE, SPR_CAT_BRAIN, SPR_CAT_FUN, SPR_CAT_ARCADE };
  return I[c % FP_CAT_COUNT];
}

void renderGamesGrid() {
  drawPanelBase();
  uiTextFit(UIF_MID, CX, PANEL_Y + 36, T(S_GAMES), UI_INK, 1, PANEL_W - 80);
  const uint8_t cur[3] = { pet.trAtk, pet.trSpe, pet.trDef };
  const uint8_t cap[3] = { pet.trMaxAtk(), pet.trMaxSpe(), pet.trMaxDef() };
  for (int c = 0; c < FP_CAT_COUNT; c++) {
    int x = GM_TILE_X(c % 2), y = GM_TILE_Y(c / 2);
    gfx->fillRoundRect(x, y, GM_TILE_W, GM_TILE_H, 14, UI_BG_DAY);
    gfx->drawRoundRect(x, y, GM_TILE_W, GM_TILE_H, 14, UI_INK);
    drawMap(catIconOf(c), 16, x + 8, y + 8, 2, false);
    uiTextFit(UIF_SMALL, x + 46, y + 30, T(fpCatTitle(c)), UI_INK, 0, GM_TILE_W - 52);
    if (c < 3) {                                           // the stat it trains, and how far along
      uint8_t pct = trainPct(cur[c], cap[c]);
      int bx = x + 46, bw = GM_TILE_W - 58, by = y + 44;
      gfx->fillRoundRect(bx, by, bw, 10, 4, UI_TRACK_TEXT);
      int fw = (bw - 4) * pct / 100;
      if (fw > 0) gfx->fillRoundRect(bx + 2, by + 2, fw, 6, 3, pct >= 100 ? UI_BAR_OK : UI_BAR_WARN);
    }
  }
  gfx->flush();
}

void gamesGridTap(int16_t x, int16_t y) {
  if (!inPanel(x, y)) { trainOpen = false; return; }      // outside: back to the pet
  for (int c = 0; c < FP_CAT_COUNT; c++) {
    int tx = GM_TILE_X(c % 2), ty = GM_TILE_Y(c / 2);
    if (x < tx || x > tx + GM_TILE_W || y < ty || y > ty + GM_TILE_H) continue;
    sfxPlay(SFX_TAP);
    trainOpen = false;
    fpMenuCat = (uint8_t)(c + 1);
    return;
  }
}

void renderFunMenu() {
  uint8_t c = (fpMenuCat - 1) % FP_CAT_COUNT;
  drawPanelBase();
  drawMap(catIconOf(c), 16, PANEL_X + 22, PANEL_Y + 14, 2, false);
  uiTextFit(UIF_MID, CX + 10, PANEL_Y + 38, T(fpCatTitle(c)), UI_INK, 1, PANEL_W - 110);
  for (int i = 0; i < FPM_ROWS; i++) {
    uint8_t e = FP_CATS[c][i];
    if (e == FP_G_NONE || fpEntryHidden(e)) continue;
    const int x = FM_X(i), y = FM_Y(i);
    gfx->fillRoundRect(x, y, FM_W, FM_H, 12, UI_BG_DAY);
    gfx->drawRoundRect(x, y, FM_W, FM_H, 12, UI_INK);
    uiTextFit(UIF_SMALL, x + FM_W / 2, uiMidY(UIF_SMALL, y + 4, 30), T(fpEntryName(e)), UI_INK, 1, FM_W - 12);
    char rec[24];
    if (e == FP_G_PRIZES) snprintf(rec, sizeof(rec), "%u %s", (unsigned)pet.tickets, T(S_TICKETS));
    else if (e == FP_G_BOARD) rec[0] = 0;
    else snprintf(rec, sizeof(rec), T(S_REC_FMT), fpEntryRecord(e));
    uiTextFit(UIF_TINY, x + FM_W / 2, uiMidY(UIF_TINY, y + 32, 22), rec, UI_TRACK_TEXT, 1, FM_W - 12);
  }
  gfx->flush();
}

// ---------- the arcade: the prize counter and the weekly records (phase 26) ----------

static const char *const *prizeIcon(uint8_t p) {
  return p == PRIZE_CAP ? SPR_HAT_ARCADE : p == PRIZE_VISOR ? SPR_HAT_VISOR : p == PRIZE_CABINET ? SPR_DEC_CABINET
       : p == PRIZE_CAPSULE ? SPR_DEC_GIFT : SPR_FOODS[FOOD_CAKE];
}
static StrId prizeName(uint8_t p) {
  return p == PRIZE_CAP ? S_HAT_ARCADE : p == PRIZE_VISOR ? S_HAT_VISOR : p == PRIZE_CABINET ? S_DEC_CABINET
       : p == PRIZE_CAPSULE ? S_CAPSULE : S_FOOD_CAKE;
}
#define BOARD_ROWS 4      // a fifth row would sit on the page arrows
// five prizes under a title and the tickets: tighter rows, clear of the round edge
#define PRIZE_ROW_Y(i) (PANEL_Y + 72 + (i) * 44)
#define PRIZE_ROW_H 40
static_assert(PRIZE_ROW_Y(PRIZE_COUNT - 1) + PRIZE_ROW_H <= PANEL_Y + 300, "the prizes must stay off the round edge");

static void renderPrizes() {
  drawPanelBase();
  uiTextFit(UIF_MID, CX, PANEL_Y + 34, T(S_PRIZES), UI_INK, 1, PANEL_W - 80);
  char t[24];
  snprintf(t, sizeof(t), "%u %s", (unsigned)pet.tickets, T(S_TICKETS));
  uiTextFit(UIF_SMALL, CX, PANEL_Y + 62, t, C565(0x4f, 0x93, 0xc4), 1, PANEL_W - 80);
  for (uint8_t p = 0; p < PRIZE_COUNT; p++) {
    int y = PRIZE_ROW_Y(p);
    bool owned = pet.prizeOwned(p), can = pet.tickets >= Pet::prizePrice(p);
    gfx->fillRoundRect(PANEL_X + 14, y, PANEL_W - 28, PRIZE_ROW_H, 12, owned ? lerp565(UI_BAR_OK, UI_WHITE, 5, 8) : UI_BG_DAY);
    gfx->drawRoundRect(PANEL_X + 14, y, PANEL_W - 28, PRIZE_ROW_H, 12, UI_INK);
    drawMap(prizeIcon(p), 16, PANEL_X + 22, y + 4, 2, false);
    uiTextFit(UIF_SMALL, PANEL_X + 62, uiMidY(UIF_SMALL, y, PRIZE_ROW_H), T(prizeName(p)), UI_INK, 0, 170);
    char pr[12];
    if (owned) snprintf(pr, sizeof(pr), "%s", T(S_OWNED));
    else snprintf(pr, sizeof(pr), "%u", (unsigned)Pet::prizePrice(p));
    uiTextFit(UIF_SMALL, PANEL_X + PANEL_W - 28, uiMidY(UIF_SMALL, y, PRIZE_ROW_H), pr, owned ? UI_BAR_OK : can ? UI_INK : UI_BAR_BAD, 2, 90);
  }
  drawFpToast();
  gfx->flush();
}

static void renderBoard() {
  drawPanelBase();
  uiTextFit(UIF_MID, CX, PANEL_Y + 34, T(S_RECORDS), UI_INK, 1, PANEL_W - 80);
  const int colW = PANEL_X + PANEL_W - 104, colB = PANEL_X + PANEL_W - 48;
  uiTextFit(UIF_TINY, colW, PANEL_Y + 62, T(S_WEEK), UI_TRACK_TEXT, 1, 60);
  uiTextFit(UIF_TINY, colB, PANEL_Y + 62, T(S_BEST), UI_TRACK_TEXT, 1, 60);
  static const uint16_t BC[4] = { 0, C565(0xc0, 0x80, 0x40), C565(0x90, 0x98, 0xa4), C565(0xe0, 0xa8, 0x00) };
  for (int i = 0; i < BOARD_ROWS; i++) {
    int g = boardPage * BOARD_ROWS + i;
    if (g >= MINI_COUNT) break;
    int y = GL_ROW_Y(i) + 18;
    gfx->fillRoundRect(PANEL_X + 14, y, PANEL_W - 28, GL_ROW_H, 12, UI_BG_DAY);
    gfx->drawRoundRect(PANEL_X + 14, y, PANEL_W - 28, GL_ROW_H, 12, UI_INK);
    uint8_t tier = Pet::badgeTier((uint8_t)g, pet.miniHi[g]);
    if (tier) { gfx->fillCircle(PANEL_X + 32, y + GL_ROW_H / 2, 8, BC[tier]); gfx->drawCircle(PANEL_X + 32, y + GL_ROW_H / 2, 8, UI_INK); }
    else gfx->drawCircle(PANEL_X + 32, y + GL_ROW_H / 2, 8, UI_TRACK_TEXT);
    uiTextFit(UIF_SMALL, PANEL_X + 48, uiMidY(UIF_SMALL, y, GL_ROW_H), (g == MINI_RUN && !pet.miniHi[g]) ? "???" : T(fpTitle((uint8_t)g)), UI_INK, 0, colW - PANEL_X - 90);
    char w[8], b[8];
    snprintf(w, sizeof(w), "%u", (unsigned)pet.weekHi[g]);
    snprintf(b, sizeof(b), "%u", (unsigned)pet.miniHi[g]);
    bool star = pet.beatThisWeek((uint8_t)g);
    uiText(UIF_SMALL, colW, uiMidY(UIF_SMALL, y, GL_ROW_H), w, star ? UI_BAR_WARN : UI_INK, 1);
    uiText(UIF_SMALL, colB, uiMidY(UIF_SMALL, y, GL_ROW_H), b, UI_INK, 1);
    if (star) {                                            // a new record this week
      int sx = colW - 26, sy = y + GL_ROW_H / 2;
      gfx->fillTriangle(sx, sy - 7, sx - 6, sy + 5, sx + 6, sy + 5, UI_BAR_WARN);
      gfx->fillTriangle(sx, sy + 9, sx - 6, sy - 3, sx + 6, sy - 3, UI_BAR_WARN);
    }
  }
  drawPageNav(boardPage, (MINI_COUNT + BOARD_ROWS - 1) / BOARD_ROWS);
  gfx->flush();
}

void renderArcade() { if (arcadeView == 1) renderPrizes(); else renderBoard(); }

void arcadeTap(int16_t x, int16_t y) {
  if (arcadeView == 2) {                     // the arrows first: a near miss turns the page
    uint8_t pages = (MINI_COUNT + BOARD_ROWS - 1) / BOARD_ROWS;
    int nav = pageNavHit(x, y, pages);
    if (nav) { boardPage = (uint8_t)((boardPage + pages + nav) % pages); sfxPlay(SFX_TAP); return; }
  }
  if (!inPanel(x, y)) { arcadeView = 0; fpMenuCat = FP_CAT_ARCADE + 1; return; }   // outside: back to the Arcade list
  if (arcadeView == 2) {
    return;
  }
  for (uint8_t p = 0; p < PRIZE_COUNT; p++) {
    int ry = PRIZE_ROW_Y(p);
    if (x < PANEL_X + 14 || x > PANEL_X + PANEL_W - 14 || y < ry || y > ry + PRIZE_ROW_H) continue;
    uint8_t r = pet.winPrize(p);
    if (r == PRZ_OK) {
      sfxPlay(SFX_MEDAL);
      fpShowToast(S_PRIZE_WON, UI_BAR_OK);
      if (p == PRIZE_CAP) pet.wearHat(HAT_ARCADE);          // a new hat goes straight on
      else if (p == PRIZE_VISOR) pet.wearHat(HAT_VISOR);
    } else {
      sfxPlay(SFX_DENY);
      fpShowToast(r == PRZ_NO_TICKETS ? S_NO_TICKETS : S_OWNED, UI_BAR_BAD);
    }
    return;
  }
}

// -1 = outside the panel, -2 = inside but on no game, else the entry
int funMenuHit(int16_t x, int16_t y) {
  if (!inPanel(x, y)) return -1;
  uint8_t c = (fpMenuCat - 1) % FP_CAT_COUNT;
  for (int i = 0; i < FPM_ROWS; i++) {
    if (FP_CATS[c][i] == FP_G_NONE || fpEntryHidden(FP_CATS[c][i])) continue;
    if (x >= FM_X(i) && x <= FM_X(i) + FM_W && y >= FM_Y(i) && y <= FM_Y(i) + FM_H) return FP_CATS[c][i];
  }
  return -2;
}

// ---------- balloon pop: pop the balloons, not the bombs ----------

#define BAL_MAX 8
#define BAL_GAME_MS 30000UL
struct Balloon { float x, y, v; uint8_t col; bool bomb, alive; };
Balloon bal[BAL_MAX];
uint32_t balSpawnAt = 0, balLastMs = 0;
static const uint16_t BAL_COL[4] = { C565(0xe8, 0x50, 0x3a), C565(0x4f, 0x93, 0xc4), C565(0xff, 0xcb, 0x05), C565(0x58, 0xb8, 0x68) };

void balloonStart() {
  for (int i = 0; i < BAL_MAX; i++) bal[i].alive = false;
  uint32_t now = millis();
  balSpawnAt = now + 300; balLastMs = now;
  fpEndAt = now + BAL_GAME_MS;
}

static void balloonTap(int16_t x, int16_t y) {
  for (int i = 0; i < BAL_MAX; i++) {
    if (!bal[i].alive) continue;
    float dx = x - bal[i].x, dy = y - bal[i].y;
    if (dx * dx + dy * dy > 30 * 30) continue;
    bal[i].alive = false;
    if (bal[i].bomb) fpLoseLife(MINI_BALLOON);
    else fpPoint(1);
    return;
  }
}

static void balloonRender(uint32_t now) {
  if (fpReached(now, fpEndAt)) { fpFinish(MINI_BALLOON); return; }
  uint32_t dt = now - balLastMs; if (dt > 60) dt = 60; balLastMs = now;
  if (fpReached(now, balSpawnAt)) {
    for (int i = 0; i < BAL_MAX; i++) if (!bal[i].alive) {
      bal[i] = { (float)(110 + random(246)), 400.0f, 0.06f + fpScore * 0.002f + random(30) / 1000.0f, (uint8_t)random(4), random(100) < 18 + (fpScore > 40 ? 14 : fpScore / 3), true };
      break;
    }
    balSpawnAt = now + 650 - (fpScore > 40 ? 300 : fpScore * 7);
  }
  drawGameScene();
  for (int i = 0; i < BAL_MAX; i++) {
    if (!bal[i].alive) continue;
    bal[i].y -= bal[i].v * dt;
    if (bal[i].y < 96) { bal[i].alive = false; continue; }   // floated away
    int x = (int)bal[i].x, y = (int)bal[i].y;
    if (bal[i].bomb) {
      gfx->fillCircle(x, y, 20, UI_INK);
      gfx->fillCircle(x - 7, y - 7, 4, C565(0x78, 0x7e, 0x8c));
      gfx->drawLine(x + 10, y - 16, x + 16, y - 26, C565(0xb0, 0x7a, 0x45));
      if ((now / 120) % 2) gfx->fillCircle(x + 16, y - 27, 4, UI_BAR_WARN);
    } else {
      fpEllipse(x, y, 20, 25, BAL_COL[bal[i].col]);
      gfx->fillCircle(x - 7, y - 9, 4, UI_WHITE);
      gfx->drawLine(x, y + 25, x + (int)(sinf(now * 0.006f + i) * 5), y + 50, UI_INK);
    }
  }
  fpHeader(MINI_BALLOON, S_BALLOON_HINT);
  fpTimeBar(now, fpEndAt, BAL_GAME_MS, 386);
  gfx->flush();
}

// ---------- shake race: shake the ball (or tap fast) to win the race ----------

#define RACE_LEN 100.0f
float raceMe = 0, raceRival = 0, raceRivalV = 0;
int16_t raceRivalDex = 19;
float raceLastMag = 1.0f;
uint32_t raceLastMs = 0, raceWaitUntil = 0;

static void raceNew(uint32_t now) {
  raceMe = 0; raceRival = 0;
  raceRivalV = 0.010f + fpScore * 0.0015f;                 // each rival a little quicker
  if (raceRivalV > 0.028f) raceRivalV = 0.028f;            // ...up to a pace a fast shaker can beat
  int16_t d = 0;
  for (int t = 0; t < 40 && !d; t++) { int16_t c = (int16_t)(1 + random(DEX_COUNT)); if (regionAvailable(regionOfDex(c)) && thumbs.get(c)) d = c; }
  raceRivalDex = d ? d : 19;
  raceWaitUntil = now + 1200;                              // ready... go
  raceLastMs = now;
}

void shakeStart() { raceNew(millis()); }

static void shakeTap(int16_t, int16_t) { if (!fpReached(millis(), raceWaitUntil)) return; raceMe += 2.2f; sfxPlay(SFX_TAP); }

static void shakeRender(uint32_t now) {
  uint32_t dt = now - raceLastMs; if (dt > 60) dt = 60; raceLastMs = now;
  bool go = fpReached(now, raceWaitUntil);
  if (go) {
    float mag = sqrtf(gAccX * gAccX + gAccY * gAccY + gAccZ * gAccZ);
    if (gAccFresh && fabsf(mag - raceLastMag) > 0.35f) raceMe += fabsf(mag - raceLastMag) * 2.0f;   // a shake
    raceLastMag = mag;
    raceRival += raceRivalV * dt;
    if (raceMe >= RACE_LEN) { fpPoint(1); sfxPlay(SFX_MEDAL); raceNew(now); }
    else if (raceRival >= RACE_LEN) { fpLoseLife(MINI_SHAKE); if (fpOverUntil) return; raceNew(now); }
  }
  drawGameScene();
  for (int lane = 0; lane < 2; lane++) {                   // two lanes and a finish line
    int y = 200 + lane * 90;
    gfx->fillRect(60, y + 30, 346, 4, lerp565(UI_WHITE, UI_INK, 2, 8));
  }
  for (int k = 0; k < 6; k++) gfx->fillRect(394, 170 + k * 22, 8, 11, (k % 2) ? UI_INK : UI_WHITE);
  int mx = 70 + (int)(raceMe / RACE_LEN * 320), rx = 70 + (int)(raceRival / RACE_LEN * 320);
  fpThumb(pet.isEgg() ? 16 : pet.speciesId, mx, 210, 1, false);
  fpThumb(raceRivalDex, rx, 300, 1, false);
  if (!go) uiText(UIF_BIG, CX, 150, (raceWaitUntil - now) > 600 ? "3, 2..." : "GO!", fpInk(), 1);
  fpHeader(MINI_SHAKE, S_SHAKE_HINT);
  gfx->flush();
}

// ---------- catch: move the ball under the falling Pokemon, dodge Voltorb ----------

#define CT_MAX 5
#define CT_GAME_MS 45000UL
struct Faller { float x, y, v; int16_t dex; bool bad, alive; };
Faller ct[CT_MAX];
float ctBallX = CX;
uint32_t ctSpawnAt = 0, ctLastMs = 0;

void catchStart() {
  for (int i = 0; i < CT_MAX; i++) ct[i].alive = false;
  uint32_t now = millis();
  ctBallX = CX; ctSpawnAt = now + 500; ctLastMs = now;
  fpEndAt = now + CT_GAME_MS;
}

static void catchTap(int16_t x, int16_t) { ctBallX = x; }

static void catchRender(uint32_t now) {
  if (fpReached(now, fpEndAt)) { fpFinish(MINI_CATCH); return; }
  uint32_t dt = now - ctLastMs; if (dt > 60) dt = 60; ctLastMs = now;
  // steer: a held finger, or the tilt
  if (wasPressed) ctBallX += (tXl - ctBallX) * 0.25f;
  else if (gAccFresh) ctBallX += -tiltX() * 0.9f * dt;
  if (ctBallX < 90) ctBallX = 90;
  if (ctBallX > 376) ctBallX = 376;
  if (fpReached(now, ctSpawnAt)) {
    for (int i = 0; i < CT_MAX; i++) if (!ct[i].alive) {
      bool bad = random(100) < 22 + (fpScore > 39 ? 13 : fpScore / 3);
      int16_t d = DEX_MAGIKARP;
      if (!bad) for (int t = 0; t < 30; t++) { int16_t c = (int16_t)(1 + random(DEX_COUNT)); if (regionAvailable(regionOfDex(c)) && thumbs.get(c)) { d = c; break; } }
      ct[i] = { (float)(100 + random(266)), 100.0f, 0.08f + fpScore * 0.003f, bad ? (int16_t)FP_DEX_VOLTORB : d, bad, true };
      break;
    }
    ctSpawnAt = now + 900 - (fpScore > 30 ? 450 : fpScore * 15);
  }
  drawGameScene();
  for (int i = 0; i < CT_MAX; i++) {
    if (!ct[i].alive) continue;
    ct[i].y += ct[i].v * dt;
    if (ct[i].y > 330 && fabsf(ct[i].x - ctBallX) < 36) {   // in the ball
      ct[i].alive = false;
      if (ct[i].bad) fpLoseLife(MINI_CATCH); else fpPoint(1);
      if (fpOverUntil) return;
      continue;
    }
    if (ct[i].y > 380) { ct[i].alive = false; continue; }
    fpThumb(ct[i].dex, (int)ct[i].x, (int)ct[i].y, 1, false);
  }
  int bx = (int)ctBallX;                                   // the Poke Ball
  gfx->fillCircle(bx, 352, 26, UI_WHITE);
  gfx->fillRect(bx - 26, 326, 53, 26, UI_BAR_BAD);
  gfx->drawCircle(bx, 352, 26, UI_INK);
  gfx->drawFastHLine(bx - 26, 352, 53, UI_INK);
  gfx->fillCircle(bx, 352, 7, UI_WHITE);
  gfx->drawCircle(bx, 352, 7, UI_INK);
  fpHeader(MINI_CATCH, S_CATCH_HINT);
  fpTimeBar(now, fpEndAt, CT_GAME_MS, 388);
  gfx->flush();
}

// ---------- balance: keep the berry on the seesaw ----------

// Physics in seconds, in small steps, so the frame rate changes nothing. The berry's place runs -1..1
// along the board; tilting gives up to 0.42 /s^2 of pull. The wind starts as a breeze and grows with
// the score, but always stays weaker than a full tilt (0.30 at most), so it can always be beaten.
float blAngle = 0, blPos = 0, blVel = 0, blWind = 0, blWindTo = 0;
uint32_t blLastMs = 0, blSecondAt = 0, blWindAt = 0;
#define BL_G 1.25f

static float blWindMax() { float w = 0.06f + fpScore * 0.006f; return w > 0.30f ? 0.30f : w; }
static void balanceReset(uint32_t now) { blAngle = 0; blPos = 0; blVel = 0; blWind = 0; blWindTo = 0; blLastMs = now; blSecondAt = now + 1000; blWindAt = now + 2500; }
void balanceStart() { balanceReset(millis()); }
static void balanceTap(int16_t, int16_t) {}

static void balanceRender(uint32_t now) {
  uint32_t dt = now - blLastMs; if (dt > 100) dt = 100; blLastMs = now;
  float target = 0;                                        // the board follows the tilt, or the finger's side
  if (wasPressed) target = (tXl - CX) / 150.0f * 0.35f;
  else if (gAccFresh) target = -tiltX() * 0.9f;
  if (target > 0.35f) target = 0.35f;
  if (target < -0.35f) target = -0.35f;
  if (fpReached(now, blWindAt)) {                          // a new gust, eased in
    const float m = blWindMax();
    blWindTo = (random(2001) - 1000) / 1000.0f * m;
    blWindAt = now + (fpScore < 20 ? 3000 : 2000) + random(2000);
  }
  for (uint32_t left = dt; left; ) {
    const uint32_t step = left > 20 ? 20 : left; left -= step;
    const float h = step / 1000.0f;
    blAngle += (target - blAngle) * (h * 8.0f > 1 ? 1 : h * 8.0f);
    blWind += (blWindTo - blWind) * h * 1.5f;
    blVel += (sinf(blAngle) * BL_G + blWind) * h;
    blVel -= blVel * 0.6f * h;                             // a little rolling friction
    blPos += blVel * h;
  }
  if (fabsf(blPos) > 1.0f) {                               // it rolled off
    fpLoseLife(MINI_BALANCE);
    if (fpOverUntil) return;
    balanceReset(now);
  } else if (fpReached(now, blSecondAt)) { blSecondAt = now + 1000; fpPoint(1); }
  drawGameScene();
  int px = CX, py = 300, half = 150;
  float ca = cosf(blAngle), sa = sinf(blAngle);
  int x0 = px - (int)(half * ca), y0 = py - (int)(half * sa), x1 = px + (int)(half * ca), y1 = py + (int)(half * sa);
  gfx->fillTriangle(px, py, px - 22, py + 50, px + 22, py + 50, C565(0x7e, 0x55, 0x30));
  for (int t = -3; t <= 3; t++) gfx->drawLine(x0, y0 + t, x1, y1 + t, C565(0xb0, 0x7a, 0x45));
  int bx = px + (int)(blPos * half * ca), by = py + (int)(blPos * half * sa) - 18;
  gfx->fillCircle(bx, by, 14, UI_BAR_BAD);
  gfx->drawCircle(bx, by, 14, UI_INK);
  gfx->fillCircle(bx - 4, by - 5, 3, UI_WHITE);
  if (fabsf(blWind) > 0.03f) {                             // the wind, shown as an arrow over the board
    const int dir = blWind > 0 ? 1 : -1, len = 20 + (int)(fabsf(blWind) * 140);
    const int wy = 200 + (int)(sinf(now * 0.004f) * 3);
    gfx->drawFastHLine(CX - dir * len / 2, wy, len, fpInk());
    gfx->drawLine(CX + dir * len / 2, wy, CX + dir * (len / 2 - 8), wy - 6, fpInk());
    gfx->drawLine(CX + dir * len / 2, wy, CX + dir * (len / 2 - 8), wy + 6, fpInk());
  }
  fpHeader(MINI_BALANCE, S_BALANCE_HINT);
  gfx->flush();
}

// ---------- the type quiz ----------

uint8_t tqAtk = 0, tqDef = 0, tqRight = 0, tqQ = 0;
int8_t tqPicked = -1;
uint32_t tqNextAt = 0;
static const uint16_t TQ_VAL[4] = { 200, 100, 50, 0 };
static const char *const TQ_LABEL[4] = { "x2", "x1", "x1/2", "x0" };
#define TQ_QUESTIONS 10
#define TQ_BTN_W 78
#define TQ_BTN_X(i) (CX - 166 + (i) * 84)
#define TQ_BTN_Y 300

static void tqNew() {
  for (int t = 0; t < 30; t++) {                           // mostly the interesting ones
    tqAtk = (uint8_t)random(TYPE_COUNT); tqDef = (uint8_t)random(TYPE_COUNT);
    if (TYPE_FX[tqAtk][tqDef] != 10 || random(3) == 0) break;
  }
  uint16_t v = typeEffPct(tqAtk, tqDef, 255);
  tqRight = v >= 200 ? 0 : v >= 100 ? 1 : v > 0 ? 2 : 3;
  tqPicked = -1;
}

void quizStartGame() { tqQ = 0; tqNew(); }

static void typeQuizTap(int16_t x, int16_t y) {
  if (tqPicked >= 0 || y < TQ_BTN_Y || y > TQ_BTN_Y + 56) return;
  for (int i = 0; i < 4; i++) {
    if (x < TQ_BTN_X(i) || x > TQ_BTN_X(i) + TQ_BTN_W) continue;
    tqPicked = (int8_t)i;
    if (i == tqRight) fpPoint(1); else sfxPlay(SFX_DENY);
    tqNextAt = millis() + (i == tqRight ? 600 : 1300);
    return;
  }
}

static void typeChip(int cx, int y, uint8_t t) {
  const char *n = typeName(t);
  int w = uiTextWidth(UIF_SMALL, n) + 24;
  gfx->fillRoundRect(cx - w / 2, y, w, 40, 12, TYPE_COL[t]);
  gfx->drawRoundRect(cx - w / 2, y, w, 40, 12, UI_INK);
  uiText(UIF_SMALL, cx, uiMidY(UIF_SMALL, y, 40), n, UI_WHITE, 1);
}

static void typeQuizRender(uint32_t now) {
  if (tqPicked >= 0 && fpReached(now, tqNextAt)) {
    if (++tqQ >= TQ_QUESTIONS) { fpFinish(MINI_QUIZ); return; }
    tqNew();
  }
  drawGameScene();
  fpHeader(MINI_QUIZ, S_QUIZ_HINT);
  typeChip(CX - 90, 160, tqAtk);
  uiText(UIF_BIG, CX, 194, ">", fpInk(), 1);
  typeChip(CX + 90, 160, tqDef);
  char n[12]; snprintf(n, sizeof(n), "%u/%u", (unsigned)(tqQ + 1), (unsigned)TQ_QUESTIONS);
  uiText(UIF_SMALL, CX, 250, n, fpInk(), 1);
  for (int i = 0; i < 4; i++) {
    uint16_t fill = UI_BG_DAY;
    if (tqPicked >= 0 && i == tqRight) fill = UI_BAR_OK;
    else if (tqPicked == i) fill = UI_BAR_BAD;
    gfx->fillRoundRect(TQ_BTN_X(i), TQ_BTN_Y, TQ_BTN_W, 56, 14, fill);
    gfx->drawRoundRect(TQ_BTN_X(i), TQ_BTN_Y, TQ_BTN_W, 56, 14, UI_INK);
    uiTextFit(UIF_MID, TQ_BTN_X(i) + TQ_BTN_W / 2, uiMidY(UIF_MID, TQ_BTN_Y, 56), TQ_LABEL[i], UI_INK, 1, TQ_BTN_W - 8);
  }
  (void)TQ_VAL;
  gfx->flush();
}

// ---------- slide puzzle ----------

#define SL_N 3
#define SL_CELL 80
#define SL_X0 (CX - SL_N * SL_CELL / 2)
#define SL_Y0 128
#define SL_GAME_MS 120000UL
uint8_t slTile[SL_N * SL_N];       // 0 = the gap
uint8_t slSolvedN = 0;             // puzzles solved this game: each is shuffled more
uint16_t slMoves = 0;

static void slShuffle() {
  for (int i = 0; i < SL_N * SL_N; i++) slTile[i] = (uint8_t)((i + 1) % (SL_N * SL_N));
  int gap = SL_N * SL_N - 1, last = -1;
  const int moves = 12 + slSolvedN * 16 > 80 ? 80 : 12 + slSolvedN * 16;   // 12 slides, then 28, 44... up to 80
  for (int k = 0; k < moves; k++) {                        // random legal slides: always solvable
    int opts[4], n = 0, gx = gap % SL_N, gy = gap / SL_N;
    if (gx > 0) opts[n++] = gap - 1;
    if (gx < SL_N - 1) opts[n++] = gap + 1;
    if (gy > 0) opts[n++] = gap - SL_N;
    if (gy < SL_N - 1) opts[n++] = gap + SL_N;
    int pick;
    do { pick = opts[random(n)]; } while (pick == last && n > 1);
    slTile[gap] = slTile[pick]; slTile[pick] = 0; last = gap; gap = pick;
  }
  int wrong = 0;                                           // a short shuffle can wander back home: then again
  for (int i = 0; i < SL_N * SL_N - 1; i++) if (slTile[i] != i + 1) wrong++;
  if (wrong < 3) { slShuffle(); return; }
  slMoves = 0;
}

void slideStart() { slSolvedN = 0; slShuffle(); fpEndAt = millis() + SL_GAME_MS; }

static bool slSolved() { for (int i = 0; i < SL_N * SL_N - 1; i++) if (slTile[i] != i + 1) return false; return true; }

static void slideTap(int16_t x, int16_t y) {
  int cx = (x - SL_X0) / SL_CELL, cy = (y - SL_Y0) / SL_CELL;
  if (x < SL_X0 || y < SL_Y0 || cx >= SL_N || cy >= SL_N) return;
  int i = cy * SL_N + cx;
  const int nb[4] = { i - 1, i + 1, i - SL_N, i + SL_N };
  for (int k = 0; k < 4; k++) {
    int j = nb[k];
    if (j < 0 || j >= SL_N * SL_N || slTile[j]) continue;
    if ((k == 0 && cx == 0) || (k == 1 && cx == SL_N - 1)) continue;
    slTile[j] = slTile[i]; slTile[i] = 0; slMoves++;
    sfxPlay(SFX_TAP);
    if (slSolved()) { fpPoint(5); sfxPlay(SFX_MEDAL); slSolvedN++; slShuffle(); }
    return;
  }
}

static void slideRender(uint32_t now) {
  if (fpReached(now, fpEndAt)) { fpFinish(MINI_SLIDE); return; }
  drawGameScene();
  fpHeader(MINI_SLIDE, S_SLIDE_HINT);
  static const uint16_t SC[8] = { C565(0xe8, 0x50, 0x3a), C565(0xf5, 0x86, 0x3d), C565(0xff, 0xcb, 0x05), C565(0x58, 0xb8, 0x68),
                                  C565(0x5f, 0xae, 0x8c), C565(0x4f, 0x93, 0xc4), C565(0x6f, 0x7c, 0xb8), C565(0xc0, 0x70, 0xe0) };
  for (int i = 0; i < SL_N * SL_N; i++) {
    int x = SL_X0 + (i % SL_N) * SL_CELL, y = SL_Y0 + (i / SL_N) * SL_CELL;
    if (!slTile[i]) { gfx->fillRoundRect(x + 3, y + 3, SL_CELL - 6, SL_CELL - 6, 12, lerp565(UI_BG_DAY, UI_INK, 1, 8)); continue; }
    gfx->fillRoundRect(x + 3, y + 3, SL_CELL - 6, SL_CELL - 6, 12, SC[(slTile[i] - 1) % 8]);
    gfx->drawRoundRect(x + 3, y + 3, SL_CELL - 6, SL_CELL - 6, 12, UI_INK);
    char n[3] = { (char)('0' + slTile[i]), 0, 0 };
    uiText(UIF_BIG, x + SL_CELL / 2, y + SL_CELL / 2 + 14, n, UI_WHITE, 1);
  }
  fpTimeBar(now, fpEndAt, SL_GAME_MS, 384);
  gfx->flush();
}

// ---------- bubbles: tap a group of two or more of one colour ----------

#define BB_COLS 7
#define BB_ROWS 6
#define BB_R 20
#define BB_X0 (CX - BB_COLS * 21)
#define BB_Y0 132
int8_t bbCell[BB_ROWS][BB_COLS];   // -1 empty, else a colour
static const uint16_t BB_COL[5] = { C565(0xe8, 0x50, 0x3a), C565(0x4f, 0x93, 0xc4), C565(0xff, 0xcb, 0x05), C565(0x58, 0xb8, 0x68), C565(0xb0, 0x68, 0xe0) };
uint8_t bbColours = 4;             // 4 on the first board, 5 (purple too) on every board after a clear

void bbFill() { for (int r = 0; r < BB_ROWS; r++) for (int c = 0; c < BB_COLS; c++) bbCell[r][c] = (int8_t)random(bbColours); }
void bubblesStart() { bbColours = 4; bbFill(); }

static int bbFlood(int r, int c, int8_t col, bool mark[BB_ROWS][BB_COLS]) {
  if (r < 0 || c < 0 || r >= BB_ROWS || c >= BB_COLS || mark[r][c] || bbCell[r][c] != col) return 0;
  mark[r][c] = true;
  return 1 + bbFlood(r + 1, c, col, mark) + bbFlood(r - 1, c, col, mark) + bbFlood(r, c + 1, col, mark) + bbFlood(r, c - 1, col, mark);
}

static bool bbAnyMove() {
  for (int r = 0; r < BB_ROWS; r++) for (int c = 0; c < BB_COLS; c++) {
    int8_t v = bbCell[r][c];
    if (v < 0) continue;
    if ((c + 1 < BB_COLS && bbCell[r][c + 1] == v) || (r + 1 < BB_ROWS && bbCell[r + 1][c] == v)) return true;
  }
  return false;
}

static void bubblesTap(int16_t x, int16_t y) {
  int c = (x - BB_X0) / (2 * 21), r = (y - BB_Y0) / (2 * 21);
  if (x < BB_X0 || y < BB_Y0 || c >= BB_COLS || r >= BB_ROWS || bbCell[r][c] < 0) return;
  bool mark[BB_ROWS][BB_COLS] = {};
  int n = bbFlood(r, c, bbCell[r][c], mark);
  if (n < 2) { sfxPlay(SFX_DENY); return; }
  for (int rr = 0; rr < BB_ROWS; rr++) for (int cc = 0; cc < BB_COLS; cc++) if (mark[rr][cc]) bbCell[rr][cc] = -1;
  for (int cc = 0; cc < BB_COLS; cc++) {                   // gravity: down
    int w = BB_ROWS - 1;
    for (int rr = BB_ROWS - 1; rr >= 0; rr--) if (bbCell[rr][cc] >= 0) { int8_t v = bbCell[rr][cc]; bbCell[rr][cc] = -1; bbCell[w--][cc] = v; }
  }
  int w = 0;                                               // empty columns close up to the left
  for (int cc = 0; cc < BB_COLS; cc++) {
    if (bbCell[BB_ROWS - 1][cc] < 0) continue;
    if (w != cc) for (int rr = 0; rr < BB_ROWS; rr++) { bbCell[rr][w] = bbCell[rr][cc]; bbCell[rr][cc] = -1; }
    w++;
  }
  fpPoint((uint8_t)(n * (n - 1) / 2 > 40 ? 40 : n * (n - 1) / 2));
  bool empty = true;
  for (int cc = 0; cc < BB_COLS; cc++) if (bbCell[BB_ROWS - 1][cc] >= 0) empty = false;
  if (empty) { fpPoint(20); bbColours = 5; bbFill(); }    // a clear board: a bonus and a harder one
  else if (!bbAnyMove()) fpFinish(MINI_BUBBLES);
}

static void bubblesRender(uint32_t) {
  drawGameScene();
  fpHeader(MINI_BUBBLES, S_BUBBLES_HINT);
  for (int r = 0; r < BB_ROWS; r++) for (int c = 0; c < BB_COLS; c++) {
    if (bbCell[r][c] < 0) continue;
    int x = BB_X0 + c * 42 + 21, y = BB_Y0 + r * 42 + 21;
    gfx->fillCircle(x, y, BB_R, BB_COL[bbCell[r][c]]);
    gfx->drawCircle(x, y, BB_R, UI_INK);
    gfx->fillCircle(x - 6, y - 7, 4, UI_WHITE);
  }
  gfx->flush();
}

// ---------- draw: finger painting, and the pet loves it ----------

#define DR_MAX 1600
#define DR_CX CX
#define DR_CY 236
#define DR_R 128
struct DrawDot { int16_t x, y; uint8_t col; };
DrawDot *drDots = nullptr;
uint16_t drN = 0;
uint8_t drCol = 0;
int16_t drLastX = -100, drLastY = -100;
static const uint16_t DR_PAL[6] = { C565(0x1b, 0x1b, 0x25), C565(0xe8, 0x50, 0x3a), C565(0xff, 0xcb, 0x05), C565(0x58, 0xb8, 0x68), C565(0x4f, 0x93, 0xc4), C565(0xc0, 0x70, 0xe0) };
#define DR_PAL_Y 384
#define DR_PAL_X(i) (CX - 150 + (i) * 40)
#define DR_DONE_X (CX + 96)

void drawStart() {
  if (!drDots) drDots = (DrawDot *)malloc(sizeof(DrawDot) * DR_MAX);   // ~10 KB, kept for next time
  drN = 0; drCol = 0; drLastX = drLastY = -100;
}

static void drawTap(int16_t x, int16_t y) {
  if (y >= DR_PAL_Y - 18 && y <= DR_PAL_Y + 18) {
    for (int i = 0; i < 6; i++) if (abs(x - DR_PAL_X(i)) <= 17) { drCol = (uint8_t)i; sfxPlay(SFX_TAP); return; }
    if (x >= DR_DONE_X - 10 && x <= DR_DONE_X + 70) {      // DONE: the pet admires it
      uint16_t s = drN / 20;
      fpScore = s > 60 ? 60 : s;
      fpFinish(MINI_DRAW);
    }
  }
}

static void drawRender(uint32_t) {
  if (wasPressed && drDots && drN < DR_MAX) {               // painting with a held finger
    int dx = tXl - DR_CX, dy = tYl - DR_CY;
    if (dx * dx + dy * dy < (DR_R - 6) * (DR_R - 6) && (abs(tXl - drLastX) + abs(tYl - drLastY) > 3)) {
      drDots[drN++] = { tXl, tYl, drCol };
      drLastX = tXl; drLastY = tYl;
    }
  } else { drLastX = drLastY = -100; }
  drawGameScene();
  gfx->fillCircle(DR_CX, DR_CY, DR_R, UI_WHITE);
  gfx->drawCircle(DR_CX, DR_CY, DR_R, UI_INK);
  for (uint16_t i = 0; i < drN; i++) gfx->fillCircle(drDots[i].x, drDots[i].y, 5, DR_PAL[drDots[i].col]);
  for (int i = 0; i < 6; i++) {
    gfx->fillCircle(DR_PAL_X(i), DR_PAL_Y, 15, DR_PAL[i]);
    gfx->drawCircle(DR_PAL_X(i), DR_PAL_Y, i == drCol ? 18 : 15, UI_INK);
  }
  gfx->fillRoundRect(DR_DONE_X - 10, DR_PAL_Y - 18, 80, 36, 12, UI_BAR_OK);
  gfx->drawRoundRect(DR_DONE_X - 10, DR_PAL_Y - 18, 80, 36, 12, UI_INK);
  uiTextFit(UIF_SMALL, DR_DONE_X + 30, uiMidY(UIF_SMALL, DR_PAL_Y - 18, 36), T(S_DRAW_DONE), UI_WHITE, 1, 72);
  uiTextFit(UIF_MID, CX, 60, T(S_GAME_DRAW), fpInk(), 1, 250);
  drawExitBtn();
  gfx->flush();
}

// ===========================================================================
// Phase 46: four more games. Their rules are pure functions in arcade.h, which
// arcade46_test drives; what is here is the screen, the touch and the tilt.
// ===========================================================================

// ---------- merge: slide the numbers together ----------

#define MGM_CELL 64
#define MGM_X0 (CX - 2 * MGM_CELL)
#define MGM_Y0 124
uint8_t mgmBoard[16];

void mergeStart() {
  memset(mgmBoard, 0, sizeof(mgmBoard));
  mergeSpawn(mgmBoard, (uint32_t)random(100000));
  mergeSpawn(mgmBoard, (uint32_t)random(100000));
}

// One swipe: dir 0 left, 1 right, 2 up, 3 down. Called from the touch code.
void mergeSwipe(uint8_t dir) {
  if (!fpOpen || fpGame != MINI_MERGE || fpOverUntil) return;
  bool moved = false;
  uint16_t pts = mergeSlide(mgmBoard, dir, &moved);
  if (!moved) { sfxPlay(SFX_DENY); return; }
  if (pts) fpPoint((uint8_t)(pts > 250 ? 250 : pts)); else sfxPlay(SFX_TAP);
  mergeSpawn(mgmBoard, (uint32_t)random(100000));
  if (!mergeCanMove(mgmBoard)) fpFinish(MINI_MERGE);
}

static void mergeTap(int16_t, int16_t) {}   // the board is steered by swipes

static void mergeRender(uint32_t) {
  drawGameScene();
  fpHeader(MINI_MERGE, S_MERGE_HINT);
  static const uint16_t MC[8] = { C565(0xe8, 0x50, 0x3a), C565(0xf5, 0x86, 0x3d), C565(0xe0, 0xa8, 0x00), C565(0x58, 0xb8, 0x68),
                                  C565(0x5f, 0xae, 0x8c), C565(0x4f, 0x93, 0xc4), C565(0x6f, 0x7c, 0xb8), C565(0xc0, 0x70, 0xe0) };
  gfx->fillRoundRect(MGM_X0 - 6, MGM_Y0 - 6, 4 * MGM_CELL + 12, 4 * MGM_CELL + 12, 16, lerp565(UI_BG_DAY, UI_INK, 1, 6));
  for (int i = 0; i < 16; i++) {
    int x = MGM_X0 + (i % 4) * MGM_CELL, y = MGM_Y0 + (i / 4) * MGM_CELL;
    uint8_t v = mgmBoard[i];
    if (!v) { gfx->fillRoundRect(x + 3, y + 3, MGM_CELL - 6, MGM_CELL - 6, 10, lerp565(UI_BG_DAY, UI_INK, 1, 10)); continue; }
    gfx->fillRoundRect(x + 3, y + 3, MGM_CELL - 6, MGM_CELL - 6, 10, MC[(v - 1) % 8]);
    gfx->drawRoundRect(x + 3, y + 3, MGM_CELL - 6, MGM_CELL - 6, 10, UI_INK);
    char n[4];
    snprintf(n, sizeof(n), "%u", (unsigned)v);
    uiText(v >= 10 ? UIF_MID : UIF_BIG, x + MGM_CELL / 2, y + MGM_CELL / 2 + (v >= 10 ? 10 : 14), n, UI_WHITE, 1);
  }
  gfx->flush();
}

// ---------- brick bash: a ball, a paddle and a round wall ----------

#define BRK_COLS 5
#define BRK_ROWS 4
#define BRK_W 52
#define BRK_H 18
#define BRK_X0 (CX - BRK_COLS * BRK_W / 2)
#define BRK_Y0 146
#define BRK_WALL_CY 240.0f
#define BRK_WALL_R 200.0f
#define BRK_CEIL 122.0f
#define BRK_PADY 372
#define BRK_PAD_HALF 40.0f
#define BRK_BALL 7.0f
bool brkAlive[BRK_ROWS][BRK_COLS];
uint8_t brkLeft = 0;
float brkX = CX, brkY = 340, brkVX = 0, brkVY = 0, brkPad = CX;
uint32_t brkLastMs = 0, brkServeAt = 0;
bool brkServing = true;

static float brkSpeed() {
  float s = 0.22f + fpScore * 0.0015f;
  return s > 0.36f ? 0.36f : s;
}

static void brkFill() {
  for (int r = 0; r < BRK_ROWS; r++) for (int c = 0; c < BRK_COLS; c++) brkAlive[r][c] = true;
  brkLeft = BRK_ROWS * BRK_COLS;
}

static void brkServe(uint32_t now) {
  brkServing = true;
  brkServeAt = now + 800;
  brkVX = brkVY = 0;
}

void brickStart() {
  uint32_t now = millis();
  brkFill();
  brkPad = CX;
  brkLastMs = now;
  brkServe(now);
}

static void brickTap(int16_t, int16_t) {}   // the paddle follows a held finger, or the tilt

static void brickRender(uint32_t now) {
  uint32_t dt = now - brkLastMs;
  if (dt > 100) dt = 100;                    // a frame is ~100 ms here; the small steps below keep it exact
  brkLastMs = now;
  if (wasPressed) brkPad += (tXl - brkPad) * 0.35f;
  else if (gAccFresh) brkPad += -gAccX * 0.9f * dt;
  if (brkPad < CX - 112) brkPad = CX - 112;
  if (brkPad > CX + 112) brkPad = CX + 112;
  if (brkServing) {                          // the ball sits on the paddle for a moment
    brkX = brkPad;
    brkY = BRK_PADY - BRK_BALL - 1;
    if (fpReached(now, brkServeAt)) {
      float a = ((int)random(41) - 20) * 0.0175f, s = brkSpeed();
      brkVX = s * sinf(a);
      brkVY = -s * cosf(a);
      brkServing = false;
    }
  } else {
    float spd = sqrtf(brkVX * brkVX + brkVY * brkVY);
    int n = (int)(spd * dt / 4.0f) + 1;      // small steps: no tunnelling through a brick
    float sdt = (float)dt / n;
    for (int k = 0; k < n && !brkServing; k++) {
      brkX += brkVX * sdt;
      brkY += brkVY * sdt;
      wallBounce(brkX, brkY, brkVX, brkVY, CX, BRK_WALL_CY, BRK_WALL_R, BRK_BALL);
      if (brkY < BRK_CEIL + BRK_BALL) { brkY = BRK_CEIL + BRK_BALL; brkVY = fabsf(brkVY); }
      if (paddleBounce(brkX, brkY, brkVX, brkVY, brkPad, BRK_PADY, BRK_PAD_HALF, BRK_BALL)) sfxPlay(SFX_TAP);
      for (int r = 0; r < BRK_ROWS; r++) for (int c = 0; c < BRK_COLS; c++) {
        if (!brkAlive[r][c]) continue;
        if (!rectBounce(brkX, brkY, brkVX, brkVY, BRK_BALL, BRK_X0 + c * BRK_W + 1, BRK_Y0 + r * (BRK_H + 4), BRK_W - 2, BRK_H)) continue;
        brkAlive[r][c] = false;
        brkLeft--;
        fpPoint(1);
        r = BRK_ROWS;                        // one brick per step
        break;
      }
      keepSlanted(brkVX, brkVY);
      if (brkLeft == 0) {                    // a clear wall: a bonus and a new, faster one
        fpPoint(5);
        sfxPlay(SFX_MEDAL);
        brkFill();
        brkServe(now);
      }
      if (!brkServing && brkY - BRK_BALL > BRK_PADY + 16) {   // it got past the paddle
        fpLoseLife(MINI_BRICK);
        if (fpOverUntil) return;
        brkServe(now);
      }
    }
  }
  drawGameScene();
  gfx->drawCircle(CX, (int)BRK_WALL_CY, (int)BRK_WALL_R, UI_INK);
  gfx->drawCircle(CX, (int)BRK_WALL_CY, (int)BRK_WALL_R - 1, UI_INK);
  static const uint16_t RC[BRK_ROWS] = { C565(0xe8, 0x50, 0x3a), C565(0xf5, 0x86, 0x3d), C565(0xe0, 0xa8, 0x00), C565(0x58, 0xb8, 0x68) };
  for (int r = 0; r < BRK_ROWS; r++) for (int c = 0; c < BRK_COLS; c++) {
    if (!brkAlive[r][c]) continue;
    int x = BRK_X0 + c * BRK_W + 1, y = BRK_Y0 + r * (BRK_H + 4);
    gfx->fillRoundRect(x, y, BRK_W - 2, BRK_H, 5, RC[r]);
    gfx->drawRoundRect(x, y, BRK_W - 2, BRK_H, 5, UI_INK);
  }
  gfx->fillRoundRect((int)(brkPad - BRK_PAD_HALF), BRK_PADY, (int)(2 * BRK_PAD_HALF), 12, 6, UI_INK);
  gfx->fillCircle((int)brkX, (int)brkY, (int)BRK_BALL, UI_BAR_BAD);
  gfx->drawCircle((int)brkX, (int)brkY, (int)BRK_BALL, UI_INK);
  fpHeader(MINI_BRICK, S_BRICK_HINT);
  gfx->flush();
}

// ---------- marble roll: tilt the tray, take the berries, mind the holes ----------

#define RLL_CX 233.0f
#define RLL_CY 248.0f
#define RLL_R 128.0f
#define RLL_MR 20.0f
#define RLL_BERRIES 3
#define RLL_HOLES 4
#define RLL_GAME_MS 60000UL
float rllX = RLL_CX, rllY = RLL_CY, rllVX = 0, rllVY = 0;
float rllBX[RLL_BERRIES], rllBY[RLL_BERRIES], rllHX[RLL_HOLES], rllHY[RLL_HOLES];
uint8_t rllHoles = 2;
uint32_t rllLastMs = 0, rllSafeUntil = 0;

// somewhere in the tray that is not on the marble, a berry or a hole
static void rllSpot(float &x, float &y, int skipBerry, int skipHole) {
  for (int t = 0; t < 40; t++) {
    float a = random(628) / 100.0f, d = sqrtf(random(1000) / 1000.0f) * (RLL_R - 34);
    x = RLL_CX + cosf(a) * d;
    y = RLL_CY + sinf(a) * d;
    bool ok = !within(x, y, rllX, rllY, 64);
    for (int i = 0; i < RLL_BERRIES; i++) if (i != skipBerry && within(x, y, rllBX[i], rllBY[i], 44)) ok = false;
    for (int j = 0; j < rllHoles; j++) if (j != skipHole && within(x, y, rllHX[j], rllHY[j], 44)) ok = false;
    if (ok) return;
  }
}

static void rllReset(uint32_t now) {
  rllX = RLL_CX; rllY = RLL_CY; rllVX = rllVY = 0;
  rllLastMs = now;
  rllSafeUntil = now + 900;
}

void rollStart() {
  for (int i = 0; i < RLL_BERRIES; i++) rllBX[i] = rllBY[i] = -999;
  for (int j = 0; j < RLL_HOLES; j++) rllHX[j] = rllHY[j] = -999;
  rllHoles = 2;
  uint32_t now = millis();
  rllReset(now);
  for (int j = 0; j < rllHoles; j++) rllSpot(rllHX[j], rllHY[j], -1, j);
  for (int i = 0; i < RLL_BERRIES; i++) rllSpot(rllBX[i], rllBY[i], i, -1);
  fpEndAt = now + RLL_GAME_MS;
}

static void rollTap(int16_t, int16_t) {}

static void rollRender(uint32_t now) {
  if (fpReached(now, fpEndAt)) { fpFinish(MINI_ROLL); return; }
  uint32_t dt = now - rllLastMs;
  if (dt > 100) dt = 100;
  rllLastMs = now;
  float ax = 0, ay = 0;                      // the tilt, as in the maze; or a finger pulls it
  if (wasPressed) {
    float dx = tXl - rllX, dy = tYl - rllY, d = sqrtf(dx * dx + dy * dy);
    if (d > 6) { ax = dx / d * 0.0016f; ay = dy / d * 0.0016f; }
  } else if (gAccFresh) {
    ax = -gAccX * 0.0022f;
    ay = gAccY * 0.0022f;
  }
  for (int k = 0; k < 4; k++) marbleStep(rllX, rllY, rllVX, rllVY, ax, ay, dt / 4.0f, RLL_CX, RLL_CY, RLL_R, RLL_MR);
  for (int i = 0; i < RLL_BERRIES; i++) {
    if (!within(rllX, rllY, rllBX[i], rllBY[i], RLL_MR + 8)) continue;
    fpPoint(1);
    rllSpot(rllBX[i], rllBY[i], i, -1);
    uint8_t want = (uint8_t)(2 + (fpScore >= 6) + (fpScore >= 12));
    if (want > rllHoles && rllHoles < RLL_HOLES) { rllSpot(rllHX[rllHoles], rllHY[rllHoles], -1, rllHoles); rllHoles++; }
  }
  if (!timeOn(now, rllSafeUntil)) {
    for (int j = 0; j < rllHoles; j++) {
      if (!within(rllX, rllY, rllHX[j], rllHY[j], 16)) continue;
      fpLoseLife(MINI_ROLL);
      if (fpOverUntil) return;
      rllReset(now);
      break;
    }
  }
  drawGameScene();
  gfx->fillCircle((int)RLL_CX, (int)RLL_CY, (int)RLL_R, C565(0xf0, 0xe4, 0xc0));
  for (int t = 0; t < 4; t++) gfx->drawCircle((int)RLL_CX, (int)RLL_CY, (int)RLL_R + t, C565(0x7e, 0x55, 0x30));
  for (int j = 0; j < rllHoles; j++) {
    gfx->fillCircle((int)rllHX[j], (int)rllHY[j], 17, UI_INK);
    gfx->drawCircle((int)rllHX[j], (int)rllHY[j], 17, C565(0x7e, 0x55, 0x30));
  }
  for (int i = 0; i < RLL_BERRIES; i++) {
    gfx->fillCircle((int)rllBX[i], (int)rllBY[i], 9, UI_BAR_BAD);
    gfx->drawCircle((int)rllBX[i], (int)rllBY[i], 9, UI_INK);
    gfx->fillCircle((int)rllBX[i] + 3, (int)rllBY[i] - 9, 3, UI_BAR_OK);
  }
  bool blink = timeOn(now, rllSafeUntil) && ((now / 120) % 2);
  if (!blink && !fpThumb(pet.speciesId, (int)rllX, (int)rllY, 2, false)) {
    gfx->fillCircle((int)rllX, (int)rllY, (int)RLL_MR, DEX_TBL[pet.speciesId].accent);
    gfx->drawCircle((int)rllX, (int)rllY, (int)RLL_MR, UI_INK);
  }
  fpHeader(MINI_ROLL, S_ROLL_HINT);
  fpTimeBar(now, fpEndAt, RLL_GAME_MS, 382);
  gfx->flush();
}

// ---------- eevee run: the hidden one-tap runner ----------

#define EVR_GROUND 340
#define EVR_X 120
#define EVR_W 30.0f
#define EVR_GAME_MS 90000UL
#define EVR_OBS 3
struct EvObs { float x; uint8_t kind; bool alive, passed; };
EvObs evObs[EVR_OBS];
float evH = 0, evVY = 0;
bool evAir = false;
uint32_t evLastMs = 0, evSpawnAt = 0, evInvUntil = 0, evStartMs = 0;
static const uint8_t EV_OW[3] = { 24, 20, 44 }, EV_OH[3] = { 24, 44, 24 };

static float evSpeed(uint32_t now) {
  float t = (float)(now - evStartMs) / EVR_GAME_MS;
  return 0.26f + (t > 1 ? 1 : t) * 0.16f;
}

void eeveeStart() {
  uint32_t now = millis();
  for (int i = 0; i < EVR_OBS; i++) evObs[i].alive = false;
  evH = evVY = 0;
  evAir = false;
  evLastMs = evStartMs = now;
  evSpawnAt = now + 1200;
  evInvUntil = 0;
  fpEndAt = now + EVR_GAME_MS;
}

static void eeveeTap(int16_t, int16_t) {   // on the touch going down: a jump is the whole game
  if (evAir) return;
  evAir = true;
  evVY = RUN_JUMP_V;
  sfxPlay(SFX_TAP);
}

static void eeveeRender(uint32_t now) {
  if (fpReached(now, fpEndAt)) { fpFinish(MINI_RUN); return; }
  uint32_t dt = now - evLastMs;
  if (dt > 100) dt = 100;
  evLastMs = now;
  float spd = evSpeed(now);
  for (uint32_t t = 0; t < dt && evAir; t += 10) evAir = runJumpStep(evH, evVY, (float)(dt - t < 10 ? dt - t : 10));
  if (fpReached(now, evSpawnAt)) {
    for (int i = 0; i < EVR_OBS; i++) if (!evObs[i].alive) {
      evObs[i] = { 500.0f, (uint8_t)random(3), true, false };
      break;
    }
    evSpawnAt = now + (uint32_t)((900 + random(800)) * (0.26f / spd));   // always room to land in between
  }
  for (int i = 0; i < EVR_OBS; i++) {
    if (!evObs[i].alive) continue;
    EvObs &o = evObs[i];
    o.x -= spd * dt;
    if (o.x < -60) { o.alive = false; continue; }
    if (!o.passed && o.x + EV_OW[o.kind] < EVR_X - EVR_W / 2) { o.passed = true; fpPoint(1); }
    if (!timeOn(now, evInvUntil) && runHit(EVR_X - EVR_W / 2, EVR_W, evH, o.x, EV_OW[o.kind], EV_OH[o.kind])) {
      o.alive = false;
      evInvUntil = now + 1200;
      fpLoseLife(MINI_RUN);
      if (fpOverUntil) return;
    }
  }
  drawGameScene();
  gfx->fillRect(0, EVR_GROUND, 466, 6, C565(0x7e, 0x55, 0x30));
  for (int d = 0; d < 8; d++) {              // the ground slides by
    int gx = (int)(((int)(d * 60) - (int)(now * spd)) % 480);
    if (gx < 0) gx += 480;
    gfx->fillRect(gx, EVR_GROUND + 12, 18, 3, C565(0xb0, 0x7a, 0x45));
  }
  for (int i = 0; i < EVR_OBS; i++) {
    if (!evObs[i].alive) continue;
    int x = (int)evObs[i].x;
    uint8_t k = evObs[i].kind;
    if (k == 1) {                            // a tall cactus
      gfx->fillRoundRect(x, EVR_GROUND - 44, 20, 44, 6, C565(0x3e, 0x9a, 0x4a));
      gfx->drawRoundRect(x, EVR_GROUND - 44, 20, 44, 6, UI_INK);
    } else {                                 // one rock, or two
      for (int r = 0; r < (k == 2 ? 2 : 1); r++) {
        gfx->fillRoundRect(x + r * 22, EVR_GROUND - 24, 22, 24, 8, C565(0x90, 0x98, 0xa4));
        gfx->drawRoundRect(x + r * 22, EVR_GROUND - 24, 22, 24, 8, UI_INK);
      }
    }
  }
  bool blink = timeOn(now, evInvUntil) && ((now / 100) % 2);
  int bob = (!evAir && (now / 130) % 2) ? 2 : 0;
  if (!blink && !fpThumb(DEX_EEVEE, EVR_X, EVR_GROUND - 30 - (int)evH + bob, 2, false)) {
    gfx->fillCircle(EVR_X, EVR_GROUND - 20 - (int)evH, 18, C565(0xb8, 0x80, 0x48));
    gfx->drawCircle(EVR_X, EVR_GROUND - 20 - (int)evH, 18, UI_INK);
  }
  fpHeader(MINI_RUN, S_RUN_HINT);
  fpTimeBar(now, fpEndAt, EVR_GAME_MS, 382);
  gfx->flush();
}

// ---------- shake the ball to play with it ----------


// A shake on the main screen: a hop, a heart and +2 joy, five a day. Shaking it
// while walking, with the screen off or dimmed, or inside any other screen does
// nothing: those are not play.
void shakeToPlay(uint32_t now) {
  if (screenOff || dimStage > 0 || uiCurrentScreen() != SCR_MAIN) return;
  if (gWalkRun >= 8 && now - gLastStepMs < 3000) return;
  if (!pet.shakePlay()) return;
  lastInteract = now;
  sfxPlay(SFX_HEART);
  if (pmd.loaded && pmd.has(PMD_HOP)) {
    beh.mode = 2;
    beh.act = PMD_HOP;
    beh.t0 = now;
    beh.until = now + pmdActTotalMs(pmd.acts[PMD_HOP]) * 2;
  }
}

// ===========================================================================
// 1.11.0: nine more games, ideas seen in other TamaPoke forks and redone here
// from scratch for the round screen: our own rules, drawing and code.
// Every one gets harder as the score climbs, like the rest since 1.10.4.
// ===========================================================================

// a play board over the scene, so the header keeps the scene's own ink
static void fpBoard(int y0, int y1, uint16_t col) {
  gfx->fillRoundRect(48, y0, 370, y1 - y0, 26, col);
  gfx->drawRoundRect(48, y0, 370, y1 - y0, 26, UI_INK);
}

static float fpWrapAng(float a) {
  while (a > 3.14159f) a -= 6.28318f;
  while (a < -3.14159f) a += 6.28318f;
  return a;
}

// ---------- sled run: tilt, or drag, to dodge what comes down the slope ----------

#define SD_MAX 6
#define SD_Y 330
struct SledThing { float x, y; uint8_t kind; bool alive, passed; };
SledThing sdThing[SD_MAX];
float sdX = CX, sdScroll = 0;
uint32_t sdLastMs = 0, sdSpawnAt = 0, sdHurtUntil = 0;

void sledStart() {
  for (int i = 0; i < SD_MAX; i++) sdThing[i].alive = false;
  uint32_t now = millis();
  sdX = CX; sdScroll = 0; sdLastMs = now; sdSpawnAt = now + 900; sdHurtUntil = 0;
}

static void sledTap(int16_t x, int16_t) { sdX += x < CX ? -40 : 40; }

static void sledRender(uint32_t now) {
  uint32_t dt = now - sdLastMs; if (dt > 60) dt = 60; sdLastMs = now;
  if (wasPressed) sdX += (tXl - sdX) * 0.25f;
  else if (gAccFresh) sdX += -tiltX() * 0.9f * dt;
  if (sdX < 100) sdX = 100;
  if (sdX > 366) sdX = 366;
  const float v = 0.15f + (fpScore > 60 ? 60 : fpScore) * 0.004f;   // 150 px/s, up to 390
  sdScroll += v * dt;
  if (fpReached(now, sdSpawnAt)) {
    for (int i = 0; i < SD_MAX; i++) if (!sdThing[i].alive) {
      sdThing[i] = { (float)(96 + random(275)), 120.0f, (uint8_t)random(fpScore >= 12 ? 3 : 2), true, false };
      break;
    }
    int gap = 1150 - fpScore * 16;
    sdSpawnAt = now + (gap < 380 ? 380 : gap);
  }
  drawGameScene();
  fpBoard(116, 388, C565(0xee, 0xf4, 0xfa));
  for (int k = 0; k < 14; k++) {                       // ski tracks rushing past
    int y = 120 + (int)fmodf(sdScroll + k * 41.0f, 276.0f);
    int x = 70 + (k * 97) % 320;
    gfx->drawFastVLine(x, y, 10, C565(0xc4, 0xd4, 0xe4));
  }
  for (int i = 0; i < SD_MAX; i++) {
    SledThing &s = sdThing[i];
    if (!s.alive) continue;
    s.y += v * dt;
    if (!fpActive(now, sdHurtUntil) && s.y > SD_Y - 26 && s.y < SD_Y + 16 && fabsf(s.x - sdX) < (s.kind == 2 ? 44 : 32)) {
      s.alive = false;
      sdHurtUntil = now + 900;
      fpLoseLife(MINI_SLED);
      if (fpOverUntil) return;
      continue;
    }
    if (!s.passed && s.y > SD_Y + 16) { s.passed = true; fpPoint(1); }
    if (s.y > 380) { s.alive = false; continue; }
    int x = (int)s.x, y = (int)s.y;
    if (s.kind == 0) {                                 // a rock
      fpEllipse(x, y, 20, 13, C565(0x86, 0x8a, 0x94));
      fpEllipse(x - 5, y - 4, 8, 4, C565(0xb4, 0xb8, 0xc0));
    } else if (s.kind == 1) {                          // a pine
      gfx->fillTriangle(x, y - 34, x - 20, y + 4, x + 20, y + 4, C565(0x2f, 0x7a, 0x4a));
      gfx->fillRect(x - 3, y + 4, 7, 10, C565(0x7e, 0x55, 0x30));
      gfx->fillTriangle(x, y - 34, x - 8, y - 20, x + 8, y - 20, UI_WHITE);
    } else {                                           // a wide log, from 12 points
      gfx->fillRoundRect(x - 40, y - 8, 80, 16, 7, C565(0x8a, 0x5a, 0x34));
      gfx->fillCircle(x + 36, y, 6, C565(0xc8, 0x98, 0x60));
    }
  }
  bool blink = fpActive(now, sdHurtUntil) && (now / 100) % 2;
  if (!blink) {
    int x = (int)sdX;
    gfx->fillRoundRect(x - 34, SD_Y + 4, 68, 12, 6, C565(0xc0, 0x3a, 0x2e));   // the sled
    gfx->drawFastHLine(x - 38, SD_Y + 20, 76, C565(0x5a, 0x40, 0x30));
    gfx->drawFastHLine(x - 38, SD_Y + 21, 76, C565(0x5a, 0x40, 0x30));
    fpDrawPet(x, SD_Y + 8, PMD_IDLE, 2);
  }
  fpHeader(MINI_SLED, S_SLED_HINT);
  gfx->flush();
}

// ---------- waterfall: hold to keep the focus inside the moving band ----------

#define WF_GAME_MS 40000UL
float wfLevel = 0.2f, wfPh = 0, wfBand = 0.5f;
uint32_t wfLastMs = 0, wfIn = 0, wfOut = 0;

void fallsStart() {
  uint32_t now = millis();
  wfLevel = 0.2f; wfPh = 0; wfBand = 0.5f; wfLastMs = now; wfIn = wfOut = 0;
  fpEndAt = now + WF_GAME_MS;
}

static void fallsTap(int16_t, int16_t) {}

static float wfHalf() { float h = 0.16f - fpScore * 0.003f; return h < 0.07f ? 0.07f : h; }

static void fallsRender(uint32_t now) {
  if (fpReached(now, fpEndAt)) { fpFinish(MINI_FALLS); return; }
  uint32_t dt = now - wfLastMs; if (dt > 60) dt = 60; wfLastMs = now;
  wfLevel += wasPressed ? 0.0011f * dt : -0.0009f * dt;
  if (wfLevel < 0) wfLevel = 0;
  if (wfLevel > 1) wfLevel = 1;
  wfPh += dt * (0.0006f + (fpScore > 30 ? 30 : fpScore) * 0.00003f);   // the band wanders faster
  wfBand = 0.5f + 0.27f * sinf(wfPh) + 0.08f * sinf(wfPh * 2.3f + 1.0f);
  const float half = wfHalf();
  bool inside = fabsf(wfLevel - wfBand) <= half;
  if (inside) {
    wfOut = 0;
    wfIn += dt;
    if (wfIn >= 1000) { wfIn -= 1000; fpPoint(1); }
  } else if ((wfOut += dt) > 2500) {                  // too long out of it: a life
    wfOut = 0;
    fpLoseLife(MINI_FALLS);
    if (fpOverUntil) return;
  }
  drawGameScene();
  // the fall: a cliff, the water and the spray at its foot
  gfx->fillRoundRect(70, 116, 220, 270, 20, C565(0x6a, 0x62, 0x5a));
  gfx->fillRect(118, 116, 124, 250, C565(0x4f, 0x93, 0xc4));
  for (int k = 0; k < 18; k++) {
    int x = 122 + (k * 37) % 116;
    int y = 116 + (int)((now / 3 + k * 53) % 250);
    gfx->drawFastVLine(x, y, 18, C565(0xd8, 0xec, 0xf8));
  }
  for (int k = 0; k < 7; k++) gfx->fillCircle(120 + k * 20, 366 + (int)(sinf(now * 0.01f + k) * 3), 12, UI_WHITE);
  fpDrawPet(180, 376, inside ? PMD_IDLE : PMD_HOP, 2);
  // the focus gauge
  const int gx = 330, gy0 = 128, gy1 = 368, gh = gy1 - gy0;
  gfx->fillRoundRect(gx - 20, gy0 - 6, 40, gh + 12, 16, UI_TRACK_TEXT);
  int b0 = gy1 - (int)((wfBand + half) * gh), b1 = gy1 - (int)((wfBand - half) * gh);
  if (b0 < gy0) b0 = gy0;
  if (b1 > gy1) b1 = gy1;
  gfx->fillRoundRect(gx - 16, b0, 32, b1 - b0, 8, inside ? UI_BAR_OK : lerp565(UI_BAR_OK, UI_WHITE, 3, 8));
  int ly = gy1 - (int)(wfLevel * gh);
  gfx->fillCircle(gx, ly, 13, inside ? UI_WHITE : UI_BAR_WARN);
  gfx->drawCircle(gx, ly, 13, UI_INK);
  if (!inside && wfOut > 1200) gfx->drawCircle(gx, ly, 18 + (now / 60) % 6, UI_BAR_BAD);
  fpTimeBar(now, fpEndAt, WF_GAME_MS, 384);
  fpHeader(MINI_FALLS, S_FALLS_HINT);
  gfx->flush();
}

// ---------- runner: tap to jump what comes round the little planet ----------

#define RN_MAX 4
#define RN_CY 650
#define RN_R 284              // the planet's top sits on y = 366
struct RunThing { float a; uint8_t h; bool alive, passed; };
RunThing rnThing[RN_MAX];
float rnRot = 0, rnJump = 0, rnVy = 0;
uint32_t rnLastMs = 0, rnSpawnAt = 0, rnHurtUntil = 0;

void runnerStart() {
  for (int i = 0; i < RN_MAX; i++) rnThing[i].alive = false;
  uint32_t now = millis();
  rnRot = 0; rnJump = 0; rnVy = 0; rnLastMs = now; rnSpawnAt = now + 1000; rnHurtUntil = 0;
}

static void runnerTap(int16_t, int16_t) {
  if (rnJump > 0.5f) return;                           // only from the ground
  rnVy = 0.62f;
  rnJump = 1;
  sfxPlay(SFX_TAP);
}

static void runnerRender(uint32_t now) {
  uint32_t dt = now - rnLastMs; if (dt > 50) dt = 50; rnLastMs = now;
  float w = 0.0005f + (fpScore > 40 ? 40 : fpScore) * 0.00002f;   // turns faster and faster
  rnRot += w * dt;
  if (rnJump > 0) {
    rnJump += rnVy * dt;
    rnVy -= 0.0019f * dt;
    if (rnJump <= 0) { rnJump = 0; rnVy = 0; }
  }
  if (fpReached(now, rnSpawnAt)) {
    for (int i = 0; i < RN_MAX; i++) if (!rnThing[i].alive) {
      uint8_t h = fpScore >= 8 && random(3) == 0 ? 46 : 26;   // tall cactus from 8 points
      rnThing[i] = { 0.95f, h, true, false };
      break;
    }
    int gap = 1500 - fpScore * 20 + (int)random(600);
    rnSpawnAt = now + (gap < 620 ? 620 : gap);
  }
  drawGameScene();
  gfx->fillCircle(CX, RN_CY, RN_R, C565(0x58, 0xa0, 0x4c));
  gfx->fillCircle(CX, RN_CY, RN_R - 18, C565(0x8a, 0x6a, 0x44));
  for (int k = 0; k < 24; k++) {                       // tufts turning with the world
    float a = k * 0.2618f - fmodf(rnRot, 0.2618f) - 1.0f;
    gfx->fillCircle(CX + (int)(sinf(a) * (RN_R - 4)), RN_CY - (int)(cosf(a) * (RN_R - 4)), 4, C565(0x3c, 0x80, 0x3a));
  }
  for (int i = 0; i < RN_MAX; i++) {
    RunThing &r = rnThing[i];
    if (!r.alive) continue;
    r.a -= w * dt;
    if (r.a < -1.0f) { r.alive = false; continue; }
    if (!fpActive(now, rnHurtUntil) && fabsf(r.a) < 0.075f && rnJump < r.h - 4) {
      r.alive = false;
      rnHurtUntil = now + 900;
      fpLoseLife(MINI_RUNNER);
      if (fpOverUntil) return;
      continue;
    }
    if (!r.passed && r.a < -0.075f) { r.passed = true; fpPoint(1); }
    float nx = sinf(r.a), ny = -cosf(r.a);
    int bx = CX + (int)(nx * RN_R), by = RN_CY + (int)(ny * RN_R);
    bool tall = r.h > 30;
    for (int s = 6; s < r.h; s += 7)
      gfx->fillCircle(bx + (int)(nx * s), by + (int)(ny * s), tall ? 8 : 12, tall ? C565(0x2f, 0x8a, 0x4a) : C565(0x86, 0x8a, 0x94));
  }
  bool blink = fpActive(now, rnHurtUntil) && (now / 100) % 2;
  if (!blink) fpDrawPet(CX, RN_CY - RN_R - (int)rnJump, rnJump > 0 ? PMD_HOP : PMD_WALKR, 2);
  fpHeader(MINI_RUNNER, S_RUNNER_HINT);
  gfx->flush();
}

// ---------- peekaboo: tap the side it peeks from, not a stranger ----------

#define PK_TRUNK_W 104
uint8_t pkSide = 0;           // 0 left, 1 right, 2 over the top
bool pkShowing = false, pkStranger = false;
int16_t pkDex = 1;
uint32_t pkUntil = 0, pkNextAt = 0;

static void pkNext(uint32_t now) { pkShowing = false; pkNextAt = now + 500 + random(1100); }

void peekStart() { pkNext(millis()); }

static uint16_t pkWindow() { int w = 1150 - fpScore * 25; return w < 420 ? 420 : w; }

static void peekTap(int16_t x, int16_t y) {
  if (!pkShowing) return;                              // nothing out: a nervous tap costs nothing
  uint8_t side = y < 200 && abs(x - CX) < 90 ? 2 : x < CX ? 0 : 1;
  uint32_t now = millis();
  if (pkStranger) { fpHitX = x; fpHitY = y; fpHitTime = now; fpLoseLife(MINI_PEEK); if (!fpOverUntil) pkNext(now); return; }
  if (side != pkSide) { fpLoseLife(MINI_PEEK); if (!fpOverUntil) pkNext(now); return; }
  fpPoint(1);
  sfxPlay(SFX_HEART);
  pkNext(now);
}

static void peekRender(uint32_t now) {
  if (!pkShowing && fpReached(now, pkNextAt)) {
    pkShowing = true;
    pkSide = (uint8_t)random(fpScore >= 10 ? 3 : 2);
    int pct = fpScore < 4 ? 0 : fpScore < 20 ? 25 : 40;   // strangers from 4 points
    pkStranger = (int)random(100) < pct;
    if (pkStranger) {
      pkDex = 129;
      for (int t = 0; t < 30; t++) { int16_t c = (int16_t)(1 + random(DEX_COUNT)); if (c != pet.speciesId && regionAvailable(regionOfDex(c)) && thumbs.get(c)) { pkDex = c; break; } }
    }
    pkUntil = now + pkWindow();
  }
  if (pkShowing && fpReached(now, pkUntil)) {           // it hid again
    bool missed = !pkStranger;
    pkNext(now);
    if (missed) { fpLoseLife(MINI_PEEK); if (fpOverUntil) return; }
  }
  drawGameScene();
  const int px[3] = { CX - 74, CX + 74, CX }, gy[3] = { 380, 380, 250 };
  if (pkShowing) {
    if (pkStranger) fpThumb(pkDex, px[pkSide], gy[pkSide] - 40, 1, false);
    else fpDrawPet(px[pkSide], gy[pkSide], PMD_IDLE, 2);
  }
  // the tree hides everything behind it
  gfx->fillRect(CX - PK_TRUNK_W / 2, 210, PK_TRUNK_W, 176, C565(0x7e, 0x55, 0x30));
  for (int k = 0; k < 5; k++) gfx->drawFastVLine(CX - 36 + k * 18, 220, 160, C565(0x5e, 0x3e, 0x22));
  gfx->fillCircle(CX, 214, 80, C565(0x3c, 0x8a, 0x4c));
  gfx->fillCircle(CX - 60, 230, 46, C565(0x3c, 0x8a, 0x4c));
  gfx->fillCircle(CX + 60, 230, 46, C565(0x3c, 0x8a, 0x4c));
  gfx->fillCircle(CX - 26, 190, 28, C565(0x58, 0xb8, 0x68));
  if (pkShowing && pkSide == 2) {                       // over the top: the head shows above the leaves
    if (pkStranger) fpThumb(pkDex, CX, 140, 1, false);
    else fpDrawPet(CX, 176, PMD_IDLE, 1);
  }
  gfx->fillRect(48, 386, 370, 10, C565(0x58, 0xa0, 0x4c));
  fpImpact(now, 20, UI_BAR_BAD);
  fpHeader(MINI_PEEK, S_PEEK_HINT);
  gfx->flush();
}

// ---------- rhythm: listen to the beat, then tap it back ----------

#define SG_MAX 8
uint8_t sgN = 3, sgRounds = 0, sgI = 0;
uint16_t sgGap[SG_MAX];
uint32_t sgTap[SG_MAX], sgNextAt = 0, sgFlashUntil = 0;
uint8_t sgPhase = 0;          // 0 listen, 1 your turn, 2 the verdict

static void sgNew(uint32_t now) {
  static const uint16_t G[3] = { 280, 440, 640 };
  sgN = (uint8_t)(3 + sgRounds / 2 > SG_MAX ? SG_MAX : 3 + sgRounds / 2);
  for (int i = 0; i < sgN - 1; i++) sgGap[i] = G[random(3)];
  sgPhase = 0; sgI = 0; sgNextAt = now + 900;
  fpPhase = FP_PH_PLAY;
}

void songStart() { sgRounds = 0; sgNew(millis()); }

static uint16_t sgTol() { int t = 170 - fpScore * 3; return t < 90 ? 90 : t; }

static void songTap(int16_t, int16_t) {
  if (sgPhase != 1) return;
  uint32_t now = millis();
  sgTap[sgI++] = now;
  sgFlashUntil = now + 140;
  sfxPlay(SFX_PLAY);
  if (sgI < sgN) return;
  bool ok = true;
  for (int i = 0; i < sgN - 1; i++) if (abs((int)(sgTap[i + 1] - sgTap[i]) - (int)sgGap[i]) > sgTol()) ok = false;
  fpGood = ok;
  sgPhase = 2;
  fpPhase = FP_PH_REVEAL;
  sgNextAt = now + 900;
  if (ok) { fpPoint(sgN); sgRounds++; }
  else fpLoseLife(MINI_SONG);
}

static void songRender(uint32_t now) {
  if (sgPhase == 0 && fpReached(now, sgNextAt)) {       // the pet plays the beat
    sfxPlay(SFX_HEART);
    sgFlashUntil = now + 160;
    if (sgI + 1 >= sgN) { sgPhase = 1; sgI = 0; sgNextAt = now + 4000; }
    else sgNextAt = now + sgGap[sgI++];
  } else if (sgPhase == 1 && (sgI ? fpReached(now, sgTap[sgI - 1] + 2500) : fpReached(now, sgNextAt))) {   // stopped, or never began
    fpGood = false; sgPhase = 2; fpPhase = FP_PH_REVEAL; sgNextAt = now + 900;
    fpLoseLife(MINI_SONG);
    if (fpOverUntil) return;
  } else if (sgPhase == 2 && fpReached(now, sgNextAt)) sgNew(now);
  drawGameScene();
  fpBoard(130, 236, UI_WHITE);
  // the beat written out: spaced by time until 20 points, evenly after (by ear)
  uint32_t total = 0;
  for (int i = 0; i < sgN - 1; i++) total += sgGap[i];
  bool byEar = fpScore >= 20;
  uint32_t acc = 0;
  for (int i = 0; i < sgN; i++) {
    int x = byEar ? 90 + i * 286 / (sgN - 1) : 90 + (int)(acc * 286 / (total ? total : 1));
    if (i < sgN - 1) acc += sgGap[i];
    bool done = sgPhase == 0 ? i < sgI || (i == sgI && fpActive(now, sgFlashUntil)) : sgPhase == 1 ? i < sgI : true;
    uint16_t col = sgPhase == 2 ? (fpGood ? UI_BAR_OK : UI_BAR_BAD) : done ? UI_BAR_WARN : UI_TRACK_TEXT;
    gfx->fillCircle(x, 190, 13, col);
    gfx->drawCircle(x, 190, 13, UI_INK);
    gfx->fillRect(x + 10, 150, 4, 40, col);
  }
  bool beat = fpActive(now, sgFlashUntil);
  fpDrawPet(CX, 380 - (beat ? 14 : 0), beat ? PMD_HOP : PMD_IDLE, 3);
  if (beat) for (int k = 0; k < 3; k++) gfx->drawCircle(CX, 300, 60 + k * 14, lerp565(UI_BAR_WARN, UI_WHITE, k, 4));
  fpFeedback(300);
  fpHeader(MINI_SONG, sgPhase == 0 ? S_SONG_LISTEN : S_SONG_HINT);
  gfx->flush();
}

// ---------- keepy-up: tap the ball before it lands ----------

float kpX = CX, kpY = 200, kpVx = 0, kpVy = 0;
uint32_t kpLastMs = 0, kpWaitUntil = 0, kpKickAt = 0;

static void kpServe(uint32_t now) { kpX = CX + (float)random(121) - 60; kpY = 170; kpVx = 0; kpVy = 0; kpWaitUntil = now + 700; }
void keepyStart() { uint32_t now = millis(); kpLastMs = now; kpServe(now); }

static int kpR() { int r = 30 - fpScore / 3; return r < 18 ? 18 : r; }

static void keepyTap(int16_t x, int16_t y) {
  uint32_t now = millis();
  float dx = kpX - x, dy = kpY - y;
  int reach = kpR() + 40;
  if (dx * dx + dy * dy > reach * reach || !fpReached(now, kpKickAt)) return;
  kpVy = -0.62f;
  kpVx = dx * 0.006f;
  kpKickAt = now + 150;
  kpWaitUntil = 0;
  fpHitX = kpX; fpHitY = kpY; fpHitTime = now;
  fpPoint(1);
}

static void keepyRender(uint32_t now) {
  uint32_t dt = now - kpLastMs; if (dt > 40) dt = 40; kpLastMs = now;
  const float g = 0.0009f + (fpScore > 40 ? 40 : fpScore) * 0.00002f;
  if (fpReached(now, kpWaitUntil)) {
    kpVy += g * dt;
    kpX += kpVx * dt; kpY += kpVy * dt;
    float dx = kpX - CX, dy = kpY - CX, d = sqrtf(dx * dx + dy * dy);
    const float wall = 205 - kpR();
    if (d > wall) {                                    // bounce off the round edge
      float nx = dx / d, ny = dy / d, vn = kpVx * nx + kpVy * ny;
      if (vn > 0) { kpVx -= 1.8f * vn * nx; kpVy -= 1.8f * vn * ny; }
      kpX = CX + nx * wall; kpY = CX + ny * wall;
    }
    if (kpY < 112) { kpY = 112; if (kpVy < 0) kpVy = -kpVy * 0.5f; }
    if (kpY > 384 - kpR()) {                           // it landed
      fpHitX = kpX; fpHitY = 384; fpHitTime = now;
      fpLoseLife(MINI_KEEPY);
      if (fpOverUntil) return;
      kpServe(now);
    }
  }
  drawGameScene();
  gfx->fillRect(48, 384, 370, 8, C565(0x58, 0xa0, 0x4c));
  fpDrawPet(CX + (kpX > CX ? 60 : -60), 384, kpVy < 0 ? PMD_HOP : PMD_IDLE, 2);
  int r = kpR(), x = (int)kpX, y = (int)kpY;
  fpEllipse(x, 382, r * 2 / 3, 4, lerp565(C565(0x58, 0xa0, 0x4c), UI_INK, 2, 8));   // its shadow
  gfx->fillCircle(x, y, r, UI_WHITE);
  gfx->drawCircle(x, y, r, UI_INK);
  float spin = kpX * 0.05f;
  for (int k = 0; k < 3; k++) {
    float a = spin + k * 2.094f;
    gfx->fillCircle(x + (int)(cosf(a) * r * 0.55f), y + (int)(sinf(a) * r * 0.55f), r / 4, UI_BAR_BAD);
  }
  fpImpact(now, r, UI_BAR_WARN);
  fpHeader(MINI_KEEPY, S_KEEPY_HINT);
  gfx->flush();
}

// ---------- clean-up: rub the mud off before time runs out ----------

#define CL_MAX 10
#define CL_GAME_MS 35000UL
struct MudSpot { int16_t x, y; uint8_t r; int16_t dirt; };
MudSpot clSpot[CL_MAX];
uint8_t clN = 0, clRound = 0;
int16_t clLastX = -100, clLastY = -100;
int16_t clFoamX[8], clFoamY[8];
uint32_t clFoamAt[8];
uint8_t clFoamI = 0;

static void clDeal() {
  clN = (uint8_t)(3 + clRound > CL_MAX ? CL_MAX : 3 + clRound);
  int16_t full = clRound >= 4 ? 160 : 100;              // stickier mud later on
  for (int i = 0; i < clN; i++) {
    float a = random(628) / 100.0f, d = 20 + random(70);
    clSpot[i] = { (int16_t)(CX + cosf(a) * d * 1.1f), (int16_t)(262 + sinf(a) * d), (uint8_t)(14 + random(10)), full };
  }
}

void cleanStart() {
  clRound = 0; clDeal(); clLastX = clLastY = -100;
  for (int i = 0; i < 8; i++) clFoamAt[i] = 0;
  fpEndAt = millis() + CL_GAME_MS;
}

static void cleanTap(int16_t, int16_t) {}

static void cleanRender(uint32_t now) {
  if (fpReached(now, fpEndAt)) { fpFinish(MINI_CLEAN); return; }
  if (wasPressed) {
    if (abs(tXl - clLastX) + abs(tYl - clLastY) > 3) {   // only a moving finger scrubs
      bool any = false;
      for (int i = 0; i < clN; i++) {
        MudSpot &m = clSpot[i];
        if (m.dirt <= 0) continue;
        int dx = tXl - m.x, dy = tYl - m.y;
        if (dx * dx + dy * dy > (m.r + 16) * (m.r + 16)) continue;
        m.dirt -= 9;
        any = true;
        if (m.dirt <= 0) { fpPoint(1); }
      }
      if (any) { clFoamX[clFoamI] = tXl; clFoamY[clFoamI] = tYl; clFoamAt[clFoamI] = now; clFoamI = (clFoamI + 1) % 8; }
      clLastX = tXl; clLastY = tYl;
    }
  } else clLastX = clLastY = -100;
  bool left = false;
  for (int i = 0; i < clN; i++) if (clSpot[i].dirt > 0) left = true;
  if (!left) { fpPoint(3); sfxPlay(SFX_MEDAL); clRound++; clDeal(); }
  drawGameScene();
  fpDrawPet(CX, 380, PMD_IDLE, 4);
  for (int i = 0; i < clN; i++) {
    const MudSpot &m = clSpot[i];
    if (m.dirt <= 0) continue;
    int r = m.r * (m.dirt > 100 ? 100 : m.dirt) / 100 + 4;
    uint16_t c = m.dirt > 100 ? C565(0x4a, 0x30, 0x1c) : C565(0x7a, 0x52, 0x30);
    gfx->fillCircle(m.x, m.y, r, c);
    gfx->fillCircle(m.x + r / 2, m.y - r / 3, r * 2 / 3, c);
    gfx->fillCircle(m.x - r / 2, m.y + r / 3, r / 2, c);
  }
  for (int i = 0; i < 8; i++) {                         // foam where the finger scrubbed
    if (!clFoamAt[i] || now - clFoamAt[i] > 600) continue;
    int age = (int)(now - clFoamAt[i]);
    gfx->drawCircle(clFoamX[i] + 6, clFoamY[i] - age / 20, 6 + age / 80, UI_WHITE);
    gfx->fillCircle(clFoamX[i] - 6, clFoamY[i] - age / 30, 4, UI_WHITE);
  }
  fpTimeBar(now, fpEndAt, CL_GAME_MS, 384);
  fpHeader(MINI_CLEAN, S_CLEAN_HINT);
  gfx->flush();
}

// ---------- shield: turn the shield round the pet, block what flies in ----------

#define SH_MAX 6
#define SH_CY 252
#define SH_R 76
struct Acorn { float a, d, v; bool alive; };
Acorn shAcorn[SH_MAX];
float shAng = -1.5708f;
uint32_t shLastMs = 0, shSpawnAt = 0, shSparkAt = 0;
float shSparkA = 0;

void shieldStart() {
  for (int i = 0; i < SH_MAX; i++) shAcorn[i].alive = false;
  uint32_t now = millis();
  shAng = -1.5708f; shLastMs = now; shSpawnAt = now + 900; shSparkAt = 0;
}

static void shieldTap(int16_t x, int16_t y) { shAng = atan2f((float)(y - SH_CY), (float)(x - CX)); }

static float shHalf() { float h = 0.72f - fpScore * 0.008f; return h < 0.42f ? 0.42f : h; }

static void shieldRender(uint32_t now) {
  uint32_t dt = now - shLastMs; if (dt > 50) dt = 50; shLastMs = now;
  if (wasPressed) shAng = atan2f((float)(tYl - SH_CY), (float)(tXl - CX));
  if (fpReached(now, shSpawnAt)) {
    for (int i = 0; i < SH_MAX; i++) if (!shAcorn[i].alive) {
      bool fast = fpScore >= 10 && random(4) == 0;       // quick ones from 10 points
      float v = 0.06f + (fpScore > 50 ? 50 : fpScore) * 0.0018f;
      shAcorn[i] = { random(628) / 100.0f - 3.14159f, 190.0f, fast ? v * 1.6f : v, true };
      break;
    }
    int gap = 1300 - fpScore * 28;
    shSpawnAt = now + (gap < 430 ? 430 : gap);
  }
  drawGameScene();
  fpDrawPet(CX, SH_CY + 40, PMD_IDLE, 2);
  for (int k = 0; k < 36; k += 2) {                     // the ring it guards
    float a = k * 0.1745f;
    gfx->fillCircle(CX + (int)(cosf(a) * SH_R), SH_CY + (int)(sinf(a) * SH_R), 1, UI_TRACK_TEXT);
  }
  const float half = shHalf();
  for (int i = 0; i < SH_MAX; i++) {
    Acorn &c = shAcorn[i];
    if (!c.alive) continue;
    c.d -= c.v * dt;
    if (c.d <= SH_R + 10 && c.d > SH_R - 4 && fabsf(fpWrapAng(c.a - shAng)) <= half) {
      c.alive = false;
      shSparkA = c.a; shSparkAt = now;
      fpPoint(1);
      continue;
    }
    if (c.d <= 34) {
      c.alive = false;
      fpHitX = CX + cosf(c.a) * 34; fpHitY = SH_CY + sinf(c.a) * 34; fpHitTime = now;
      fpLoseLife(MINI_SHIELD);
      if (fpOverUntil) return;
      continue;
    }
    int x = CX + (int)(cosf(c.a) * c.d), y = SH_CY + (int)(sinf(c.a) * c.d);
    fpEllipse(x, y + 2, 8, 10, C565(0xa8, 0x6a, 0x30));
    fpEllipse(x, y - 6, 10, 5, C565(0x6a, 0x48, 0x2c));
  }
  for (float a = -half; a <= half; a += 0.05f) {         // the shield
    float b = shAng + a;
    gfx->fillCircle(CX + (int)(cosf(b) * SH_R), SH_CY + (int)(sinf(b) * SH_R), 7, C565(0x4f, 0x93, 0xc4));
  }
  gfx->fillCircle(CX + (int)(cosf(shAng) * SH_R), SH_CY + (int)(sinf(shAng) * SH_R), 9, UI_WHITE);
  if (shSparkAt && now - shSparkAt < 220) {
    int r = 10 + (int)(now - shSparkAt) / 10;
    gfx->drawCircle(CX + (int)(cosf(shSparkA) * SH_R), SH_CY + (int)(sinf(shSparkA) * SH_R), r, UI_BAR_WARN);
  }
  fpImpact(now, 12, UI_BAR_BAD);
  fpHeader(MINI_SHIELD, S_SHIELD_HINT);
  gfx->flush();
}

// ---------- gear shift: shift up in the green and beat the rival kart ----------

uint8_t grGear = 1, grRaces = 0;
float grRev = 0, grPos = 0, grRival = 0;
uint32_t grLastMs = 0, grGoAt = 0, grFlashUntil = 0;
uint8_t grLast = 0;           // how the last shift went: 0 none, 1 early, 2 good, 3 perfect

static void grRace(uint32_t now) {
  grGear = 1; grRev = 0; grPos = 0; grRival = 0; grLast = 0;
  grGoAt = now + 900;
  fpPhase = FP_PH_PLAY;
}

void gearsStart() { grRaces = 0; uint32_t now = millis(); grLastMs = now; grRace(now); }

static float grRivalMs() { float t = 9200 - grRaces * 450.0f; return t < 6700 ? 6700 : t; }   // the rival's lap time

static void gearsTap(int16_t, int16_t) {
  uint32_t now = millis();
  if (fpPhase != FP_PH_PLAY || !fpReached(now, grGoAt) || grGear >= 5) return;
  if (grRev >= 0.8f) { grLast = 3; grRev = 0.35f; fpPoint(3); }
  else if (grRev >= 0.6f) { grLast = 2; grRev = 0.2f; fpPoint(1); }
  else { grLast = 1; grRev = 0.05f; sfxPlay(SFX_DENY); }
  grGear++;
  grFlashUntil = now + 500;
}

static void gearsRender(uint32_t now) {
  uint32_t dt = now - grLastMs; if (dt > 50) dt = 50; grLastMs = now;
  if (fpPhase == FP_PH_PLAY && fpReached(now, grGoAt)) {
    float rate = 0.0012f - grGear * 0.00012f;
    bool limiter = false;
    grRev += rate * dt;
    if (grRev >= 1) { grRev = 1; limiter = grGear < 5; }
    float sp = 0.00004f * grGear * (0.5f + 0.5f * grRev);
    if (limiter) sp *= 0.5f;                           // stuck on the limiter: it bogs down
    grPos += sp * dt;
    grRival += dt / grRivalMs();
    if (grPos >= 1 || grRival >= 1) {
      fpGood = grPos >= 1;
      fpPhase = FP_PH_REVEAL;
      fpPhaseUntil = now + 1300;
      if (fpGood) { fpPoint(5); sfxPlay(SFX_MEDAL); grRaces++; }
      else { fpLoseLife(MINI_GEARS); if (fpOverUntil) return; }
    }
  } else if (fpPhase == FP_PH_REVEAL && fpReached(now, fpPhaseUntil)) grRace(now);
  drawGameScene();
  fpBoard(128, 262, C565(0x6a, 0x6a, 0x72));
  for (int l = 0; l < 2; l++) {                         // two lanes and the finish
    int y = 176 + l * 62;
    gfx->drawFastHLine(64, y + 14, 340, UI_WHITE);
  }
  for (int k = 0; k < 6; k++) gfx->fillRect(388, 138 + k * 20, 10, 10, (k & 1) ? UI_WHITE : UI_INK);
  auto kart = [](float p, int y, uint16_t col) {
    int x = 80 + (int)((p > 1 ? 1 : p) * 296);
    gfx->fillRoundRect(x - 26, y - 8, 52, 18, 7, col);
    gfx->fillCircle(x - 16, y + 12, 7, UI_INK);
    gfx->fillCircle(x + 16, y + 12, 7, UI_INK);
    return x;
  };
  int rx = kart(grRival, 176, C565(0x90, 0x98, 0xa4));
  gfx->fillCircle(rx, 160, 12, C565(0x90, 0x98, 0xa4));
  int mx = kart(grPos, 238, C565(0xe8, 0x50, 0x3a));
  fpDrawPet(mx, 232, PMD_IDLE, 1);
  // the rev counter
  const int tx = CX, ty = 372, tr = 92;
  for (float a = 3.14159f; a <= 6.2832f; a += 0.035f) {
    float f = (a - 3.14159f) / 3.14159f;
    uint16_t c = f >= 0.97f ? UI_BAR_BAD : f >= 0.8f ? UI_BAR_OK : f >= 0.6f ? UI_BAR_WARN : UI_TRACK_TEXT;
    gfx->fillCircle(tx + (int)(cosf(a) * tr), ty + (int)(sinf(a) * tr), 6, c);
  }
  float na = 3.14159f + grRev * 3.14159f;
  gfx->drawLine(tx, ty, tx + (int)(cosf(na) * (tr - 14)), ty + (int)(sinf(na) * (tr - 14)), UI_INK);
  gfx->drawLine(tx + 1, ty, tx + 1 + (int)(cosf(na) * (tr - 14)), ty + (int)(sinf(na) * (tr - 14)), UI_INK);
  gfx->fillCircle(tx, ty, 8, UI_INK);
  char g[4] = { (char)('0' + grGear), 0, 0 };
  uiText(UIF_BIG, tx, ty - 22, g, fpInk(), 1);
  if (fpActive(now, grFlashUntil) && grLast) {
    static const uint16_t LC[4] = { 0, UI_BAR_BAD, UI_BAR_WARN, UI_BAR_OK };
    gfx->drawCircle(tx, ty, tr + 12, LC[grLast]);
    gfx->drawCircle(tx, ty, tr + 13, LC[grLast]);
  }
  if (fpPhase == FP_PH_PLAY && !fpReached(now, grGoAt)) gfx->fillCircle(CX, 300, 14, UI_BAR_BAD);
  fpFeedback(318);
  fpHeader(MINI_GEARS, S_GEARS_HINT);
  gfx->flush();
}

// ---------- the framework's entry points for these eight ----------

// the games steered by dragging: a swipe must not end them
bool fpUsesDrag(uint8_t g) { return g == MINI_MAZE || g == MINI_CATCH || g == MINI_BALANCE || g == MINI_DRAW || g == MINI_BRICK || g == MINI_ROLL ||
                                 g == MINI_SLED || g == MINI_FALLS || g == MINI_CLEAN || g == MINI_SHIELD; }

bool fpTapPhase15(int16_t x, int16_t y) {
  switch (fpGame) {
    case MINI_BALLOON: balloonTap(x, y); return true;
    case MINI_SHAKE: shakeTap(x, y); return true;
    case MINI_CATCH: catchTap(x, y); return true;
    case MINI_BALANCE: balanceTap(x, y); return true;
    case MINI_QUIZ: typeQuizTap(x, y); return true;
    case MINI_SLIDE: slideTap(x, y); return true;
    case MINI_BUBBLES: bubblesTap(x, y); return true;
    case MINI_DRAW: drawTap(x, y); return true;
    case MINI_MERGE: mergeTap(x, y); return true;
    case MINI_BRICK: brickTap(x, y); return true;
    case MINI_ROLL: rollTap(x, y); return true;
    case MINI_RUN: eeveeTap(x, y); return true;
    case MINI_SLED: sledTap(x, y); return true;
    case MINI_FALLS: fallsTap(x, y); return true;
    case MINI_RUNNER: runnerTap(x, y); return true;
    case MINI_PEEK: peekTap(x, y); return true;
    case MINI_SONG: songTap(x, y); return true;
    case MINI_KEEPY: keepyTap(x, y); return true;
    case MINI_CLEAN: cleanTap(x, y); return true;
    case MINI_SHIELD: shieldTap(x, y); return true;
    case MINI_GEARS: gearsTap(x, y); return true;
  }
  return false;
}

bool fpRenderPhase15(uint32_t now) {
  switch (fpGame) {
    case MINI_BALLOON: balloonRender(now); return true;
    case MINI_SHAKE: shakeRender(now); return true;
    case MINI_CATCH: catchRender(now); return true;
    case MINI_BALANCE: balanceRender(now); return true;
    case MINI_QUIZ: typeQuizRender(now); return true;
    case MINI_SLIDE: slideRender(now); return true;
    case MINI_BUBBLES: bubblesRender(now); return true;
    case MINI_DRAW: drawRender(now); return true;
    case MINI_MERGE: mergeRender(now); return true;
    case MINI_BRICK: brickRender(now); return true;
    case MINI_ROLL: rollRender(now); return true;
    case MINI_RUN: eeveeRender(now); return true;
    case MINI_SLED: sledRender(now); return true;
    case MINI_FALLS: fallsRender(now); return true;
    case MINI_RUNNER: runnerRender(now); return true;
    case MINI_PEEK: peekRender(now); return true;
    case MINI_SONG: songRender(now); return true;
    case MINI_KEEPY: keepyRender(now); return true;
    case MINI_CLEAN: cleanRender(now); return true;
    case MINI_SHIELD: shieldRender(now); return true;
    case MINI_GEARS: gearsRender(now); return true;
  }
  return false;
}

// ===========================================================================
// Phase 16: the wardrobe. Accessories hang off the head the hat already found
// (gSprTop) and the ground line: glasses about a third of the way down the body,
// neck pieces just past half way, back pieces behind it.
// ===========================================================================

static StrId accName(uint8_t a) {
  static const StrId T_[ACC_COUNT] = {
    S_ACC_SUNGLASSES, S_ACC_STARGLASSES, S_ACC_HEARTGLASSES, S_ACC_MONOCLE,
    S_ACC_SCARF, S_ACC_BOWTIE, S_ACC_MEDAL, S_ACC_BANDANA,
    S_ACC_CAPE, S_ACC_BACKPACK, S_ACC_WINGS, S_ACC_BATWINGS
  };
  return T_[a % ACC_COUNT];
}

static void accDraw(int8_t a, float down) {
  if (a < 0 || a >= ACC_COUNT || !gSprTop.ok || pet.isEgg()) return;
  const char *const *m = SPR_ACC[a];
  int hs = gSprTop.sc >= 300 ? 4 : 3;
  int body = PET_GROUND - gSprTop.y;
  int cy = gSprTop.y + (int)(body * down);
  drawMap(m, 16, gSprTop.x - 8 * hs, cy - 8 * hs, hs, false);
}

// per slot: the accessory on trial if it goes there, else what it wears
static int8_t accShown(uint8_t slot) {
  if (shopOpen && mirrorItem >= 0 && tryAcc >= 0 && Pet::accSlot((uint8_t)tryAcc) == slot) return tryAcc;
  return pet.accOn[slot];
}
void drawAccBack() { accDraw(accShown(ACC_BACK), 0.45f); }
void drawAccFront() { accDraw(accShown(ACC_NECK), 0.58f); accDraw(accShown(ACC_FACE), 0.30f); }

// ---------- the try-on mirror (phase 24) ----------

bool canTryOn() { return !pet.isEgg() && pet.speciesId >= 1; }

void renderMirror() {
  uint8_t id = (uint8_t)mirrorItem;
  uint32_t now = millis();
  drawIndoor(C565(0xf4, 0xe6, 0xda), C565(0xc8, 0x9a, 0x60));
  fpEllipse(CX, 222, 132, 136, C565(0xb0, 0x7a, 0x45));          // the wooden frame
  fpEllipse(CX, 222, 120, 124, C565(0xe4, 0xf2, 0xf8));          // and the glass
  gfx->drawLine(CX - 70, 140, CX - 40, 110, UI_WHITE);           // a glint
  gfx->drawLine(CX - 74, 160, CX - 34, 120, UI_WHITE);
  if (pmd.loaded) {                    // its own animated sprite: the outfit sits as on the main screen
    drawAccBack();
    drawPmdAct(PMD_IDLE, CX, PET_GROUND, now, true, false, 3);
    drawHat(PMD_IDLE);
    drawAccFront();
  } else {                             // no sprite pack: the built-in one, head estimated
    int fi = flashIdxForDex(pet.speciesId);
    if (fi >= 0) {
      const Species &sp = SPECIES[fi];
      int s = sp.scale, y = PET_GROUND - 32 * s;
      gSprTop.ok = true; gSprTop.x = CX; gSprTop.y = y + 7 * s; gSprTop.w = 18 * s; gSprTop.sc = (uint32_t)s * 100;
      drawAccBack();
      drawMap(sp.sprite, SPRITE_H, CX - 16 * s, y, s, false);
      drawHat(PMD_IDLE);
      drawAccFront();
    }
  }
  for (int k = 0; k < 4; k++) {        // sparkles, twinkling in turn
    if ((now / 250 + k) % 4 == 0) continue;
    int sx = CX + (k % 2 ? 96 : -96) - (k / 2) * 14, sy = 130 + k * 46;
    gfx->drawLine(sx - 6, sy, sx + 6, sy, C565(0xff, 0xd9, 0x5c));
    gfx->drawLine(sx, sy - 6, sx, sy + 6, C565(0xff, 0xd9, 0x5c));
  }
  uiTextFit(UIF_MID, CX, 50, T(S_MIRROR), UI_INK, 1, 300);
  char lb[48];
  snprintf(lb, sizeof(lb), "%s  %u", T(catName(CAT_HATS, id)), (unsigned)catPrice(CAT_HATS, id));
  uiTextFit(UIF_SMALL, CX, 80, lb, UI_INK, 1, 300);
  drawPlaceButtons(S_BUY, pet.coins >= catPrice(CAT_HATS, id));
  drawFpToast();
  gfx->flush();
}

static void mirrorClose() { mirrorItem = -1; tryHat = -1; tryAcc = -1; }

void mirrorTap(int16_t x, int16_t y) {
  uint8_t id = (uint8_t)mirrorItem;
  bool inRow = y >= PLACE_BTN_Y && y <= PLACE_BTN_Y + PLACE_BTN_H;
  if (inRow && x >= PLACE_ACT_X && x <= PLACE_ACT_X + PLACE_BTN_W) {            // BUY
    if (catBuy(CAT_HATS, id)) {
      catUse(CAT_HATS, id);
      sfxPlay(SFX_MEDAL);
      fpShowToast(S_BOUGHT, UI_BAR_OK);
      mirrorClose();
      shopConfirm = -1;
    } else {
      sfxPlay(SFX_DENY);
      fpShowToast(S_NOT_ENOUGH, UI_BAR_BAD);
    }
    return;
  }
  if (y < 72 || (inRow && x >= PLACE_BACK_X && x <= PLACE_BACK_X + PLACE_BTN_W)) {   // BACK: the dialog again
    sfxPlay(SFX_TAP);
    mirrorClose();
    shopConfirm = (int8_t)id;
  }
}

// ===========================================================================
// Phase 17: town life -- the beach, the library, the music hall, the weekly
// contest and the job board (map page two), the mailbox in the purse, and the
// creature away at work. The rules live in Pet (findShell, readBook, playSong,
// enterContest, startJob, openMail).
// ===========================================================================

int16_t shellX[3], shellY[3];     // the shells on the sand right now
bool shellsDealt = false;
uint32_t townUntil = 0;           // an animation or a page held on screen until then
uint32_t songAt = 0;              // when the music hall last started a song (it plays for 8 seconds)
int16_t townDex = 0;              // the Pokemon in the library book
uint8_t townRibbon = 0, townScore = 0;
bool townShowResult = false;

static void townDealShells() {
  for (int i = 0; i < 3; i++) { shellX[i] = (int16_t)(100 + random(266)); shellY[i] = (int16_t)(300 + random(60)); }
  shellsDealt = true;
}

static void townButtons(StrId act, bool on) { drawPlaceButtons(act, on); }

static void beachScene(uint32_t now) {
  for (int y = 0; y < 200; y += 8) gfx->fillRect(0, y, 466, 8, lerp565(C565(0x9f, 0xd4, 0xf4), UI_WHITE, y, 400));
  for (int y = 200; y < 280; y += 6) gfx->fillRect(0, y, 466, 6, lerp565(C565(0x4f, 0x93, 0xc4), C565(0x7c, 0xc4, 0xea), y - 200, 80));
  int wave = (int)(sinf(now * 0.002f) * 6);
  gfx->fillRect(0, 280 + wave, 466, 186, C565(0xf0, 0xdc, 0xa8));
  for (int x = 0; x < 466; x += 30) gfx->fillCircle(x + 15, 280 + wave, 12, C565(0xf0, 0xdc, 0xa8));
  if (!shellsDealt) townDealShells();
  if (pet.shellsToday < SHELLS_PER_DAY || pet.shellDay != pet.lastSeenEpoch / 86400)
    for (int i = 0; i < 3; i++) {
      fpEllipse(shellX[i], shellY[i], 12, 9, C565(0xf8, 0xc8, 0xd0));
      for (int k = -1; k <= 1; k++) gfx->drawLine(shellX[i], shellY[i] + 8, shellX[i] + k * 8, shellY[i] - 6, C565(0xc7, 0x5f, 0x80));
    }
  if (pet.castleDay == pet.lastSeenEpoch / 86400 && placeFx != FX_CASTLE) {   // today's castle (while it rises, the effect draws it)
    int cx = 360, cy = 300;
    gfx->fillRect(cx - 30, cy - 20, 60, 30, C565(0xe0, 0xc0, 0x80));
    for (int k = 0; k < 3; k++) gfx->fillRect(cx - 30 + k * 24, cy - 34, 12, 14, C565(0xe0, 0xc0, 0x80));
    gfx->fillRect(cx - 2, cy - 54, 3, 22, UI_INK);
    gfx->fillTriangle(cx + 1, cy - 54, cx + 16, cy - 48, cx + 1, cy - 42, UI_BAR_BAD);
  }
  fpDrawPet(150, 320, PMD_IDLE, 3);
}

static void libraryScene(uint32_t now) {
  drawIndoor(C565(0xe8, 0xd8, 0xb8), C565(0x9c, 0x6a, 0x40));
  for (int r = 0; r < 2; r++) for (int k = 0; k < 9; k++)  // shelves of books
    gfx->fillRect(70 + k * 36, 110 + r * 70, 26, 56, (k + r) % 3 == 0 ? UI_BAR_BAD : (k + r) % 3 == 1 ? C565(0x4f, 0x93, 0xc4) : UI_BAR_OK);
  if (townUntil && timeOn(now, townUntil) && townDex) {            // the open book: a Pokemon's page
    gfx->fillRoundRect(83, 112, 300, 170, 14, UI_WHITE);
    gfx->drawRoundRect(83, 112, 300, 170, 14, UI_INK);
    gfx->drawFastVLine(CX, 116, 162, UI_TRACK_TEXT);
    fpThumb(townDex, 158, 190, 2, false);
    const DexEntry &d = DEX_TBL[townDex];
    uiTextFit(UIF_SMALL, 300, 168, d.name, UI_INK, 1, 150);
    typeChipSmall(300, 186, d.type1);
    if (d.type2 < TYPE_COUNT) typeChipSmall(300, 224, d.type2);
  } else townUntil = 0;
  for (int k = 0; k < 3; k++)                                // dust in the light
    gfx->fillCircle(330 + (int)(sinf(now * 0.0009f + k * 2) * 40), 90 + (int)((now / 60 + k * 50) % 150), 1 + k % 2, C565(0xff, 0xf0, 0xc8));
  fpDrawPet(150, FP_GROUND, PMD_IDLE, 3);
}

static void musicScene(uint32_t now) {
  drawIndoor(C565(0x50, 0x3c, 0x78), C565(0x7e, 0x55, 0x30));
  gfx->fillRect(60, 300, 346, 20, C565(0xb0, 0x7a, 0x45));  // the stage
  for (int k = 0; k < 5; k++)                                 // spotlights
    gfx->fillTriangle(90 + k * 70, 90, 70 + k * 70 + (int)(sinf(now * 0.0015f + k) * 24), 300, 110 + k * 70 + (int)(sinf(now * 0.0015f + k) * 24), 300, lerp565(C565(0x50, 0x3c, 0x78), UI_WHITE, 1, 6));
  bool dancing = townUntil && timeOn(now, townUntil);
  int bob = dancing ? (int)(fabsf(sinf(now * 0.012f)) * 18) : 0;
  fpDrawPet(CX, 300 - bob, PMD_IDLE, 3);
  if (dancing) for (int k = 0; k < 4; k++) drawMap(SPR_CARE_NOTE, 16, 100 + k * 80, 130 + (int)(sinf(now * 0.004f + k) * 14), 2, false);
  else townUntil = 0;
  static const StrId SONG[3] = { S_SONG_1, S_SONG_2, S_SONG_3 };
  for (int i = 0; i < 3; i++) {                               // three songs on the jukebox
    int x = CX - 156 + i * 106;
    gfx->fillRoundRect(x, 326, 100, 40, 12, UI_BG_DAY);
    gfx->drawRoundRect(x, 326, 100, 40, 12, UI_INK);
    uiTextFit(UIF_TINY, x + 50, uiMidY(UIF_TINY, 326, 40), T(SONG[i]), UI_INK, 1, 92);
  }
}

static void contestScene(uint32_t now) {
  drawIndoor(C565(0xf8, 0xd4, 0xdc), C565(0xe0, 0x50, 0x60));
  static const int16_t JUDGE[3] = { 25, 39, 52 };            // Pikachu, Jigglypuff, Meowth judge
  for (int k = 0; k < 3; k++) fpThumb(JUDGE[k], 120 + k * 113, 136, 2, false);
  gfx->fillRect(60, 300, 346, 14, C565(0xb0, 0x7a, 0x45));
  fpDrawPet(CX, 300, PMD_IDLE, 3);
  char b[24];
  snprintf(b, sizeof(b), "%u  %u  %u", (unsigned)pet.ribbons[0], (unsigned)pet.ribbons[1], (unsigned)pet.ribbons[2]);
  static const uint16_t RC[3] = { C565(0xc0, 0x80, 0x40), C565(0xc0, 0xc8, 0xd0), C565(0xff, 0xcb, 0x05) };
  for (int k = 0; k < 3; k++) { gfx->fillCircle(150 + k * 83, 196, 12, RC[k]); gfx->drawCircle(150 + k * 83, 196, 12, UI_INK);
    char n[6]; snprintf(n, sizeof(n), "%u", (unsigned)pet.ribbons[k]); uiText(UIF_SMALL, 172 + k * 83, 204, n, UI_INK, 0); }
  (void)b;
  if (townShowResult && townUntil && timeOn(now, townUntil)) {
    static const uint16_t RCOL[4] = { UI_TRACK_TEXT, C565(0xc0, 0x80, 0x40), C565(0xc0, 0xc8, 0xd0), C565(0xff, 0xcb, 0x05) };
    gfx->fillCircle(CX, 240, 24, RCOL[townRibbon]);
    gfx->drawCircle(CX, 240, 24, UI_INK);
    char sc[8]; snprintf(sc, sizeof(sc), "%u", (unsigned)townScore);
    uiText(UIF_SMALL, CX, 248, sc, UI_INK, 1);
  } else townShowResult = false;
  uiTextFit(UIF_TINY, CX, 228 + (townShowResult ? 50 : 0), T(S_CONTEST_HINT), UI_INK, 1, 300);
}

// ---------- the Nursery ----------
bool nurPick = false;             // choosing the two parents
int16_t nurSelA = -1, nurSelB = -1;  // 0..5 party, then the box
uint8_t nurPage = 0;                 // which 18 box slots are shown under the party
uint32_t nurAskUntil = 0;         // GIVE BACK asked once, waiting for the second tap
#define NUR_COLS 6
#define NUR_CELL_X(c) (CX - 150 + (c) * 60)
#define NUR_CELL_Y(r) (150 + (r) * 56)
#define NUR_PER_PAGE 18
#define NUR_PAGES (BOX_SLOTS / NUR_PER_PAGE)
#define NUR_CELLS (PARTY_SLOTS + NUR_PER_PAGE)
static int nurIndex(int cell) { return cell < PARTY_SLOTS ? cell : cell + nurPage * NUR_PER_PAGE; }

static const PartyMon &nurMon(int i) { return i < PARTY_SLOTS ? party.slots[i] : party.box[i - PARTY_SLOTS]; }
static bool nurCanGo(const PartyMon &m) { return !m.empty() && m.dex <= DEX_COUNT && DEX_TBL[m.dex].rarity != R_LEGENDARIO && pet.lineBase(m.dex); }

// whether the scene shows an action button right now (else only LEAVE)
static bool nurHasAct() {
  if (nurPick) return true;
  if (pet.eggBred) return false;
  if (pet.nurseryBusy()) return pet.nurseryReady();
  return true;                    // LEAVE TWO, or GIVE BACK
}

// a parent's face: its thumbnail, or a circle in its colour when the SD has none
void nurFace(int16_t dex, int cx, int cy, int s, bool sil) {
  if (dex < 1 || dex > DEX_COUNT) return;
  if (fpThumb(dex, cx, cy, s, sil)) return;
  gfx->fillCircle(cx, cy, 14 * s, sil ? UI_TRACK_TEXT : DEX_TBL[dex].accent);
  gfx->drawCircle(cx, cy, 14 * s, UI_INK);
}

static void nurHeart(int x, int y, int r, uint16_t col) {
  gfx->fillCircle(x - r / 2, y, r / 2 + 1, col);
  gfx->fillCircle(x + r / 2, y, r / 2 + 1, col);
  gfx->fillTriangle(x - r - 1, y + 1, x + r + 1, y + 1, x, y + r + 2, col);
}

static void nurEgg(int cx, int cy, int s, float tilt) {
  int x = cx - 16 * s + (int)(tilt * 4), y = cy - 16 * s;
  drawMap(SPR_EGG, SPRITE_H, x, y, s, false);
}

static void nurseryScene(uint32_t now) {
  for (int y = 0; y < 230; y += 8) gfx->fillRect(0, y, 466, 8, lerp565(C565(0xb8, 0xe0, 0xf8), UI_WHITE, y, 460));
  gfx->fillRect(0, 230, 466, 236, C565(0x8c, 0xd0, 0x7c));
  for (int x = 40; x < 430; x += 36) {                       // the fence
    gfx->fillRect(x, 196, 12, 50, UI_WHITE);
    gfx->fillTriangle(x, 196, x + 12, 196, x + 6, 186, UI_WHITE);
  }
  gfx->fillRect(30, 208, 406, 8, UI_WHITE);
  gfx->fillRect(30, 230, 406, 8, UI_WHITE);
  const uint16_t pink = spriteColor('p');
  if (nurPick) {
    gfx->fillRoundRect(48, 84, 370, 270, 18, UI_WHITE);
    gfx->drawRoundRect(48, 84, 370, 270, 18, UI_INK);
    uiTextFit(UIF_SMALL, CX, 112, T(S_NUR_PICK_TITLE), UI_INK, 1, 210);
    uiText(UIF_SMALL, 80, 112, "<", UI_INK, 1);
    uiText(UIF_SMALL, 386, 112, ">", UI_INK, 1);
    char pg[10];
    snprintf(pg, sizeof(pg), "%u/%u", (unsigned)nurPage + 1, (unsigned)NUR_PAGES);
    uiText(UIF_TINY, CX, 129, pg, UI_TRACK_TEXT, 1);
    gfx->drawFastHLine(70, NUR_CELL_Y(0) + 28, 326, UI_TRACK_TEXT);   // the party above, the box below
    for (int cell = 0; cell < NUR_CELLS; cell++) {
      const int i = nurIndex(cell);
      int cx = NUR_CELL_X(cell % NUR_COLS), cy = NUR_CELL_Y(cell / NUR_COLS);
      const PartyMon &m = nurMon(i);
      if (m.empty()) { gfx->fillCircle(cx, cy, 4, UI_TRACK_TEXT); continue; }
      if (i == nurSelA || i == nurSelB) { gfx->fillCircle(cx, cy, 27, lerp565(UI_BAR_OK, UI_WHITE, 4, 8)); gfx->drawCircle(cx, cy, 27, UI_BAR_OK); }
      nurFace(m.dex, cx, cy, 1, !nurCanGo(m));
    }
    return;
  }
  if (pet.nurseryBusy()) {                                    // the two of them, together
    int bob = (int)(sinf(now * 0.004f) * 10);
    nurFace(pet.nursery.aDex, CX - 80 + bob, 290, 2, false);
    nurFace(pet.nursery.bDex, CX + 80 - bob, 290, 2, false);
    for (int k = 0; k < 3; k++) {
      int hy = 250 - (int)((now / 12 + k * 60) % 180);
      nurHeart(CX - 20 + k * 20, hy, 7, pink);
    }
    if (pet.nurseryReady()) nurEgg(CX, 330, 2, sinf(now * 0.01f));
    else {
      uint32_t left = pet.nurseryLeft();
      char b[40];
      snprintf(b, sizeof(b), "%s %luh %02lum", T(S_NUR_READY_IN), (unsigned long)(left / 3600), (unsigned long)(left % 3600 / 60));
      uiTextFit(UIF_SMALL, CX, 356, b, UI_INK, 1, 300);
    }
    return;
  }
  if (pet.nurseryHasEgg()) {                                  // the egg they left
    nurEgg(CX, 290, 3, sinf(now * 0.003f));
    nurFace(pet.nursery.eggA, CX - 120, 300, 1, false);
    nurFace(pet.nursery.eggB, CX + 120, 300, 1, false);
    uiTextFit(UIF_SMALL, CX, 158, T(pet.eggBred ? S_NUR_HOME : S_NUR_NEXT), UI_INK, 1, 300);
    return;
  }
  nurHeart(CX, 140, 16, pink);                                // nobody here yet
  uiTextFit(UIF_SMALL, CX, 300, T(pet.nurseryWeekUsed() ? S_NUR_WEEK : S_NUR_INFO), UI_INK, 1, 320);
}

static bool nurseryTap(int16_t x, int16_t y, bool act) {
  if (nurPick) {
    if (act) {
      if (nurSelA < 0 || nurSelB < 0) { sfxPlay(SFX_DENY); placeSay(T(S_NUR_PICK_TITLE)); return true; }
      uint8_t r = pet.nurseryDrop(nurMon(nurSelA), nurMon(nurSelB));
      if (r == NUR_OK) { sfxPlay(SFX_MEDAL); nurPick = false; placeSay(T(S_NUR_DROPPED)); }
      else { sfxPlay(SFX_DENY); placeSay(T(r == NUR_NO_COINS ? S_NOT_ENOUGH : r == NUR_TOO_SOON ? S_NUR_WEEK : S_NUR_CANT)); }
      return true;
    }
    if (y >= 86 && y <= 124 && (x < 120 || x > 346)) {
      nurPage = (uint8_t)((nurPage + (x < 120 ? NUR_PAGES - 1 : 1)) % NUR_PAGES);
      sfxPlay(SFX_TAP);
      return true;
    }
    for (int cell = 0; cell < NUR_CELLS; cell++) {
      const int i = nurIndex(cell);
      int cx = NUR_CELL_X(cell % NUR_COLS), cy = NUR_CELL_Y(cell / NUR_COLS);
      if (abs(x - cx) > 28 || abs(y - cy) > 26) continue;
      const PartyMon &m = nurMon(i);
      if (m.empty()) return true;
      if (!nurCanGo(m)) { sfxPlay(SFX_DENY); placeSay(T(S_NUR_CANT)); return true; }
      sfxPlay(SFX_TAP);
      if (i == nurSelA) nurSelA = -1;
      else if (i == nurSelB) nurSelB = -1;
      else if (nurSelA < 0) nurSelA = (int16_t)i;
      else nurSelB = (int16_t)i;
      return true;
    }
    return true;
  }
  if (!act) return true;
  if (pet.nurseryBusy()) {
    if (pet.nurseryCollect()) { sfxPlay(SFX_VICTORY); placeSay(T(S_NUR_GOT)); }
    return true;
  }
  if (pet.nurseryHasEgg()) {
    if (nurAskUntil && timeOn(millis(), nurAskUntil)) { nurAskUntil = 0; pet.nurseryGiveBack(); sfxPlay(SFX_TAP); }
    else { nurAskUntil = millis() + 3000; sfxPlay(SFX_TAP); placeSay(T(S_NUR_SURE)); }
    return true;
  }
  if (pet.nurseryWeekUsed()) { sfxPlay(SFX_DENY); placeSay(T(S_NUR_WEEK)); return true; }
  sfxPlay(SFX_TAP);
  nurPick = true; nurSelA = nurSelB = -1; nurPage = 0;
  placeMsgUntil = 0;
  return true;
}

static void jobsScene(uint32_t) {
  drawIndoor(C565(0xd8, 0xe8, 0xc8), C565(0xb0, 0x7a, 0x45));
  gfx->fillRoundRect(73, 104, 320, 230, 14, C565(0xc8, 0x9a, 0x60));   // the board
  static const StrId JOB[3] = { S_JOB_CAFE, S_JOB_FLOWERS, S_JOB_POST };
  for (int i = 0; i < 3; i++) {
    int y = 118 + i * 68;
    bool can = !pet.jobDoneToday();
    gfx->fillRoundRect(90, y, 286, 56, 10, can ? UI_WHITE : UI_TRACK_TEXT);
    gfx->drawRoundRect(90, y, 286, 56, 10, UI_INK);
    uiTextFit(UIF_SMALL, 104, y + 26, T(JOB[i]), UI_INK, 0, 170);
    uiTextFit(UIF_TINY, 360, y + 44, T(S_JOB_INFO), UI_INK, 2, 110);
  }
  if (pet.jobDoneToday() && placeFx != FX_JOB) uiTextFit(UIF_SMALL, CX, 356, T(S_JOB_TOMORROW), UI_INK, 1, 300);
  {                                                       // the clock on the wall
    uint32_t now = millis();
    gfx->fillCircle(410, 100, 16, UI_WHITE);
    gfx->drawCircle(410, 100, 16, UI_INK);
    float a = now * 0.0006f;
    gfx->drawLine(410, 100, 410 + (int)(sinf(a) * 12), 100 - (int)(cosf(a) * 12), UI_INK);
  }
}

void typeChipSmall(int cx, int y, uint8_t t) {
  const char *n = typeName(t);
  int w = uiTextWidth(UIF_TINY, n) + 16;
  gfx->fillRoundRect(cx - w / 2, y, w, 30, 10, TYPE_COL[t]);
  uiText(UIF_TINY, cx, uiMidY(UIF_TINY, y, 30), n, UI_WHITE, 1);
}

bool renderPlaceTown() {
  uint32_t now = millis();
  StrId act = S_CASTLE, title = S_PLACE_BEACH;
  bool on = true, buttons = true;
  switch (placeScene) {
    case PLACE_BEACH: beachScene(now); act = S_CASTLE; on = pet.castleDay != pet.lastSeenEpoch / 86400; break;
    case PLACE_LIBRARY: libraryScene(now); act = S_READ; title = S_PLACE_LIBRARY; break;
    case PLACE_MUSIC: musicScene(now); title = S_PLACE_MUSIC; buttons = false; break;
    case PLACE_CONTEST: contestScene(now); act = S_ENTER_CONTEST; on = !pet.contestDoneThisWeek(); title = S_PLACE_CONTEST; break;
    case PLACE_JOBS: jobsScene(now); title = S_PLACE_JOBS; buttons = false; break;
    case PLACE_NURSERY:
      nurseryScene(now); title = S_PLACE_NURSERY; buttons = nurHasAct();
      act = nurPick ? S_NUR_PAY : pet.nurseryBusy() ? S_NUR_TAKE : pet.nurseryHasEgg() ? S_NUR_GIVE : S_NUR_PICK;
      on = nurPick ? (nurSelA >= 0 && nurSelB >= 0) : (pet.nurseryBusy() || pet.nurseryHasEgg() || !pet.nurseryWeekUsed());
      break;
    default: return false;
  }
  uiTextFit(UIF_MID, CX, 52, T(title), placeScene == PLACE_MUSIC ? UI_WHITE : UI_INK, 1, 300);
  if (buttons) townButtons(act, on);
  else {                                                    // only BACK
    int x = PLACE_BACK_X - 64;
    gfx->fillRoundRect(x, PLACE_BTN_Y, PLACE_BTN_W, PLACE_BTN_H, 12, UI_WHITE);
    gfx->drawRoundRect(x, PLACE_BTN_Y, PLACE_BTN_W, PLACE_BTN_H, 12, UI_INK);
    uiTextFit(UIF_SMALL, x + PLACE_BTN_W / 2, uiMidY(UIF_SMALL, PLACE_BTN_Y, PLACE_BTN_H), T(S_LEAVE), UI_INK, 1, PLACE_BTN_W - 10);
  }
  drawPlaceMsg();
  drawFpToast();
  gfx->flush();
  return true;
}

bool placeTapTown(int16_t x, int16_t y) {
  if (placeScene < PLACE_BEACH || placeScene > PLACE_NURSERY || placeScene == PLACE_ARCADE) return false;
  bool inBtnRow = y >= PLACE_BTN_Y && y <= PLACE_BTN_Y + PLACE_BTN_H;
  bool backOnly = placeScene == PLACE_MUSIC || placeScene == PLACE_JOBS || (placeScene == PLACE_NURSERY && !nurHasAct());
  if (placeScene == PLACE_NURSERY && nurPick && (y < 72 || (inBtnRow && x >= PLACE_BACK_X && x <= PLACE_BACK_X + PLACE_BTN_W))) {
    sfxPlay(SFX_TAP); nurPick = false; return true;          // out of the picker, still in the Nursery
  }
  int bx = backOnly ? PLACE_BACK_X - 64 : PLACE_BACK_X;
  if (y < 72 || (inBtnRow && x >= bx && x <= bx + PLACE_BTN_W)) {
    sfxPlay(SFX_TAP); placeScene = PLACE_NONE; townUntil = 0; shellsDealt = false; nurPick = false; nurAskUntil = 0; return true;
  }
  bool act = !backOnly && inBtnRow && x >= PLACE_ACT_X && x <= PLACE_ACT_X + PLACE_BTN_W;
  switch (placeScene) {
    case PLACE_BEACH:
      if (act) {
        if (pet.buildCastle()) { sfxPlay(SFX_MEDAL); placeSay(T(S_CASTLE_DONE)); fxStart(FX_CASTLE); }
        else { sfxPlay(SFX_DENY); placeSay(T(S_CASTLE_AGAIN)); }
        return true;
      }
      for (int i = 0; i < 3; i++) {
        if (abs(x - shellX[i]) > 22 || abs(y - shellY[i]) > 20) continue;
        if (pet.findShell()) { sfxPlay(SFX_MEDAL); placeSay(T(S_SHELL_FOUND)); fxStart(FX_SHELL, shellX[i], shellY[i]); shellX[i] = (int16_t)(100 + random(266)); shellY[i] = (int16_t)(300 + random(60)); }
        else { sfxPlay(SFX_DENY); placeSay(T(S_SHELLS_DONE)); }
        return true;
      }
      return true;
    case PLACE_LIBRARY:
      if (!act) return true;
      if (!pet.readBook()) { sfxPlay(SFX_DENY); placeSay(T(S_BOOKS_DONE)); return true; }
      townDex = 0;
      for (int t = 0; t < 40 && !townDex; t++) { int16_t c = (int16_t)(1 + random(DEX_COUNT)); if (regionAvailable(regionOfDex(c)) && thumbs.get(c)) townDex = c; }
      if (!townDex) townDex = 25;
      townUntil = millis() + 7000;
      placeMsgUntil = 0;
      fxStart(FX_BOOK);
      sfxPlay(SFX_TAP);
      return true;
    case PLACE_MUSIC:
      if (y >= 326 && y <= 366) for (int i = 0; i < 3; i++) {
        int sx = CX - 156 + i * 106;
        if (x < sx || x > sx + 100) continue;
        if (!pet.playSong()) { sfxPlay(SFX_DENY); placeSay(T(S_SONGS_DONE)); return true; }
        static const uint8_t TUNE[3] = { MUS_BATTLE, MUS_VICTORY, MUS_LULLABY };
        audioMusic(TUNE[i]);
        songAt = millis() ? millis() : 1;
        townUntil = millis() + 8000;
        placeMsgUntil = 0;
        return true;
      }
      return true;
    case PLACE_CONTEST:
      if (!act) return true;
      if (pet.contestDoneThisWeek()) { sfxPlay(SFX_DENY); placeSay(T(S_CONTEST_DONE)); return true; }
      {
        townScore = (uint8_t)min(255, pet.contestScore() + (int)random(21));
        townRibbon = pet.enterContest(townScore);
        fxStart(FX_JUDGES);
        static const StrId RES[4] = { S_RIB_NONE, S_RIB_BRONZE, S_RIB_SILVER, S_RIB_GOLD };
        sfxPlay(townRibbon ? SFX_VICTORY : SFX_TAP);
        placeSay(T(RES[townRibbon]));
        townShowResult = true;
        townUntil = millis() + 6000;
      }
      return true;
    case PLACE_NURSERY:
      return nurseryTap(x, y, act);
    case PLACE_JOBS:
      for (int i = 0; i < 3; i++) {
        int jy = 118 + i * 68;
        if (x < 90 || x > 376 || y < jy || y > jy + 56) continue;
        if (pet.startJob((uint8_t)(JOB_CAFE + i))) { sfxPlay(SFX_TAP); fxStart(FX_JOB); }   // off it goes, out of the door (drawPlaceFx closes the place)
        else { sfxPlay(SFX_DENY); placeSay(T(pet.jobDoneToday() ? S_JOB_TOMORROW : S_TOO_TIRED)); }
        return true;
      }
      return true;
  }
  return true;
}

// ---------- the mailbox ----------

void renderMail() {
  drawPanelBase();
  uiTextFit(UIF_MID, CX, PANEL_Y + 36, T(S_MAIL), UI_INK, 1, PANEL_W - 80);
  if (!mailShown) {
    uiTextFit(UIF_SMALL, CX, PANEL_Y + 160, T(S_NO_MAIL), UI_TRACK_TEXT, 1, PANEL_W - 60);
    gfx->flush();
    return;
  }
  // an envelope, and the letter written across a few lines
  gfx->fillRoundRect(CX - 40, PANEL_Y + 56, 80, 52, 6, C565(0xf8, 0xe8, 0xc8));
  gfx->drawRoundRect(CX - 40, PANEL_Y + 56, 80, 52, 6, UI_INK);
  gfx->drawLine(CX - 40, PANEL_Y + 56, CX, PANEL_Y + 86, UI_INK);
  gfx->drawLine(CX + 40, PANEL_Y + 56, CX, PANEL_Y + 86, UI_INK);
  static const StrId L[LETTER_KINDS] = { S_LETTER_1, S_LETTER_2, S_LETTER_3, S_LETTER_4, S_LETTER_5, S_LETTER_6 };
  const char *t = T(L[(mailShown - 1) % LETTER_KINDS]);
  char line[64];
  int y = PANEL_Y + 146, start = 0, n = (int)strlen(t);
  while (start < n && y < PANEL_Y + 290) {                  // word wrap to the panel
    int end = n, best = -1;
    for (int k = start; k <= n; k++) {
      if (k == n || t[k] == ' ') {
        int len = k - start;
        if (len >= (int)sizeof(line)) break;
        memcpy(line, t + start, len); line[len] = 0;
        if (uiTextWidth(UIF_SMALL, line) > PANEL_W - 60) break;
        best = k;
        if (k == n) break;
      }
    }
    end = best > start ? best : n;
    int len = end - start; if (len >= (int)sizeof(line)) len = sizeof(line) - 1;
    memcpy(line, t + start, len); line[len] = 0;
    uiText(UIF_SMALL, CX, y, line, UI_INK, 1);
    y += 30;
    start = end + 1;
  }
  gfx->flush();
}

// ---------- away at work ----------

static_assert(TRIP_CALL_H >= UI_TAP_MIN, "a finger has to fit");
void drawAwaySign() {
  static const StrId JOB[JOB_KINDS + 1] = { S_AT_WORK, S_JOB_CAFE, S_JOB_FLOWERS, S_JOB_POST, S_ON_TRIP };
  int x = CX - 90, y = PET_GROUND - 120;
  gfx->fillRect(CX - 4, y + 70, 8, 50, C565(0x7e, 0x55, 0x30));          // a little signpost
  gfx->fillRoundRect(x, y, 180, 76, 10, C565(0xc8, 0x9a, 0x60));
  gfx->drawRoundRect(x, y, 180, 76, 10, UI_INK);
  uiTextFit(UIF_SMALL, CX, y + 28, T(JOB[pet.jobKind % (JOB_KINDS + 1)]), UI_INK, 1, 166);
  uint32_t back = pet.jobUntil;
  char b[32];
  snprintf(b, sizeof(b), T(S_BACK_AT_FMT), (unsigned)((back / 3600) % 24), (unsigned)((back / 60) % 60));
  uiTextFit(UIF_TINY, CX, y + 58, b, UI_INK, 1, 166);
  if (pet.onTrip()) {                                      // she can always have it back
    gfx->fillRoundRect(CX - TRIP_CALL_W / 2, TRIP_CALL_Y, TRIP_CALL_W, TRIP_CALL_H, 12, UI_WHITE);
    gfx->drawRoundRect(CX - TRIP_CALL_W / 2, TRIP_CALL_Y, TRIP_CALL_W, TRIP_CALL_H, 12, UI_INK);
    uiTextFit(UIF_SMALL, CX, uiMidY(UIF_SMALL, TRIP_CALL_Y, TRIP_CALL_H), T(S_TRIP_CALL), UI_INK, 1, TRIP_CALL_W - 12);
  }
}

// ===========================================================================
// Phase 19: the weekly story quest, on the missions panel's second face, and the
// Halloween and winter decorations on the main screen.
// ===========================================================================

void renderQuest() {
  pet.questRoll();
  static const StrId QT[QUEST_COUNT] = { S_QUEST_1, S_QUEST_2, S_QUEST_3, S_QUEST_4, S_QUEST_5, S_QUEST_6,
                                         S_QUEST_7, S_QUEST_8, S_QUEST_9, S_QUEST_10, S_QUEST_11, S_QUEST_12 };
  static const StrId QK[QK_COUNT] = { S_QK_PARK, S_QK_BEACH, S_QK_READ, S_QK_FISH, S_QK_COOK, S_QK_MEAL, S_QK_ADV, S_QK_CENTER,
                                      S_QK_BATH, S_QK_SONG, S_QK_GAME, S_QK_STUDY, S_MIS_GARDEN, S_QK_CHORE, S_MIS_NAP, S_MIS_TEETH,
                                      S_MIS_QUIZ, S_MIS_CAPSULE, S_QK_SHOP, S_QK_TICKETS, S_QK_STEPS, S_MIS_FEED_FAV };
  // Pikachu, Meowth, Chansey, Jigglypuff, Bulbasaur, Psyduck, Snorlax, Eevee, Squirtle, Magikarp, Clefairy, Abra
  static const int16_t WHO[QUEST_COUNT] = { 25, 52, 113, 39, 1, 54, 143, 133, 7, 129, 35, 63 };
  uint8_t q = pet.questToday();
  const UiFont *rf = &UIF_SMALL;                 // one size for all four rows: small if they all fit
  for (uint8_t i = 0; i < QUEST_STEPS; i++)
    if (uiTextWidth(UIF_SMALL, T(QK[Pet::questStepKind(q, i) % QK_COUNT])) > PANEL_W - 80) rf = &UIF_TINY;
  fpThumb(WHO[q], PANEL_X + 36, PANEL_Y + 72, 1, false);
  uiTextFit(UIF_SMALL, PANEL_X + 62, uiMidY(UIF_SMALL, PANEL_Y + 52, 38), T(QT[q]), UI_INK, 0, PANEL_W - 80);
  for (uint8_t i = 0; i < QUEST_STEPS; i++) {
    int y = PANEL_Y + 92 + i * 46;
    bool done = pet.questStep > i, next = pet.questStep == i;
    gfx->fillRoundRect(PANEL_X + 14, y, PANEL_W - 28, 42, 12, done ? lerp565(UI_BAR_OK, UI_WHITE, 5, 8) : next ? UI_BG_DAY : UI_WHITE);
    gfx->drawRoundRect(PANEL_X + 14, y, PANEL_W - 28, 42, 12, done || next ? UI_INK : UI_TRACK_TEXT);
    int cx = PANEL_X + 34, cy = y + 21;
    if (done) drawCheck(cx, cy, 11, true);
    else { char n[2] = { (char)('1' + i), 0 }; gfx->drawCircle(cx, cy, 11, UI_INK); uiText(UIF_TINY, cx, cy + 5, n, UI_INK, 1); }
    uiTextFit(*rf, PANEL_X + 54, uiMidY(*rf, y, 42), T(QK[Pet::questStepKind(q, i) % QK_COUNT]), done || next ? UI_INK : UI_TRACK_TEXT, 0, PANEL_W - 80);
  }
  if (pet.questStep < QUEST_STEPS && !pet.questStepReady())
    uiTextFit(UIF_TINY, CX, uiMidY(UIF_TINY, PANEL_Y + 276, 22), T(S_QUEST_NEXT_DAY), UI_TRACK_TEXT, 1, PANEL_W - 60);
  gfx->flush();
}

void drawSeasonDecor() {
  if (pet.isEgg() || pet.sceneryPick == SCENERY_ROOM) return;
  EventId e = pet.eventToday();
  if (e == EVENT_HALLOWEEN) {                              // pumpkins in the grass, a little ghost
    for (int k = 0; k < 2; k++) {
      int x = k ? 392 : 74, y = PET_GROUND - 14;
      fpEllipse(x, y, 18, 14, C565(0xf5, 0x86, 0x3d));
      gfx->fillRect(x - 2, y - 20, 4, 8, C565(0x3c, 0x8a, 0x4c));
      gfx->fillTriangle(x - 9, y - 4, x - 3, y - 4, x - 6, y - 10, UI_INK);
      gfx->fillTriangle(x + 3, y - 4, x + 9, y - 4, x + 6, y - 10, UI_INK);
      gfx->fillRect(x - 8, y + 4, 16, 3, UI_INK);
    }
    int gy = 170 + (int)(sinf(millis() * 0.002f) * 10);
    gfx->fillCircle(96, gy, 16, UI_WHITE);
    gfx->fillRect(80, gy, 33, 18, UI_WHITE);
    gfx->fillCircle(90, gy - 3, 3, UI_INK);
    gfx->fillCircle(102, gy - 3, 3, UI_INK);
  } else if (e == EVENT_WINTER) {                          // a snowman beside the creature
    int x = 386, y = PET_GROUND;
    gfx->fillCircle(x, y - 22, 22, UI_WHITE);
    gfx->fillCircle(x, y - 56, 15, UI_WHITE);
    gfx->drawCircle(x, y - 22, 22, C565(0xb8, 0xd8, 0xe8));
    gfx->drawCircle(x, y - 56, 15, C565(0xb8, 0xd8, 0xe8));
    gfx->fillCircle(x - 5, y - 60, 2, UI_INK);
    gfx->fillCircle(x + 5, y - 60, 2, UI_INK);
    gfx->fillTriangle(x, y - 56, x + 12, y - 54, x, y - 52, C565(0xf5, 0x86, 0x3d));
    gfx->fillRect(x - 14, y - 76, 28, 6, UI_INK);
    gfx->fillRect(x - 9, y - 92, 18, 16, UI_INK);
  }
}

// ===========================================================================
// The photo album and the places' music. Photos are taken of the main screen
// at big moments (a trophy, a birthday, a finished quest, an evolution) or with
// PHOTO in the album, and kept on the SD card (albumSave in sdmon.cpp).
// ===========================================================================

#define AL_NAV_Y 420
#define AL_PHOTO_X CX
#define AL_PHOTO_W 120
#define AL_TOOL_Y 70                 // the star and the bin, either side of the top
#define AL_STAR_X (CX - 100)
#define AL_BIN_X (CX + 100)
#define AL_DLG_X 73
#define AL_DLG_Y 120
#define AL_DLG_W 320
#define AL_DLG_H 230
#define AL_BTN_X 103
#define AL_BTN_W 260
#define AL_BTN_H 44
#define AL_BTN_Y(i) (AL_DLG_Y + 56 + (i) * 54)
#define AL_YES_X 103
#define AL_NO_X 243
#define AL_YN_W 120
#define AL_YN_Y (AL_DLG_Y + 150)

// a five-pointed star: filled, or just its outline
static void drawStar(int cx, int cy, int r, uint16_t col, bool filled) {
  int px[10], py[10];
  for (int k = 0; k < 10; k++) {
    float a = -1.5708f + k * 0.6283f;
    float rr = (k & 1) ? r * 0.45f : r;
    px[k] = cx + (int)(cosf(a) * rr); py[k] = cy + (int)(sinf(a) * rr);
  }
  for (int k = 0; k < 10; k++) {
    int n = (k + 1) % 10;
    if (filled) gfx->fillTriangle(cx, cy, px[k], py[k], px[n], py[n], col);
    gfx->drawLine(px[k], py[k], px[n], py[n], filled ? UI_INK : col);
  }
}

static void drawBin(int cx, int cy, uint16_t col) {
  gfx->fillRect(cx - 4, cy - 14, 8, 3, col);           // the handle
  gfx->fillRect(cx - 12, cy - 11, 24, 4, col);         // the lid
  gfx->fillRoundRect(cx - 9, cy - 5, 18, 20, 3, col);  // the can
  for (int k = -1; k <= 1; k++) gfx->drawFastVLine(cx + k * 5, cy - 2, 14, UI_WHITE);
}

static void albumButton(int x, int y, int w, int h, uint16_t fill, StrId label, uint16_t ink) {
  gfx->fillRoundRect(x, y, w, h, 12, fill);
  gfx->drawRoundRect(x, y, w, h, 12, UI_INK);
  uiTextFit(UIF_SMALL, x + w / 2, uiMidY(UIF_SMALL, y, h), T(label), ink, 1, w - 12);
}

void renderAlbum() {
  gfx->fillScreen(RGB565_BLACK);
  uint8_t n = albumCount();
  if (n && albumIdx < n) {
    uint16_t *b = albumBuffer();
    if (albumShown != albumIdx && b && albumLoad(albumIdx, b)) albumShown = albumIdx;
    if (albumShown == albumIdx && b) {                    // twice the size: the whole screen again
      uint16_t *fb = gfx->getFramebuffer();
      for (int y = 0; y < ALBUM_W; y++) {
        uint16_t *r0 = fb + (y * 2) * 466, *r1 = r0 + 466;
        const uint16_t *src = b + y * ALBUM_W;
        for (int x = 0; x < ALBUM_W; x++) { uint16_t c = src[x]; r0[x * 2] = r0[x * 2 + 1] = r1[x * 2] = r1[x * 2 + 1] = c; }
      }
    }
    char t[12];
    snprintf(t, sizeof(t), "%u/%u", (unsigned)(albumIdx + 1), (unsigned)n);
    bool fav = albumIsFav(albumIdx);
    gfx->fillRoundRect(CX - 40, 24, 80, 30, 12, UI_WHITE);
    uiText(UIF_SMALL, CX, 46, t, UI_INK, 1);
    if (fav) drawStar(CX + 56, 39, 11, C565(0xff, 0xd9, 0x5e), true);
    for (int k = 0; k < 2; k++) {                          // the star and the bin
      int cx = k ? AL_BIN_X : AL_STAR_X;
      gfx->fillCircle(cx, AL_TOOL_Y, 24, UI_WHITE);
      gfx->drawCircle(cx, AL_TOOL_Y, 24, UI_INK);
    }
    drawStar(AL_STAR_X, AL_TOOL_Y + 1, 15, fav ? C565(0xff, 0xd9, 0x5e) : UI_INK, fav);
    drawBin(AL_BIN_X, AL_TOOL_Y + 1, UI_BAR_BAD);
  } else {
    uiTextFit(UIF_MID, CX, 220, T(S_NO_PHOTOS), UI_WHITE, 1, 320);
  }
  for (int k = 0; k < 2; k++) {                            // previous / next
    int cx = k ? CX + 110 : CX - 110;
    gfx->fillCircle(cx, AL_NAV_Y - 20, 22, UI_WHITE);
    gfx->drawCircle(cx, AL_NAV_Y - 20, 22, UI_INK);
    int d = k ? 1 : -1;
    gfx->fillTriangle(cx + d * 9, AL_NAV_Y - 20, cx - d * 7, AL_NAV_Y - 30, cx - d * 7, AL_NAV_Y - 10, UI_INK);
  }
  gfx->fillRoundRect(AL_PHOTO_X - AL_PHOTO_W / 2, AL_NAV_Y - 40, AL_PHOTO_W, 40, 14, UI_BAR_OK);
  uiTextFit(UIF_SMALL, AL_PHOTO_X, uiMidY(UIF_SMALL, AL_NAV_Y - 40, 40), T(S_TAKE_PHOTO), UI_WHITE, 1, AL_PHOTO_W - 10);
  if (albumDlg) {                                          // the delete questions
    gfx->fillRoundRect(AL_DLG_X, AL_DLG_Y, AL_DLG_W, AL_DLG_H, 18, UI_WHITE);
    gfx->drawRoundRect(AL_DLG_X, AL_DLG_Y, AL_DLG_W, AL_DLG_H, 18, UI_INK);
    gfx->drawRoundRect(AL_DLG_X + 1, AL_DLG_Y + 1, AL_DLG_W - 2, AL_DLG_H - 2, 17, UI_INK);
    if (albumDlg == 1) {
      uiTextFit(UIF_SMALL, CX, uiMidY(UIF_SMALL, AL_DLG_Y + 10, 40), T(S_DEL_PHOTO_Q), UI_INK, 1, AL_DLG_W - 30);
      albumButton(AL_BTN_X, AL_BTN_Y(0), AL_BTN_W, AL_BTN_H, UI_BAR_BAD, S_DELETE, UI_WHITE);
      albumButton(AL_BTN_X, AL_BTN_Y(1), AL_BTN_W, AL_BTN_H, UI_BAR_WARN, S_DELETE_ALL, UI_INK);
      albumButton(AL_BTN_X, AL_BTN_Y(2), AL_BTN_W, AL_BTN_H, UI_BG_DAY, S_CANCEL, UI_INK);
    } else {
      gfx->fillCircle(CX, AL_DLG_Y + 46, 20, UI_BAR_WARN);
      drawBin(CX, AL_DLG_Y + 47, UI_WHITE);
      uiTextFit(UIF_SMALL, CX, uiMidY(UIF_SMALL, AL_DLG_Y + 80, 50), T(S_DEL_ALL_Q), UI_INK, 1, AL_DLG_W - 30);
      albumButton(AL_YES_X, AL_YN_Y, AL_YN_W, 54, UI_BAR_BAD, S_YES, UI_WHITE);
      albumButton(AL_NO_X, AL_YN_Y, AL_YN_W, 54, UI_BG_DAY, S_NO, UI_INK);
    }
  }
  drawFpToast();
  gfx->flush();
}

static bool inBox(int16_t x, int16_t y, int bx, int by, int bw, int bh) { return x >= bx && x <= bx + bw && y >= by && y <= by + bh; }

// after a delete: stay on the photo that slid into this place, or the last one
static void albumAfterDelete() {
  uint8_t n = albumCount();
  if (albumIdx >= n) albumIdx = n ? n - 1 : 0;
  albumShown = 255;
  sfxPlay(SFX_TAP);
  fpShowToast(S_PHOTO_DELETED, UI_BAR_OK);
}

void albumTap(int16_t x, int16_t y) {
  uint8_t n = albumCount();
  if (albumDlg == 1) {                                     // delete: this one / all / cancel
    if (inBox(x, y, AL_BTN_X, AL_BTN_Y(0), AL_BTN_W, AL_BTN_H)) { albumDlg = 0; if (albumDelete(albumIdx)) albumAfterDelete(); return; }
    if (inBox(x, y, AL_BTN_X, AL_BTN_Y(1), AL_BTN_W, AL_BTN_H)) { albumDlg = 2; sfxPlay(SFX_TAP); return; }
    albumDlg = 0; sfxPlay(SFX_TAP);                        // CANCEL, or anywhere else
    return;
  }
  if (albumDlg == 2) {                                     // all but the favourites: sure?
    albumDlg = 0;
    if (inBox(x, y, AL_YES_X, AL_YN_Y, AL_YN_W, 54) && albumDeleteAllButFav()) albumAfterDelete();
    else sfxPlay(SFX_TAP);
    return;
  }
  if (n && abs(y - AL_TOOL_Y) <= 30) {
    if (abs(x - AL_STAR_X) <= 30) {                         // the star: a favourite, or not
      if (albumToggleFav(albumIdx)) sfxPlay(albumIsFav(albumIdx) ? SFX_HEART : SFX_TAP);
      else { sfxPlay(SFX_DENY); fpShowToast(S_FAV_FULL_FMT, UI_BAR_WARN); fpToastNum = ALBUM_FAV_MAX; }
      return;
    }
    if (abs(x - AL_BIN_X) <= 30) { albumDlg = 1; sfxPlay(SFX_TAP); return; }
  }
  if (y >= AL_NAV_Y - 44 && y <= AL_NAV_Y + 4) {
    if (abs(x - (CX - 110)) <= 28 && n) { albumIdx = (uint8_t)((albumIdx + n - 1) % n); sfxPlay(SFX_TAP); return; }
    if (abs(x - (CX + 110)) <= 28 && n) { albumIdx = (uint8_t)((albumIdx + 1) % n); sfxPlay(SFX_TAP); return; }
    if (abs(x - AL_PHOTO_X) <= AL_PHOTO_W / 2) {           // PHOTO: back to the pet, and snap it
      sfxPlay(SFX_TAP);
      albumOpen = false; diaryOpen = false;
      photoPending = true;
      return;
    }
  }
  albumOpen = false;                                       // anywhere else: back to the diary
}

// each place hums its own tune, softly, while you are there
// A place's tune plays for 5 seconds and stops. It used to loop for as long as she stayed,
// and studying at school can take many minutes.
#define PLACE_TUNE_MS 5000
void placeMusicTick() {
  static uint8_t lastScene = 0;
  static uint32_t tuneAt = 0;
  if (tuneAt && audioMusicNow() >= MUS_TWINKLE && timeUp(millis(), tuneAt + PLACE_TUNE_MS)) { audioMusic(MUS_NONE); tuneAt = 0; }
  // A song from the music hall used to play on until it ended or, for the battle tune, for ever,
  // and leaving the hall did not stop it. It plays 8 seconds, or until she walks out.
  if (songAt && (timeUp(millis(), songAt + 8000) || placeScene != PLACE_MUSIC)) {
    if (audioMusicNow() >= MUS_BATTLE && audioMusicNow() <= MUS_LULLABY) audioMusic(MUS_NONE);
    songAt = 0;
  }
  if (placeScene == lastScene) return;
  uint8_t tune = MUS_NONE;
  switch (placeScene) {
    case PLACE_PARK: tune = MUS_TWINKLE; break;
    case PLACE_SCHOOL: tune = MUS_FRERE; break;
    case PLACE_GARDEN: case PLACE_LAKE: tune = MUS_ODE; break;
    case PLACE_BEACH: tune = MUS_CUCARACHA; break;
    default: break;
  }
  uint8_t now = audioMusicNow();
  bool placeTune = now >= MUS_TWINKLE;
  if (tune) { audioMusic(tune); tuneAt = millis() ? millis() : 1; }
  else if (placeTune) { audioMusic(MUS_NONE); tuneAt = 0; }   // left a place: quiet again
  lastScene = placeScene;
}

// See sweepTimer() in pet.h for why these need sweeping.
void sweepOldTimers(uint32_t now) {
  pet.sweepOldTimers(now);
  uint32_t *const timers[] = {
    &confirmUntil, &choiceUntil, &feedMenuUntil, &partyBannerUntil, &bathUntil, &sweepUntil,
    &gameUntil, &gameOverUntil, &sackUntil, &sackOverUntil, &spdUntil, &spdOverUntil,
    &btlLungeUntil[0], &btlLungeUntil[1], &btlHitUntil[0], &btlHitUntil[1],
    &btlFaintUntil[0], &btlFaintUntil[1], &btlEnterUntil[0], &btlEnterUntil[1],
    &fpToastUntil, &fpOverUntil, &scrubDoneUntil, &placeAnimUntil, &placeMsgUntil,
    &capShakeUntil, &studyEnd, &quizFlashUntil, &teethEnd, &talkUntil, &talkNextAt,
    &alarmNextTune, &townUntil, &nurAskUntil,
  };
  for (uint32_t *t : timers) sweepTimer(*t, now);
}
