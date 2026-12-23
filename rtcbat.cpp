#include "rtcbat.h"
#include "imu.h"     // i2cLock: the bus is shared with the IMU task
#include "batcurve.h" // the LiPo curve and the power-off rule
#include "batgauge.h" // the percentage that is shown: filtered voltage, speed-limited
#include <Preferences.h>
#include "pin_config.h"  // define XPOWERS_CHIP_AXP2101
#include <Wire.h>
#include <time.h>
#include <SensorPCF85063.hpp>
#ifndef TP_BOARD_146   // no PMU on the 1.46: see power146.cpp
#include <XPowersLib.h>
#endif

static SensorPCF85063 rtc;
static bool rtcOk = false;

bool rtcBegin() {
  rtcOk = rtc.begin(Wire, IIC_SDA, IIC_SCL);
  if (!rtcOk) Serial.println("PCF85063 not detected");
  return rtcOk;
}

uint32_t rtcEpoch() {
  if (!rtcOk) return 0;
  i2cLock();
  RTC_DateTime t = rtc.getDateTime();
  i2cUnlock();
  if (t.getYear() < 2025 || t.getYear() > 2120) return 0;  // no valid time
  struct tm tmv = {};
  tmv.tm_year = t.getYear() - 1900;
  tmv.tm_mon = t.getMonth() - 1;
  tmv.tm_mday = t.getDay();
  tmv.tm_hour = t.getHour();
  tmv.tm_min = t.getMinute();
  tmv.tm_sec = t.getSecond();
  time_t e = mktime(&tmv);  // default TZ = UTC, consistent with gmtime_r
  return e > 0 ? (uint32_t)e : 0;
}

void rtcSetEpoch(uint32_t e) {
  if (!rtcOk) return;
  time_t tt = e;
  struct tm tmv;
  gmtime_r(&tt, &tmv);
  i2cLock();
  rtc.setDateTime(RTC_DateTime(tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                               tmv.tm_hour, tmv.tm_min, tmv.tm_sec));
  i2cUnlock();
}

#ifndef TP_BOARD_146
static XPowersPMU pmu;
static bool pmuOk = false;
static BatGauge batGauge;   // the percentage shown (see batgauge.h)

bool batBegin() {
  pmuOk = pmu.begin(Wire, AXP2101_SLAVE_ADDRESS, IIC_SDA, IIC_SCL);
  if (!pmuOk) Serial.println("AXP2101 not detected");
  else pmu.setSysPowerDownVoltage(BAT_HW_CUTOFF_MV);   // the PMU cuts at 3.1 V as a backstop
  if (pmuOk) {                                        // the value shown before the last reboot
    Preferences bp;
    bp.begin("tamapoke", true);
    batGauge.restore(bp.getChar("bpc", -1));
    bp.end();
  }
  return pmuOk;
}

// Powers up the AMOLED supply. On the Waveshare 1.75 the panel (OLED VDD)
// hangs off the AXP2101's BLDO1 rail at 3.3V. The firmware assumed it was
// on; if the PMU resets (total drain), BLDO1 stays OFF and the screen
// looks black even though the rest works. It must be called BEFORE gfx->begin().
void pmuEnablePanel() {
  if (!pmu.begin(Wire, AXP2101_SLAVE_ADDRESS, IIC_SDA, IIC_SCL)) {
    Serial.println("AXP2101 not detected (pmuEnablePanel)");
    return;
  }
  pmu.setBLDO1Voltage(3300);   // OLED VDD
  pmu.enableBLDO1();
}

// the power state (I2C) is cached ~2 s: reading it on every loop frame
// added useless I2C traffic and could oscillate (brightness flicker)
static uint32_t powerCacheT = 0;
static int cachedPct = -1;
static bool cachedCharging = false, cachedUsb = true;
static BatMonitor batMon;   // the power-off rule (smoothed voltage, low for long enough)
static int savedPct = -2;   // what is in flash under "bpc" (-2 = not read yet)
static uint32_t savedAt = 0;

// the shown value survives a reboot, written rarely (flash wear): when it moved 2 points, at most every 5 minutes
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

// one sample a minute for BATLOG: the raw voltage, the slow one, the state, USB, the PMU's own gauge, what is shown
struct BatLogRow { uint16_t mv, slow; uint8_t chg, usb, gauge, shown; };
#define BATLOG_N 720
static BatLogRow batLogRing[BATLOG_N];
static uint16_t batLogHead = 0, batLogCnt = 0;
static uint32_t batLogAt = 0;

