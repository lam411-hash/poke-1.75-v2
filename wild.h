#pragma once
#include <stdint.h>
#include "dex.h"

// Wild encounters: the rules, as pure functions. Every random roll is passed in, so
// wild_test can pin each curve at its limits. The formulas follow eperdeme's fork
// (MIT), which took the design from nzlov's (MIT).

#define WILD_BALL_KINDS 4      // Poke, Great, Ultra, Master: the index is what "wbal" stores (append only)
#define WILD_BALL_SHOP 3       // the shop sells the first three; a Master Ball is only ever found
#define WILD_BALL_MASTER 3
#define WILD_MASTER_PCT 0xFFFF // a ball strength no other ball has: it always catches

// A ball's strength, as a percentage of a Poke Ball's.
static const uint16_t WILD_BALL_PCT[WILD_BALL_KINDS] = { 100, 150, 200, WILD_MASTER_PCT };
static const uint16_t WILD_BALL_PRICE[WILD_BALL_KINDS] = { 5, 15, 30, 0 };   // 0: not for sale

#define WILD_LEVEL_SPREAD 5    // a foe stays this close to the player's level
#define WILD_CATCH_MAX 95      // never certain: a ball is always a small gamble
#define WILD_DROP_PCT 100      // the chance of finding an item (the walk's finds pool) after a win OR a catch
#define WILD_SHINY_FLOOR 20    // every IV of a shiny is at least this
#define WILD_SHINY_ODDS 4096

// Catch chance in percent. A full-health foe counts as 100 and a nearly fainted one
// as 180, so weakening it helps, but never as much as a better ball. `rank` is the
// lifetime walking rank, worth +1% each.
inline uint8_t wildCaptureChance(uint8_t rarity, uint16_t hp, uint16_t maxHp, uint16_t ballPct, uint8_t rank) {
  if (!maxHp || !hp || !ballPct) return 0;
  if (ballPct == WILD_MASTER_PCT) return 100;   // the one certain throw (past WILD_CATCH_MAX on purpose)
  if (hp > maxHp) hp = maxHp;
  uint32_t base;
  switch (rarity) {
    case R_LEGENDARIO: base = 5; break;
    case R_RARO:       base = 18; break;
    case R_EVO:        base = 24; break;
    default:           base = 30; break;
  }
  uint32_t hpFactor = 100U + (uint32_t)(maxHp - hp) * 80U / maxHp;
  uint32_t chance = base * hpFactor * ballPct / 10000U + rank;
  if (!chance) chance = 1;
  return chance > WILD_CATCH_MAX ? WILD_CATCH_MAX : (uint8_t)chance;
}

// Potions: found in the Tall Grass, used in battle or from the party screen.
#define POTION_KINDS 3         // Potion, Super Potion, Hyper Potion: the index is what "ptn" stores (append only)
static const uint16_t POTION_HEAL[POTION_KINDS] = { 20, 50, 200 };   // HP, as in the games

// Health is kept between fights as a percentage (Pet::hpPct, Party::hpPct). THE two
// conversions, used by the battle and by the party screen's potion alike.
inline uint16_t hpFromPct(uint16_t maxHp, uint8_t pct) {
  if (pct >= 100) return maxHp;
  if (!pct) return 0;
  uint32_t hp = ((uint32_t)maxHp * pct + 50) / 100;
  return (uint16_t)(hp < 1 ? 1 : hp);
}
inline uint8_t pctFromHp(uint16_t hp, uint16_t maxHp) {
  if (!hp) return 0;
  if (hp >= maxHp) return 100;
  uint32_t p = ((uint32_t)hp * 100 + maxHp - 1) / maxHp;
  return (uint8_t)(p < 1 ? 1 : (p > 99 ? 99 : p));   // a living one never reads 0, nor a hurt one 100
}
// Which potion the party screen uses: the weakest that heals it fully, else the
// strongest there is -- so a Hyper Potion is never spent where a Potion would do.
// -1: none to use (fainted, already full, or no potions). Fainting is for the Center.
inline int8_t potionPick(uint8_t pct, uint16_t maxHp, const uint8_t have[POTION_KINDS]) {
  if (!pct || pct >= 100 || !maxHp) return -1;
  const uint16_t missing = (uint16_t)(maxHp - hpFromPct(maxHp, pct));
  for (int k = 0; k < POTION_KINDS; k++) if (have[k] && POTION_HEAL[k] >= missing) return (int8_t)k;
  for (int k = POTION_KINDS - 1; k >= 0; k--) if (have[k]) return (int8_t)k;
  return -1;
}

// Each rank adds one more chance in 4096: 1 in 4096 for a beginner, 1 in 455 for a legend.
inline bool wildShinyForRoll(uint32_t roll, uint8_t rank) {
  return (roll % WILD_SHINY_ODDS) < (uint32_t)rank + 1;
}

inline uint8_t wildLevelMin(uint8_t playerLevel) {
  return playerLevel > WILD_LEVEL_SPREAD ? (uint8_t)(playerLevel - WILD_LEVEL_SPREAD) : 1;
}
inline uint8_t wildLevelMax(uint8_t playerLevel, uint8_t maxLevel) {
  uint16_t top = (uint16_t)playerLevel + WILD_LEVEL_SPREAD;
  return top > maxLevel ? maxLevel : (uint8_t)top;
}

// roll is 0..99: 1% legendary, 7% rare, 22% evolved, the rest common.
inline uint8_t wildTierForRoll(uint8_t roll) {
  if (roll < 1) return R_LEGENDARIO;
  if (roll < 8) return R_RARO;
  if (roll < 30) return R_EVO;
  return R_COMUN;
}

// A species of that rarity between dex numbers lo and hi that `ok` accepts, or 0.
// Two passes rather than a list: a list of 809 would be 1.6 KB on the stack.
inline int16_t wildPickSpecies(uint16_t lo, uint16_t hi, uint8_t tier, uint32_t roll, bool (*ok)(int16_t)) {
  if (hi > DEX_COUNT) hi = DEX_COUNT;
  if (lo < 1) lo = 1;
  uint16_t n = 0;
  for (uint16_t d = lo; d <= hi; d++)
    if (DEX_TBL[d].rarity == tier && ok((int16_t)d)) n++;
  if (!n) return 0;
  uint16_t want = (uint16_t)(roll % n);
  for (uint16_t d = lo; d <= hi; d++) {
    if (DEX_TBL[d].rarity != tier || !ok((int16_t)d)) continue;
    if (!want) return (int16_t)d;
    want--;
  }
  return 0;
}
