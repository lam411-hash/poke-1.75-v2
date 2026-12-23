#pragma once
// Charge current choices for the watch's battery (AXP2101). The owner picks one in Settings; 0 means "never
// touched": the chip keeps its own default. 1000 mA is the top because that is the most the AXP2101 can do; the owner must
// pick one that fits their battery (the stock watch battery is 400 mAh, so 400 mA is 1C).
#define CHARGE_MIN_MA 100
#define CHARGE_MAX_MA 1000
#define CHARGE_STEP_MA 100

// the next choice up from what the chip does now, wrapping to the lowest after the top
static inline int chargeNextMa(int cur) {
  int n = (cur / CHARGE_STEP_MA + 1) * CHARGE_STEP_MA;
  return n > CHARGE_MAX_MA || n < CHARGE_MIN_MA ? CHARGE_MIN_MA : n;
}
// a saved value (0 = untouched, else a number of hundreds of mA) as a safe mA, 0 if it must be left alone
static inline int chargeSavedToMa(uint8_t v) {
  if (v == 0) return 0;
  int ma = (int)v * CHARGE_STEP_MA;
  return ma < CHARGE_MIN_MA ? CHARGE_MIN_MA : ma > CHARGE_MAX_MA ? CHARGE_MAX_MA : ma;
}
