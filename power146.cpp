// Battery and PWR button for the Waveshare ESP32-S3-Touch-LCD-1.46, behind the same
// functions (rtcbat.h) that the AXP2101 provides on the other boards. The RTC half of
// rtcbat.cpp is shared.
//
// This board has no power-management chip: the battery is one ADC pin, PWR is a plain
// button, and NOTHING reports charging or 5 V. A USB computer is seen from its data
// lines; a wall charger is not, so on one the game behaves as if on battery.
#include "pin_config.h"
#ifdef TP_BOARD_146
#include <Arduino.h>
#include <HWCDC.h>
#include <Preferences.h>
#include <driver/gpio.h>
#include <esp_timer.h>
#include "batcurve.h"
#include "batgauge.h"
#include "rtcbat.h"
#include "board146.h"

// ---------- battery ----------
static BatGauge batGauge;   // the percentage shown (see batgauge.h)
static BatMonitor batMon;   // the power-off rule
static bool monDischarging = false;
static uint32_t powerCacheT = 0;
static int cachedPct = -1;
static bool cachedCharging = false, cachedUsb = true;
static int savedPct = -2;
static uint32_t savedAt = 0;

static int readBatteryMv() {
  uint32_t sum = 0;
  for (int i = 0; i < 8; i++) sum += analogReadMilliVolts(BAT_ADC);
  return (int)(sum * 3 / 8 / 0.990476f);   // 200K/100K divider; Waveshare's calibration factor
}

bool batBegin() {
  analogReadResolution(12);
  pinMode(BAT_ADC, INPUT);
  Preferences bp;                         // the value shown before the last reboot
  bp.begin("tamapoke", true);
  batGauge.restore(bp.getChar("bpc", -1));
  bp.end();
  return true;
}

void pmuEnablePanel() { boardPanelReset(); }   // called right before gfx->begin()

static void saveGauge(bool force) {
  const int v = batGauge.shown;
  if (v < 0 || v == savedPct) return;
  uint32_t now = millis();
  if (!force && (now - savedAt < 300000UL || (savedPct >= 0 && abs(v - savedPct) < 2 && v != 100 && v != 0))) return;
  Preferences bp;
  if (!bp.begin("tamapoke", false)) return;
  bp.putChar("bpc", (int8_t)v);
  bp.end();
  savedPct = v; savedAt = now ? now : 1;
}

struct BatLogRow { uint16_t mv, slow; uint8_t chg, usb, gauge, shown; };
#define BATLOG_N 720
static BatLogRow batLogRing[BATLOG_N];
static uint16_t batLogHead = 0, batLogCnt = 0;
static uint32_t batLogAt = 0;

static void refreshPower() {
  const uint32_t now = millis();
  if (powerCacheT && now - powerCacheT < 2000) return;
  powerCacheT = now ? now : 1;
  const int mv = readBatteryMv();
  const bool conn = mv > 2500;
  const bool host = HWCDC::isPlugged();
  cachedUsb = host || !conn;                    // no battery: something else is powering us
  cachedCharging = host && conn && mv < 4150;
  const BatChg st = !cachedUsb ? BG_DISCHARGE : cachedCharging ? BG_CHARGING : BG_USB_IDLE;
  if (!conn) {
    cachedPct = -1;
    batMon.reset();
    batGauge.reset();
  } else {
    const bool discharging = !cachedUsb;
    if (discharging != monDischarging) { batMon.reset(); monDischarging = discharging; }
    // A clear jump up while "on battery" means a wall charger was plugged in.
    if (discharging && batMon.smoothMv && mv > batMon.smoothMv + 120) batMon.reset();
    cachedPct = batGauge.sample(mv, st, now);
    if (discharging) batMon.sample(mv, now);
    saveGauge(false);
  }
  if (!batLogAt || now - batLogAt >= 60000UL) {   // one row a minute
    batLogAt = now ? now : 1;
    BatLogRow &r = batLogRing[batLogHead];
    r.mv = (uint16_t)(conn ? mv : 0); r.slow = (uint16_t)batGauge.slowMv; r.chg = (uint8_t)st; r.usb = cachedUsb ? 1 : 0;
    r.gauge = 255;                                 // no PMU gauge on this board
    r.shown = (uint8_t)(batGauge.shown < 0 ? 255 : batGauge.shown);
    batLogHead = (batLogHead + 1) % BATLOG_N; if (batLogCnt < BATLOG_N) batLogCnt++;
  }
}

int batPercent() { refreshPower(); return cachedPct; }
int batSmoothMv() { refreshPower(); return batGauge.slowMv; }
bool batCharging() { refreshPower(); return cachedCharging; }
bool usbPresent() { refreshPower(); return cachedUsb; }
bool batShouldShutdown() { refreshPower(); return monDischarging && batMon.shutdownNeeded(millis()); }

int batLogCount() { return batLogCnt; }
bool batLogGet(int i, uint16_t *mv, uint16_t *slow, uint8_t *chg, uint8_t *usb, uint8_t *gauge, uint8_t *shown) {   // 0 = oldest
  if (i < 0 || i >= batLogCnt) return false;
  const BatLogRow &r = batLogRing[(batLogHead + BATLOG_N - batLogCnt + i) % BATLOG_N];
  *mv = r.mv; *slow = r.slow; *chg = r.chg; *usb = r.usb; *gauge = r.gauge; *shown = r.shown;
  return true;
}

// ---------- PWR button ----------
// Sampled from a timer, so a quick press is not lost while a frame is being drawn.
// Tap: screen on/off. Hold 3 s: the sketch saves, then powers off (on battery).
static const uint32_t KEY_STEP_MS = 20, KEY_OFF_MS = 3000;
static volatile bool keyShort = false, keyOff = false;

static void keySample(void *) {
  static bool armed = false;     // ignores the press that turned the board on
  static uint32_t held = 0;
  if (digitalRead(PWR_KEY) == LOW) {
    if (!armed) return;
    held += KEY_STEP_MS;
    if (held == KEY_OFF_MS) keyOff = true;
  } else {
    if (armed && held >= 2 * KEY_STEP_MS && held < KEY_OFF_MS) keyShort = true;
    armed = true;
    held = 0;
  }
}

void pwrSetup() {
  pinMode(PWR_KEY, INPUT_PULLUP);
  esp_timer_create_args_t args = {};
  args.callback = keySample;
  args.name = "pwrkey";
  args.skip_unhandled_events = true;
  esp_timer_handle_t t = nullptr;
  if (esp_timer_create(&args, &t) == ESP_OK) esp_timer_start_periodic(t, KEY_STEP_MS * 1000);
}

bool pwrShortPressed() { bool hit = keyShort; keyShort = false; return hit; }
bool pwrOffRequested() { bool hit = keyOff; keyOff = false; return hit; }

void batPowerOff() {
  saveGauge(true);
  const uint8_t level = boardBacklightLevel();
  boardBacklight(0);
  boardReleasePower();
  // The button itself also feeds the board: the power drops once it is let go.
  for (uint32_t t0 = millis(); digitalRead(PWR_KEY) == LOW && millis() - t0 < 10000;) delay(20);
  delay(500);
  // Still alive, so USB is powering us: carry on.
  boardHoldPower();
  boardBacklight(level);
  batMon.reset();
}
// The charge current (Settings > Charge, upstream v1.71) is the AXP2101's: the 1.46 has no PMU, so the
// current is whatever its charger chip is wired for. Unknown, and not settable -- as rtcbat.h promises.
int batChargeMa() { return 0; }
bool batSetChargeMa(int) { return false; }

#endif
