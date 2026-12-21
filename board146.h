#pragma once
// Waveshare ESP32-S3-Touch-LCD-1.46: screen, backlight, touch and the battery power latch.
// Only built with -DTP_BOARD_146.
#include "pin_config.h"
#ifdef TP_BOARD_146
#include <Arduino.h>
#include <Wire.h>
#include "Arduino_GFX_Library.h"

void boardHoldPower();              // keep the battery connected after PWR is released
void boardReleasePower();           // let go of it: on battery this turns the board off
void boardPanelReset();             // hardware reset of the LCD through the expander; needs Wire
void boardBacklight(uint8_t level); // 0 (off) .. 255
uint8_t boardBacklightLevel();
void boardPushFrame(const uint16_t *canvas, Arduino_G *out);   // 466x466 canvas -> 412x412 glass

class BoardPanel : public Arduino_SPD2010 {
public:
  explicit BoardPanel(Arduino_DataBus *bus) : Arduino_SPD2010(bus, GFX_NOT_DEFINED) {}
  void setBrightness(uint8_t level) { boardBacklight(level); }
};

// The SPD2010's touch half, with the calls the sketch's touch code makes.
// Coordinates come back in canvas pixels (466x466).
class TouchSPD2010 {
public:
  void setPins(int rst, int irq) { (void)rst; _irq = irq; }
  bool begin(TwoWire &w, uint8_t addr, int sda, int scl);
  uint8_t getPoint(int16_t *x, int16_t *y, uint8_t maxPoints);

private:
  enum Report : uint8_t { NOTHING, DOWN, UP };
  Report service();
  bool readReg(uint16_t reg, uint8_t *out, size_t len);
  bool writeReg(uint16_t reg, uint8_t lo, uint8_t hi);

  TwoWire *_w = nullptr;
  int _irq = -1;
  bool _running = false;   // the controller's firmware is up and reporting points
  bool _down = false;
  uint32_t _lastReport = 0;
  int16_t _x = 0, _y = 0;
};
#endif
