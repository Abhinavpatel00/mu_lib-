#pragma once
#ifndef MU_DDA_H
#define MU_DDA_H

/*
 * mu_dda.h — optional dynamic difficulty adjustment & difficulty-prompt helper.
 *
 * WHY THIS EXISTS: Players vary widely in skill. Rather than opaque rigging,
 * games can track an EMA of normalized run performance and either (a) surface
 * an honest "Try easier / harder?" prompt after a streak, or (b) apply an
 * opt-in bounded multiplier. Ranked, daily, and multiplayer modes always bypass
 * DDA so shared seeds stay strictly fair.
 */

#include "mu_common.h"

MU_BEGIN_EXTERN_C

typedef enum mu_dda_prompt {
    MU_DDA_PROMPT_NONE   = 0u,
    MU_DDA_PROMPT_EASIER = 1u,
    MU_DDA_PROMPT_HARDER = 2u
} mu_dda_prompt;

typedef struct mu_dda_config {
    float    ema_alpha;      /* e.g. 0.25f */
    float    target_perf;    /* e.g. 1.0f == expected par run */
    float    deadzone;       /* e.g. 0.15f around target_perf */
    float    step_per_run;   /* max difficulty multiplier nudge per run */
    float    min_mul;        /* e.g. 0.90f */
    float    max_mul;        /* e.g. 1.10f */
    float    easier_thresh;  /* perf_ratio < easier_thresh increments low_streak */
    float    harder_thresh;  /* perf_ratio > harder_thresh increments high_streak */
    uint16_t prompt_streak;  /* consecutive runs before suggesting a change */
    uint16_t min_runs;       /* runs required before prompting or nudging */
} mu_dda_config;

typedef struct mu_dda_state {
    float    perf_ema;
    float    diff_mul;
    uint32_t runs;
    uint16_t low_streak;
    uint16_t high_streak;
    uint8_t  enabled;
    uint8_t  reserved_[3];
} mu_dda_state;

MU_STATIC_ASSERT(sizeof(mu_dda_state) == 20, "mu_dda_state expected packed layout");

MU_INLINE mu_dda_config mu_dda_default_config(void)
{
    mu_dda_config c;
    c.ema_alpha = 0.25f;
    c.target_perf = 1.0f;
    c.deadzone = 0.15f;
    c.step_per_run = 0.02f;
    c.min_mul = 0.90f;
    c.max_mul = 1.10f;
    c.easier_thresh = 0.55f;
    c.harder_thresh = 1.65f;
    c.prompt_streak = 3u;
    c.min_runs = 2u;
    return c;
}

MU_INLINE void mu_dda_init(mu_dda_state* s, const mu_dda_config* cfg, uint8_t enabled)
{
    MU_ASSERT(s != NULL && cfg != NULL);
    s->perf_ema = cfg->target_perf;
    s->diff_mul = 1.0f;
    s->runs = 0u;
    s->low_streak = 0u;
    s->high_streak = 0u;
    s->enabled = enabled ? 1u : 0u;
    s->reserved_[0] = 0u;
    s->reserved_[1] = 0u;
    s->reserved_[2] = 0u;
}

MU_INLINE void mu_dda_reset_streaks(mu_dda_state* s)
{
    MU_ASSERT(s != NULL);
    s->low_streak = 0u;
    s->high_streak = 0u;
}

MU_INLINE float mu_dda_effective_mul(const mu_dda_state* s, uint8_t is_ranked)
{
    if (!s || !s->enabled || is_ranked)
        return 1.0f;
    return s->diff_mul;
}

/* Records one completed run's performance ratio (e.g. score / par_score).
 * Returns MU_DDA_PROMPT_EASIER / _HARDER when a streak hits cfg->prompt_streak.
 * Ranked runs never mutate state or trigger nudges. */
MU_INLINE mu_dda_prompt mu_dda_record_run(mu_dda_state* s,
                                          const mu_dda_config* cfg,
                                          float perf_ratio,
                                          uint8_t is_ranked)
{
    MU_ASSERT(s != NULL && cfg != NULL);
    if (is_ranked)
        return MU_DDA_PROMPT_NONE;

    if (perf_ratio < 0.0f) perf_ratio = 0.0f;
    if (perf_ratio > 8.0f) perf_ratio = 8.0f;

    if (s->runs == 0u) {
        s->perf_ema = perf_ratio;
    } else {
        s->perf_ema += cfg->ema_alpha * (perf_ratio - s->perf_ema);
    }
    s->runs += 1u;

    if (perf_ratio < cfg->easier_thresh) {
        s->low_streak += 1u;
        s->high_streak = 0u;
    } else if (perf_ratio > cfg->harder_thresh) {
        s->high_streak += 1u;
        s->low_streak = 0u;
    } else {
        s->low_streak = 0u;
        s->high_streak = 0u;
    }

    if (s->enabled && s->runs >= (uint32_t)cfg->min_runs) {
        float err = s->perf_ema - cfg->target_perf;
        if (err > cfg->deadzone) {
            s->diff_mul += cfg->step_per_run;
        } else if (err < -cfg->deadzone) {
            s->diff_mul -= cfg->step_per_run;
        }
        if (s->diff_mul < cfg->min_mul) s->diff_mul = cfg->min_mul;
        if (s->diff_mul > cfg->max_mul) s->diff_mul = cfg->max_mul;
    }

    if (s->runs >= (uint32_t)cfg->min_runs && cfg->prompt_streak > 0u) {
        if (s->low_streak >= cfg->prompt_streak)
            return MU_DDA_PROMPT_EASIER;
        if (s->high_streak >= cfg->prompt_streak)
            return MU_DDA_PROMPT_HARDER;
    }
    return MU_DDA_PROMPT_NONE;
}

MU_END_EXTERN_C

#endif /* MU_DDA_H */
