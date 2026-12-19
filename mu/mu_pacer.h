#pragma once
#ifndef MU_PACER_H
#define MU_PACER_H

/*
 * mu_pacer.h — small pure-math engagement, fairness, and economy helpers.
 *
 * Covers escalating revive cost (capped and disabled in ranked modes), near-miss
 * progress toward a target, endowed-progress bar lifting, daily percentile medal
 * tiers, and rage-quit classification. Zero state, zero allocation.
 */

#include "mu_common.h"

MU_BEGIN_EXTERN_C

typedef enum mu_pacer_medal {
    MU_MEDAL_NONE     = 0u,
    MU_MEDAL_BRONZE   = 1u,
    MU_MEDAL_SILVER   = 2u,
    MU_MEDAL_GOLD     = 3u,
    MU_MEDAL_PLATINUM = 4u
} mu_pacer_medal;

/* Escalating revive cost: base_cost * (growth_num / growth_den)^revives_used.
 * Returns 0 when revives are disallowed (is_ranked != 0 or cap reached). */
MU_INLINE uint32_t mu_pacer_revive_cost(uint32_t base_cost,
                                        uint32_t revives_used,
                                        uint32_t max_revives,
                                        uint32_t growth_num,
                                        uint32_t growth_den,
                                        uint8_t  is_ranked)
{
    if (is_ranked || revives_used >= max_revives || base_cost == 0u || growth_den == 0u)
        return 0u;

    uint64_t cost = (uint64_t)base_cost;
    for (uint32_t i = 0u; i < revives_used; ++i) {
        if (growth_num > 0u && cost > UINT64_MAX / (uint64_t)growth_num)
            return UINT32_MAX;
        cost = (cost * (uint64_t)growth_num) / (uint64_t)growth_den;
        if (cost > (uint64_t)UINT32_MAX)
            return UINT32_MAX;
    }
    return (uint32_t)cost;
}

/* Progress in [0.0f, 1.0f] toward target; writes clamped remaining distance if requested. */
MU_INLINE float mu_pacer_near_miss(int64_t current, int64_t target, int64_t* out_remaining)
{
    if (target <= 0) {
        if (out_remaining) *out_remaining = 0;
        return 1.0f;
    }
    int64_t rem = (current >= target) ? 0 : (target - current);
    if (out_remaining) *out_remaining = rem;
    if (current <= 0) return 0.0f;
    if (current >= target) return 1.0f;
    return (float)current / (float)target;
}

/* Lifts raw progress [0, 1] into [floor_boost, 1] (endowed-progress effect). */
MU_INLINE float mu_pacer_endowed_progress(float raw_progress, float floor_boost)
{
    if (floor_boost < 0.0f) floor_boost = 0.0f;
    if (floor_boost > 0.9f) floor_boost = 0.9f;
    if (raw_progress < 0.0f) raw_progress = 0.0f;
    if (raw_progress > 1.0f) raw_progress = 1.0f;
    return floor_boost + (1.0f - floor_boost) * raw_progress;
}

/* Converts "top X%" (lower is better, e.g. 10.0f == top 10%) to a medal tier. */
MU_INLINE mu_pacer_medal mu_pacer_medal_from_percentile(float top_pct)
{
    if (top_pct <= 0.0f)  return MU_MEDAL_NONE;
    if (top_pct <= 1.0f)  return MU_MEDAL_PLATINUM;
    if (top_pct <= 10.0f) return MU_MEDAL_GOLD;
    if (top_pct <= 30.0f) return MU_MEDAL_SILVER;
    if (top_pct <= 60.0f) return MU_MEDAL_BRONZE;
    return MU_MEDAL_NONE;
}

MU_INLINE uint8_t mu_pacer_is_rage_quit(uint32_t ms_since_death, uint32_t threshold_ms)
{
    return (uint8_t)(ms_since_death <= threshold_ms);
}

MU_END_EXTERN_C

#endif /* MU_PACER_H */
