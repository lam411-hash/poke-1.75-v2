#pragma once
// The touch controller behind one small interface, so the sketch does not care which
// board it runs on. 1.75: CST9217 (SensorLib). 2.06: FT3168 (added with the 2.06 build).
#ifndef TP_BOARD_146
#include "TouchDrvCSTXXX.hpp"
#endif

#if !defined(TP_BOARD_206) && !defined(TP_BOARD_146)
inline void IRAM_ATTR tpTouchNotifyIsr() {}
inline bool tpTouchPending() { return false; }
class TpTouch {
public:
  // Brings the controller up; false if it never answered.
  bool start() {
    drv.setPins(TP_RESET, TP_INT);
    bool ok = false;
    for (int i = 0; i < 3 && !ok; i++) {  // sometimes fails on the first attempt
      ok = drv.begin(Wire, 0x5A, IIC_SDA, IIC_SCL);
      if (!ok) delay(150);
    }
    if (!ok) Serial.println("CST9217 not detected");
    // begin() leaves the chip in command mode (reads the identity and does not leave it);
    // a hardware reset is needed for it to report touches again
    drv.reset();
    drv.setMaxCoordinates(LCD_WIDTH, LCD_HEIGHT);
    drv.setMirrorXY(true, true);  // the panel is mounted rotated 180 degrees
    return ok;
  }
  // Number of points (0 or 1) and the position in canvas coordinates.
  uint8_t getPoint(int16_t *x, int16_t *y, uint8_t n) { return drv.getPoint(x, y, n); }
private:
  TouchDrvCST92xx drv;
};
#endif

#ifdef TP_BOARD_146
#include "board146.h"
// SPD2010: the touch half of the LCD controller (board146.cpp). It holds INT low until it
// has been serviced, so the sketch also asks tpTouchPending(), not only for the edge.
inline void IRAM_ATTR tpTouchNotifyIsr() {}
inline bool tpTouchPending() { return digitalRead(TP_INT) == LOW; }
class TpTouch {
public:
  bool start() {
    drv.setPins(TP_RESET, TP_INT);
    bool ok = drv.begin(Wire, 0x53, IIC_SDA, IIC_SCL);
    if (!ok) Serial.println("SPD2010 touch not detected");
    return ok;
  }
  // Number of points (0 or 1) and the position in canvas coordinates.
  uint8_t getPoint(int16_t *x, int16_t *y, uint8_t n) { return drv.getPoint(x, y, n); }
private:
  TouchSPD2010 drv;
};
#endif

#ifdef TP_BOARD_206
inline bool tpTouchPending() { return false; }
#include <memory>
#include "Arduino_DriveBus_Library.h"
#include "window206.h"
// FT3168 through Waveshare's Arduino_DriveBus (the library that worked on the bench).
// The chip does not answer until its reset pin is pulsed. Touches come back in canvas
// coordinates (window mode); one in a black bar is ignored.
void i2cLock();     // imu.cpp: the bus is shared with the IMU task
void i2cUnlock();
static TaskHandle_t gTpTouchTask = nullptr;
// the touch interrupt wakes the reader task at once (called from the sketch's ISR)
inline void IRAM_ATTR tpTouchNotifyIsr() {
  if (!gTpTouchTask) return;
  BaseType_t woken = pdFALSE;
  vTaskNotifyGiveFromISR(gTpTouchTask, &woken);
  if (woken) portYIELD_FROM_ISR();
}
extern volatile bool gTouchIrq;
// how long the touch task waits for the INT notification before looking at the line anyway (ms); the sketch
// lengthens it while the screen is off
inline volatile uint16_t gTpTouchWaitMs = 40;

