#pragma once
#ifndef MU_RETENTION_H
#define MU_RETENTION_H

/*
 * mu_retention.h — daily visit streak, forgiving calendar, and rested bonus.
 *
 * WHY THIS EXISTS: Most games reimplement fragile day-streak math and break on
 * backwards NTP/timezone clock jumps or punish players too harshly for missing
 * a single day. This header builds on mu_offline.h + mu_daily_seed.h with a
 * 24-byte trivially serializable state, configurable pause-vs-reset semantics,
 * and optional streak-freeze charges.
 */

#include "mu_daily_seed.h"
#include "mu_offline.h"

MU_BEGIN_EXTERN_C

typedef enum mu_retention_status {
    MU_RET_FIRST_VISIT  = 0u,
    MU_RET_SAME_DAY     = 1u,
    MU_RET_NEXT_DAY     = 2u,
    MU_RET_FROZEN_SAVED = 3u,
    MU_RET_MISSED_PAUSE = 4u,
    MU_RET_MISSED_RESET = 5u,
    MU_RET_CLOCK_SKEW   = 6u
} mu_retention_status;

typedef struct mu_retention_state {
    int64_t  last_visit_unix_s;
    uint32_t last_day_index;
    uint32_t streak;
    uint32_t best_streak;
    uint8_t  cycle_day;   /* 0 .. cycle_len - 1 */
    uint8_t  freezes;
    uint8_t  reserved_[2];
} mu_retention_state;

MU_STATIC_ASSERT(sizeof(mu_retention_state) == 24, "mu_retention_state expected packed layout");

typedef struct mu_retention_config {
    uint32_t cycle_len;           /* e.g. 7 for a 7-day calendar (clamped >= 1, <= 255) */
    uint32_t max_freezes;         /* cap on stored freeze charges (<= 255) */
    uint8_t  reset_on_miss;       /* 0 = pause/forgiving, 1 = reset streak & cycle_day */
    uint8_t  max_freeze_gap_days; /* max missed days a freeze may cover (e.g. 1 => gap==2) */
    uint8_t  reserved_[2];
} mu_retention_config;

typedef struct mu_retention_result {
    mu_retention_status status;
    uint32_t            gap_days;
    uint32_t            cycle_day;
    uint32_t            streak;
    uint8_t             reward_ready;
    uint8_t             freeze_used;
    uint8_t             reserved_[2];
} mu_retention_result;

MU_INLINE mu_retention_config mu_retention_default_config(void)
{
    mu_retention_config c;
    c.cycle_len = 7u;
    c.max_freezes = 2u;
    c.reset_on_miss = 0u; /* forgiving pause by default */
    c.max_freeze_gap_days = 1u;
    c.reserved_[0] = 0u;
    c.reserved_[1] = 0u;
    return c;
}

MU_INLINE void mu_retention_init(mu_retention_state* s)
{
    MU_ASSERT(s != NULL);
    s->last_visit_unix_s = 0;
    s->last_day_index = 0u;
    s->streak = 0u;
    s->best_streak = 0u;
    s->cycle_day = 0u;
    s->freezes = 0u;
    s->reserved_[0] = 0u;
    s->reserved_[1] = 0u;
}

MU_INLINE uint8_t mu_retention_add_freeze(mu_retention_state* s,
                                          const mu_retention_config* cfg,
                                          uint32_t count)
{
    MU_ASSERT(s != NULL && cfg != NULL);
    uint32_t cap = cfg->max_freezes > 255u ? 255u : cfg->max_freezes;
    uint32_t cur = (uint32_t)s->freezes;
    uint32_t next = (cur + count < cur) ? cap : (cur + count);
    if (next > cap)
        next = cap;
    s->freezes = (uint8_t)next;
    return s->freezes;
}

MU_INLINE mu_retention_result mu_retention_checkin(mu_retention_state* s,
                                                   const mu_retention_config* cfg,
                                                   int64_t now_unix_s)
{
    MU_ASSERT(s != NULL && cfg != NULL);
    mu_retention_result r;
    r.status = MU_RET_SAME_DAY;
    r.gap_days = 0u;
    r.cycle_day = s->cycle_day;
    r.streak = s->streak;
    r.reward_ready = 0u;
    r.freeze_used = 0u;
    r.reserved_[0] = 0u;
    r.reserved_[1] = 0u;

    uint32_t cycle_len = cfg->cycle_len;
    if (cycle_len == 0u) cycle_len = 1u;
    if (cycle_len > 255u) cycle_len = 255u;

    uint32_t today = mu_daily_day_index(now_unix_s);

    if (s->last_visit_unix_s == 0 && s->streak == 0u) {
        s->last_visit_unix_s = now_unix_s;
        s->last_day_index = today;
        s->streak = 1u;
        s->best_streak = 1u;
        s->cycle_day = 0u;
        r.status = MU_RET_FIRST_VISIT;
        r.cycle_day = 0u;
        r.streak = 1u;
        r.reward_ready = 1u;
        return r;
    }

    if (now_unix_s < s->last_visit_unix_s || today < s->last_day_index) {
        r.status = MU_RET_CLOCK_SKEW;
        return r;
    }

    uint32_t gap = today - s->last_day_index;
    r.gap_days = gap;
    if (gap == 0u) {
        s->last_visit_unix_s = now_unix_s;
        return r;
    }

    s->last_visit_unix_s = now_unix_s;
    s->last_day_index = today;

    if (gap == 1u) {
        s->streak += 1u;
        s->cycle_day = (uint8_t)(((uint32_t)s->cycle_day + 1u) % cycle_len);
        r.status = MU_RET_NEXT_DAY;
    } else {
        uint32_t missed = gap - 1u;
        if (s->freezes > 0u && missed <= (uint32_t)cfg->max_freeze_gap_days) {
            s->freezes -= 1u;
            s->streak += 1u;
            s->cycle_day = (uint8_t)(((uint32_t)s->cycle_day + 1u) % cycle_len);
            r.status = MU_RET_FROZEN_SAVED;
            r.freeze_used = 1u;
        } else if (cfg->reset_on_miss != 0u) {
            s->streak = 1u;
            s->cycle_day = 0u;
            r.status = MU_RET_MISSED_RESET;
        } else {
            /* Forgiving pause: keep streak & advance calendar slot cleanly. */
            if (s->streak == 0u) s->streak = 1u;
            s->cycle_day = (uint8_t)(((uint32_t)s->cycle_day + 1u) % cycle_len);
            r.status = MU_RET_MISSED_PAUSE;
        }
    }

    if (s->streak > s->best_streak)
        s->best_streak = s->streak;

    r.cycle_day = s->cycle_day;
    r.streak = s->streak;
    r.reward_ready = 1u;
    return r;
}

/* Skew-safe rested/comeback bonus factor in [0.0f, 1.0f]. */
MU_INLINE float mu_retention_rested_bonus(int64_t last_unix_s,
                                          int64_t now_unix_s,
                                          uint64_t min_away_s,
                                          uint64_t full_away_s)
{
    if (last_unix_s <= 0 || full_away_s <= min_away_s)
        return 0.0f;
    mu_offline_delta d = mu_offline_compute_delta(last_unix_s, now_unix_s, min_away_s, full_away_s);
    if (d.skew_detected || d.below_threshold)
        return 0.0f;
    if (d.clamped_seconds <= min_away_s)
        return 0.0f;
    float t = (float)(d.clamped_seconds - min_away_s) / (float)(full_away_s - min_away_s);
    return t > 1.0f ? 1.0f : t;
}

MU_END_EXTERN_C

#endif /* MU_RETENTION_H */
