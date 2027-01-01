#pragma once
#include <stdint.h>

// "One a day" mode: a new Pokemon every morning. Its day runs from 8:00 to 8:00, local time (the clock
// keeps local time). The first evolution is offered at 14:00, the second at 20:00, and at the next 8:00
// it goes to the box and the new one hatches.
#define DAILY_START_SECS (8UL * 3600)
#define DAILY_EVO1_SECS (6UL * 3600)     // after the start: 14:00
#define DAILY_EVO2_SECS (12UL * 3600)    // 20:00
#define DAILY_LEVEL_SECS 1200UL          // at least a level every 20 minutes of its day

// How long an egg waits before it hatches by itself: 3 minutes as always, but the morning egg of One a day
// stays an egg for 10, so the owner can see it (tapping it three times still hatches it at once).
#define DAILY_EGG_MIN 10
#define CLASSIC_EGG_MIN 3
static inline uint32_t eggHatchMin(bool daily) { return daily ? DAILY_EGG_MIN : CLASSIC_EGG_MIN; }

// The cycle: a new Pokemon every 1, 2 or 3 days (the owner picks it). A cycle starts at 8:00 on its first
// day (dailyDay) and lasts `cycle` days. One day is the original rhythm: evolutions at 14:00 and 20:00.
// Two days: 20:00 on day 1 and 12:00 on day 2. Three days: 8:00 on day 2 and 8:00 on day 3, so it stays
// small the whole day it is born.
#define DAILY_CYCLE_MAX 3
// A new game starts on 3 days: a creature born in the evening of a 1-day cycle is already at level 50 and owes
// both evolutions, so it hatched and went straight to its last form. On 3 days it is small for the whole first day.
// Saves that already chose a length keep it.
#define DAILY_CYCLE_DEFAULT 3
static inline uint8_t dailyCycleClamp(uint8_t n) { return n < 1 ? 1 : n > DAILY_CYCLE_MAX ? DAILY_CYCLE_MAX : n; }

static inline uint32_t dailyIndex(uint32_t epoch) { return (epoch - DAILY_START_SECS) / 86400; }
static inline uint32_t dailySecs(uint32_t epoch) { return (epoch - DAILY_START_SECS) % 86400; }
// seconds since 8:00 on the cycle's first day
static inline uint32_t dailyElapsed(uint32_t epoch, uint32_t firstDay) {
  return (epoch - DAILY_START_SECS) - firstDay * 86400UL;
}
// is `epoch` still inside the cycle that began on firstDay? (false from the 8:00 after its last day)
static inline bool dailyInCycle(uint32_t epoch, uint32_t firstDay, uint8_t cycle) {
  return dailyIndex(epoch) < firstDay + dailyCycleClamp(cycle);
}
static inline uint8_t dailyEvosDue(uint32_t elapsed, uint8_t cycle) {
  const uint8_t n = dailyCycleClamp(cycle);   // elapsed is seconds since 8:00 on day 1
  const uint32_t first = n == 1 ? DAILY_EVO1_SECS : n == 2 ? DAILY_EVO2_SECS : 86400UL;
  const uint32_t second = n == 1 ? DAILY_EVO2_SECS : n == 2 ? 86400UL + 4 * 3600UL : 2 * 86400UL;
  return elapsed >= second ? 2 : elapsed >= first ? 1 : 0;
}
// a level every 20 minutes of a one-day cycle; a longer cycle grows slower so it ends at the same level
static inline uint16_t dailyLevelFloor(uint32_t secs, uint8_t cycle = 1) {
  return (uint16_t)(1 + secs / (DAILY_LEVEL_SECS * dailyCycleClamp(cycle)));
}
static inline uint32_t dailyCycleSecs(uint8_t cycle) { return 86400UL * dailyCycleClamp(cycle); }