// The game loop can be busy for 50 ms or more, and a quick tap is over sooner: reading the chip
// from the loop only saw long presses. A small task now reads the chip the moment INT fires, every
// 4 ms while a finger is down, and remembers a press that has ended before the loop looked.
class TpTouch {
public:
  bool start() {
    pinMode(TP_RESET, OUTPUT);
    digitalWrite(TP_RESET, LOW); delay(20); digitalWrite(TP_RESET, HIGH); delay(150);
    bus = std::make_shared<Arduino_HWIIC>(IIC_SDA, IIC_SCL, &Wire);
    drv.reset(new Arduino_FT3x68(bus, FT3168_DEVICE_ADDRESS, DRIVEBUS_DEFAULT_VALUE, DRIVEBUS_DEFAULT_VALUE, nullptr));
    bool ok = false;
    for (int i = 0; i < 3 && !ok; i++) { ok = drv->begin(); if (!ok) delay(150); }
    if (!ok) Serial.println("FT3168 not detected");
    // Forcing MONITOR (power-mode register 0xA5 = 1, as Waveshare's example does) makes the chip scan
    // slowly all the time; stay ACTIVE and do not let it drop into monitor by itself (0x86 = 0).
    drv->IIC_Write_Device_State(Arduino_IIC_Touch::Device::TOUCH_POWER_MODE,
                                Arduino_IIC_Touch::Device_Mode::TOUCH_POWER_ACTIVE);
    bus->IIC_WriteC8D8(FT3168_DEVICE_ADDRESS, 0x86, 0x00);
    if (ok && !gTpTouchTask) xTaskCreatePinnedToCore(&TpTouch::task, "touch", 4096, this, 3, &gTpTouchTask, 0);
    return ok;
  }
  // 1 while a finger is down, and once for a press that ended before the loop asked.
  uint8_t getPoint(int16_t *x, int16_t *y, uint8_t) {
    int px, py; bool give = false;
    portENTER_CRITICAL(&mux);
    if (live) { give = true; px = lx; py = ly; pending = false; }
    else if (pending) { give = true; px = pendX; py = pendY; pending = false; }
    portEXIT_CRITICAL(&mux);
    if (!give) return 0;
    return winTouchBand(px, py, LCD_WIDTH, LCD_HEIGHT, PANEL_W, PANEL_H, x, y) ? 1 : 0;   // bands included; the sketch maps rows
  }
private:
  static void task(void *arg) {
    TpTouch *t = (TpTouch *)arg;
    for (;;) {
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(gTpTouchWaitMs));   // the timed check also catches a line that was already low
      if (digitalRead(TP_INT) != LOW && !gTouchIrq && !t->live) continue;
      uint8_t quiet = 0;
      while (quiet < 6) {                            // keep reading until the finger has been gone for ~24 ms
        int n = 0, px = 0, py = 0;
        i2cLock();
        n = (int)t->drv->IIC_Read_Device_Value(Arduino_IIC_Touch::Value_Information::TOUCH_FINGER_NUMBER);
        if (n > 0) {
          px = (int)t->drv->IIC_Read_Device_Value(Arduino_IIC_Touch::Value_Information::TOUCH_COORDINATE_X);
          py = (int)t->drv->IIC_Read_Device_Value(Arduino_IIC_Touch::Value_Information::TOUCH_COORDINATE_Y);
        }
        i2cUnlock();
        portENTER_CRITICAL(&t->mux);
        if (n > 0) {
          if (!t->live) { t->pending = true; t->pendX = px; t->pendY = py; }   // a new press
          t->live = true; t->lx = px; t->ly = py;
          quiet = 0;
        } else {
          t->live = false;
          quiet++;
        }
        portEXIT_CRITICAL(&t->mux);
        vTaskDelay(pdMS_TO_TICKS(4));
      }
    }
  }
  std::shared_ptr<Arduino_IIC_DriveBus> bus;
  std::unique_ptr<Arduino_IIC> drv;
  portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
  volatile bool live = false, pending = false;
  volatile int lx = 0, ly = 0, pendX = 0, pendY = 0;
};
#endif
