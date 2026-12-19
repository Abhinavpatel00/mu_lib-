#pragma once
#ifndef MU_DAILY_SEED_H
#define MU_DAILY_SEED_H

/*
 * mu_daily_seed.h — deterministic UTC-day challenge seed & rule-mask picker.
 *
 * WHY THIS EXISTS: LeetCode-style daily challenges give every player the exact
 * same seed and modifier set on a given UTC day with zero network call required
 * to generate the level. Callers pass a per-game salt so different games sharing
 * mu_lib never collide, and map the returned rule_mask bits to game modifiers.
 */

#include "mu_common.h"

MU_BEGIN_EXTERN_C

#define MU_DAILY_SECONDS_PER_DAY 86400u

typedef struct mu_daily_challenge {
    uint64_t seed;
    uint32_t day_index;
    uint32_t rule_mask;
} mu_daily_challenge;

MU_STATIC_ASSERT(sizeof(mu_daily_challenge) == 16, "mu_daily_challenge expected packed layout");

MU_INLINE uint64_t mu_daily_splitmix64_(uint64_t* state)
{
    uint64_t z = (*state += UINT64_C(0x9E3779B97F4A7C15));
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    return z ^ (z >> 31);
}

/* Converts UTC unix seconds to UTC day index (pre-1970 clamps to 0). */
MU_INLINE uint32_t mu_daily_day_index(int64_t unix_s)
{
    if (unix_s <= 0)
        return 0u;
    return (uint32_t)((uint64_t)unix_s / (uint64_t)MU_DAILY_SECONDS_PER_DAY);
}

/* Seconds remaining until the next UTC midnight (1..86400). */
MU_INLINE uint32_t mu_daily_seconds_left(int64_t unix_s)
{
    if (unix_s <= 0)
        return MU_DAILY_SECONDS_PER_DAY;
    uint32_t into = (uint32_t)((uint64_t)unix_s % (uint64_t)MU_DAILY_SECONDS_PER_DAY);
    return MU_DAILY_SECONDS_PER_DAY - into;
}

/* Generates a deterministic seed and 1..max_rules distinct modifier bits in [0, rule_count). */
MU_INLINE mu_daily_challenge mu_daily_make(uint64_t game_salt,
                                           uint32_t day_index,
                                           uint32_t rule_count,
                                           uint32_t max_rules)
{
    mu_daily_challenge out;
    out.day_index = day_index;
    out.rule_mask = 0u;

    uint64_t st = game_salt ^ ((uint64_t)day_index * UINT64_C(0xD1B54A32D192ED03));
    out.seed = mu_daily_splitmix64_(&st);
    if (out.seed == 0u)
        out.seed = UINT64_C(0xA5A5A5A55A5A5A5A);

    if (rule_count > 32u)
        rule_count = 32u;
    if (rule_count == 0u || max_rules == 0u)
        return out;
    if (max_rules > rule_count)
        max_rules = rule_count;

    uint32_t pick = 1u + (uint32_t)(mu_daily_splitmix64_(&st) % (uint64_t)max_rules);
    uint32_t picked = 0u;
    while (picked < pick) {
        uint32_t bit = (uint32_t)(mu_daily_splitmix64_(&st) % (uint64_t)rule_count);
        uint32_t mask = UINT32_C(1) << bit;
        if ((out.rule_mask & mask) == 0u) {
            out.rule_mask |= mask;
            ++picked;
        }
    }
    return out;
}

MU_INLINE mu_daily_challenge mu_daily_make_at(uint64_t game_salt,
                                              int64_t unix_s,
                                              uint32_t rule_count,
                                              uint32_t max_rules)
{
    return mu_daily_make(game_salt, mu_daily_day_index(unix_s), rule_count, max_rules);
}

MU_INLINE uint8_t mu_daily_has_rule(const mu_daily_challenge* c, uint32_t rule_bit)
{
    if (!c || rule_bit >= 32u)
        return 0u;
    return (uint8_t)((c->rule_mask & (UINT32_C(1) << rule_bit)) != 0u);
}

MU_END_EXTERN_C

#endif /* MU_DAILY_SEED_H */
