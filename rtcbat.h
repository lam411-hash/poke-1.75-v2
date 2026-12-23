#pragma once
#include <Arduino.h>

// RTC PCF85063: time persists as long as the board has power
bool rtcBegin();
uint32_t rtcEpoch();             // unix seconds; 0 if the RTC is not valid
void rtcSetEpoch(uint32_t e);

// PMU AXP2101: battery state
bool batBegin();
void pmuEnablePanel();           // turns on BLDO1 (OLED VDD 3.3V); call before gfx->begin()
int batSmoothMv();                // the smoothed battery voltage in mV, 0 if unknown
int batPercent();                // 0-100, -1 if no battery is connected
bool batCharging();
int batChargeMa();               // the charge current the PMU is set to now, in mA (0 if unknown)
bool batSetChargeMa(int ma);     // 100..1000 mA in steps of 100; false if the PMU is missing or the value is not offered
int batLogCount();               // BATLOG: one row a minute (raw mV, slow mV, charger state, USB, PMU gauge %, shown %)
bool batLogGet(int i, uint16_t *mv, uint16_t *slow, uint8_t *chg, uint8_t *usb, uint8_t *gauge, uint8_t *shown);
bool usbPresent();
bool batShouldShutdown();        // on battery, the smoothed voltage has stayed under the cut-off (see batcurve.h)
void batPowerOff();              // the PMU turns every rail off (save the pet first)

// AXP2101 PWR button: long press 4s = physical power-off (RTC stays alive);
// the short press is captured by the firmware (screen on/off)
void pwrSetup();
bool pwrShortPressed();  // poll in the loop
#ifdef TP_BOARD_146
bool pwrOffRequested();  // PWR held ~3 s: the sketch saves, then calls batPowerOff()
#endif