static void refreshPower() {
  uint32_t now = millis();
  if (powerCacheT && now - powerCacheT < 2000) return;
  powerCacheT = now ? now : 1;
  if (!pmuOk) { cachedPct = -1; cachedCharging = false; cachedUsb = true; return; }
  i2cLock();
  const bool conn = pmu.isBatteryConnect();
  const int gaugePct = conn ? pmu.getBatteryPercent() : -1;   // the PMU's own gauge: logged, never shown
  cachedCharging = pmu.isCharging();
  cachedUsb = pmu.isVbusIn();
  const int mv = conn ? pmu.getBattVoltage() : 0;
  const xpowers_chg_status_t cs = pmu.getChargerStatus();
  i2cUnlock();
  BatChg st = BG_DISCHARGE;
  if (cachedUsb) {
    st = cs == XPOWERS_AXP2101_CHG_DONE_STATE ? BG_DONE
       : (cs == XPOWERS_AXP2101_CHG_STOP_STATE && !cachedCharging) ? BG_USB_IDLE : BG_CHARGING;
  }
  if (!conn) {
    cachedPct = -1;
    batMon.reset();
    batGauge.reset();
  } else {
    // the shown percentage: our own filtered voltage on every power source
    int p = batGauge.sample(mv, st, now);
    cachedPct = p;
    // the power-off rule only matters on battery
    if (cachedUsb || cachedCharging) batMon.reset();
    else batMon.sample(mv, now);
    saveGauge(false);
  }
  if (!batLogAt || now - batLogAt >= 60000UL) {   // one row a minute
    batLogAt = now ? now : 1;
    BatLogRow &r = batLogRing[batLogHead];
    r.mv = (uint16_t)mv; r.slow = (uint16_t)batGauge.slowMv; r.chg = (uint8_t)st; r.usb = cachedUsb ? 1 : 0;
    r.gauge = (uint8_t)(gaugePct < 0 ? 255 : gaugePct); r.shown = (uint8_t)(batGauge.shown < 0 ? 255 : batGauge.shown);
    batLogHead = (batLogHead + 1) % BATLOG_N; if (batLogCnt < BATLOG_N) batLogCnt++;
  }
}

int batPercent() { refreshPower(); return cachedPct; }
int batSmoothMv() { refreshPower(); return batGauge.slowMv; }
bool batCharging() { refreshPower(); return cachedCharging; }
int batChargeMa() {
  if (!pmuOk) return 0;
  i2cLock();
  const uint8_t v = pmu.getChargerConstantCurr();
  i2cUnlock();
  switch (v) {
    case XPOWERS_AXP2101_CHG_CUR_100MA: return 100;
    case XPOWERS_AXP2101_CHG_CUR_125MA: return 125;
    case XPOWERS_AXP2101_CHG_CUR_150MA: return 150;
    case XPOWERS_AXP2101_CHG_CUR_175MA: return 175;
    case XPOWERS_AXP2101_CHG_CUR_200MA: return 200;
    case XPOWERS_AXP2101_CHG_CUR_300MA: return 300;
    case XPOWERS_AXP2101_CHG_CUR_400MA: return 400;
    case XPOWERS_AXP2101_CHG_CUR_500MA: return 500;
    case XPOWERS_AXP2101_CHG_CUR_600MA: return 600;
    case XPOWERS_AXP2101_CHG_CUR_700MA: return 700;
    case XPOWERS_AXP2101_CHG_CUR_800MA: return 800;
    case XPOWERS_AXP2101_CHG_CUR_900MA: return 900;
    case XPOWERS_AXP2101_CHG_CUR_1000MA: return 1000;
    default: return 0;
  }
}

bool batSetChargeMa(int ma) {
  if (!pmuOk) return false;
  uint8_t opt;
  switch (ma) {
    case 100: opt = XPOWERS_AXP2101_CHG_CUR_100MA; break;
    case 200: opt = XPOWERS_AXP2101_CHG_CUR_200MA; break;
    case 300: opt = XPOWERS_AXP2101_CHG_CUR_300MA; break;
    case 400: opt = XPOWERS_AXP2101_CHG_CUR_400MA; break;
    case 500: opt = XPOWERS_AXP2101_CHG_CUR_500MA; break;
    case 600: opt = XPOWERS_AXP2101_CHG_CUR_600MA; break;
    case 700: opt = XPOWERS_AXP2101_CHG_CUR_700MA; break;
    case 800: opt = XPOWERS_AXP2101_CHG_CUR_800MA; break;
    case 900: opt = XPOWERS_AXP2101_CHG_CUR_900MA; break;
    case 1000: opt = XPOWERS_AXP2101_CHG_CUR_1000MA; break;
    default: return false;
  }
  i2cLock();
  const bool ok = pmu.setChargerConstantCurr(opt);
  i2cUnlock();
  return ok;
}

bool usbPresent() { refreshPower(); return cachedUsb; }

bool batShouldShutdown() {
  refreshPower();
  return pmuOk && !cachedUsb && !cachedCharging && batMon.shutdownNeeded(millis());
}

int batLogCount() { return batLogCnt; }
bool batLogGet(int i, uint16_t *mv, uint16_t *slow, uint8_t *chg, uint8_t *usb, uint8_t *gauge, uint8_t *shown) {   // 0 = oldest
  if (i < 0 || i >= batLogCnt) return false;
  const BatLogRow &r = batLogRing[(batLogHead + BATLOG_N - batLogCnt + i) % BATLOG_N];
  *mv = r.mv; *slow = r.slow; *chg = r.chg; *usb = r.usb; *gauge = r.gauge; *shown = r.shown;
  return true;
}

void batPowerOff() {
  if (!pmuOk) return;
  saveGauge(true);
  i2cLock();
  pmu.shutdown();
  i2cUnlock();
}

void pwrSetup() {
  if (!pmuOk) return;
  pmu.setPowerKeyPressOffTime(XPOWERS_POWEROFF_4S);
  pmu.disableIRQ(XPOWERS_AXP2101_ALL_IRQ);
  pmu.enableIRQ(XPOWERS_AXP2101_PKEY_SHORT_IRQ);
  pmu.clearIrqStatus();
}

bool pwrShortPressed() {
  if (!pmuOk) return false;
  i2cLock();
  pmu.getIrqStatus();
  bool hit = pmu.isPekeyShortPressIrq();
  if (hit) pmu.clearIrqStatus();
  i2cUnlock();
  return hit;
}

#endif  // !TP_BOARD_146
