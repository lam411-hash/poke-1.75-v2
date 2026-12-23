#pragma once
#include <stdint.h>
// Desk mode: for a pet that lives plugged in on a table and is never walked. The pet stays in view by day
// instead of the standby clock, and games and care count as steps. Pure rules, for the tests.

#define DESK_IDLE_MS 90000UL       // untouched this long, plugged in: only the animal and its place
#define DESK_BRIGHT_MAX 110        // of 255: kinder to a panel that is lit all day
#define DESK_STEPS_GAME 500        // a game, training or a school quiz
#define DESK_STEPS_CARE 150        // a meal or brushed teeth
#define DESK_STEPS_BATH 300

struct DeskCtx {
  bool on;           // the setting
  bool usb;
  bool screenOn;
  bool mainScreen;   // the pet screen (or a move to learn, which can wait)
  bool modal;        // a ceremony, an alarm, the starter choice...
  int hour;          // 0..23
  uint32_t idleMs;
};
static inline bool deskDay(int hour) { return hour >= 6 && hour < 20; }   // at night the usual clock or a dark screen
static inline bool deskDue(const DeskCtx &c) {
  return c.on && c.usb && c.screenOn && c.mainScreen && !c.modal && deskDay(c.hour) && c.idleMs >= DESK_IDLE_MS;
}
// Steps an activity is worth when `today` are counted already: it stops at the day's goal.
static inline uint32_t deskSteps(uint32_t today, uint32_t worth, uint32_t goal) {
  return today >= goal ? 0 : (worth < goal - today ? worth : goal - today);
}
