#include "board146.h"
#ifdef TP_BOARD_146
#include <driver/gpio.h>
#include <esp_heap_caps.h>
#include "fbscale.h"

// ---------- battery latch ----------
// BAT_LATCH has a pull-down, so whenever the pin floats the board loses its battery. The
// hold keeps it driven through light sleep and through ESP.restart() after a save import.
void boardHoldPower() {
  pinMode(BAT_LATCH, OUTPUT);
  digitalWrite(BAT_LATCH, HIGH);
  gpio_hold_dis((gpio_num_t)BAT_LATCH);
  gpio_hold_en((gpio_num_t)BAT_LATCH);
}

void boardReleasePower() {
  gpio_hold_dis((gpio_num_t)BAT_LATCH);
  digitalWrite(BAT_LATCH, LOW);
}

// ---------- TCA9554 expander ----------
static uint8_t exioOut = 0xFF;

static bool exioWrite(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(EXIO_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

static void exioSet(uint8_t mask, bool high) {
  exioOut = high ? (exioOut | mask) : (exioOut & ~mask);
  if (!exioWrite(0x01, exioOut)) Serial.println("TCA9554 not responding");
}

static void exioBegin() {
  static bool done = false;
  if (done) return;
  done = true;
  exioWrite(0x01, exioOut);                                        // levels first, then direction
  exioWrite(0x03, (uint8_t)~(EXIO_TP_RST | EXIO_LCD_RST));         // only the two resets are ours
}

// ---------- screen ----------
void boardPanelReset() {
  exioBegin();
  exioSet(EXIO_LCD_RST, false);
  delay(50);
  exioSet(EXIO_LCD_RST, true);
  delay(120);
}

static uint8_t blLevel = 0;

void boardBacklight(uint8_t level) {
  static bool attached = false;
  if (!attached) attached = ledcAttach(LCD_BL, 20000, 10);
  blLevel = level;
  ledcWrite(LCD_BL, (uint32_t)level * 1023 / 255);
}

uint8_t boardBacklightLevel() { return blLevel; }

void boardPushFrame(const uint16_t *canvas, Arduino_G *out) {
  static FbScaler<LCD_WIDTH, PANEL_W> scaler;
  static uint16_t *glass = nullptr;
  if (!glass) {
    glass = (uint16_t *)heap_caps_aligned_calloc(16, PANEL_W * PANEL_H, 2, MALLOC_CAP_SPIRAM);
    if (!glass) { Serial.println("no PSRAM for the 412x412 frame"); return; }
  }
  scaler.run(canvas, glass);
  out->draw16bitRGBBitmap(0, 0, glass, PANEL_W, PANEL_H);
}

// ---------- SPD2010 touch ----------
// The register protocol follows Waveshare's demo driver. The controller walks through
// BIOS -> CPU -> running, and each step needs a nudge before it reports any touches.
static const uint8_t SPD_ADDR = 0x53;
static const uint32_t RELEASE_MS = 150;   // no report for this long means the finger has gone

bool TouchSPD2010::readReg(uint16_t reg, uint8_t *out, size_t len) {
  _w->beginTransmission(SPD_ADDR);
  _w->write((uint8_t)(reg >> 8));
  _w->write((uint8_t)reg);
  if (_w->endTransmission(true)) return false;
  if (_w->requestFrom(SPD_ADDR, len) != len) {
    while (_w->available()) _w->read();
    return false;
  }
  for (size_t i = 0; i < len; i++) out[i] = (uint8_t)_w->read();
  return true;
}

bool TouchSPD2010::writeReg(uint16_t reg, uint8_t lo, uint8_t hi) {
  _w->beginTransmission(SPD_ADDR);
  _w->write((uint8_t)(reg >> 8));
  _w->write((uint8_t)reg);
  _w->write(lo);
  _w->write(hi);
  bool ok = _w->endTransmission(true) == 0;
  delayMicroseconds(200);
  return ok;
}

bool TouchSPD2010::begin(TwoWire &w, uint8_t, int, int) {
  _w = &w;
  pinMode(_irq, INPUT_PULLUP);
  _running = _down = false;
  exioBegin();
  exioSet(EXIO_TP_RST, false);
  delay(50);
  exioSet(EXIO_TP_RST, true);
  delay(50);
  uint8_t ver[18];
  bool seen = readReg(0x2600, ver, sizeof(ver));
  // If it is slow to start, the main loop keeps servicing it through pending().
  for (uint32_t t0 = millis(); !_running && millis() - t0 < 600;) {
    service();
    delay(10);
  }
  Serial.printf("SPD2010 touch: %s, %s\n", seen ? "found" : "NO ANSWER",
                _running ? "running" : "still starting");
  return seen || _running;
}

TouchSPD2010::Report TouchSPD2010::service() {
  uint8_t st[4];
  if (!readReg(0x2000, st, sizeof(st))) return NOTHING;
  delayMicroseconds(200);
  const bool point = st[0] & 0x01, gesture = st[0] & 0x02, aux = st[0] & 0x08;
  const bool inBios = st[1] & 0x40, inCpu = st[1] & 0x20, run = st[1] & 0x08;
  const uint16_t len = (uint16_t)(st[2] | (st[3] << 8));

  if (inBios) {
    writeReg(0x0200, 1, 0);      // clear INT
    writeReg(0x0400, 1, 0);      // start the CPU
    return NOTHING;
  }
  if (inCpu) {
    writeReg(0x5000, 0, 0);      // report points
    writeReg(0x4600, 0, 0);      // start
    writeReg(0x0200, 1, 0);
    return NOTHING;
  }
  if (run) _running = true;
  if (run && len == 0) { writeReg(0x0200, 1, 0); return NOTHING; }

  Report r = NOTHING;
  if (point || gesture) {
    uint8_t d[4 + 10 * 6];       // header + up to ten fingers
    if (len >= 10 && len <= sizeof(d) && readReg(0x0003, d, len) && point && d[4] <= 0x0A) {
      if (d[8]) {                // pressure; zero is the lift-off report
        int px = ((d[7] & 0xF0) << 4) | d[5];
        int py = ((d[7] & 0x0F) << 8) | d[6];
        px = constrain(px, 0, PANEL_W - 1);
        py = constrain(py, 0, PANEL_H - 1);
        _x = (int16_t)((px * 2 + 1) * LCD_WIDTH / (PANEL_W * 2));
        _y = (int16_t)((py * 2 + 1) * LCD_HEIGHT / (PANEL_H * 2));
        r = DOWN;
      } else {
        r = UP;
      }
    }
    for (int i = 0; i < 4; i++) {   // drain the packet; bounded so a glitch cannot hang the game
      uint8_t h[8];
      if (!readReg(0xFC02, h, sizeof(h))) break;
      if (h[5] == 0x82) { writeReg(0x0200, 1, 0); break; }
      if (h[5] != 0x00) break;
      const uint16_t more = (uint16_t)(h[2] | (h[3] << 8));
      uint8_t junk[64];
      if (more == 0 || more > sizeof(junk) || !readReg(0x0003, junk, more)) break;
    }
  } else if (run && aux) {
    writeReg(0x0200, 1, 0);
  }
  return r;
}

uint8_t TouchSPD2010::getPoint(int16_t *x, int16_t *y, uint8_t) {
  if (!_w) return 0;
  const Report r = service();
  if (r == DOWN) { _down = true; _lastReport = millis(); }
  else if (r == UP || (_down && millis() - _lastReport > RELEASE_MS)) _down = false;
  if (!_down) return 0;
  *x = _x;
  *y = _y;
  return 1;
}
#endif
