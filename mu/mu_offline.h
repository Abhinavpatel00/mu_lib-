#pragma once
#ifndef MU_OFFLINE_H
#define MU_OFFLINE_H

/*
 * mu_offline.h — wall-clock offline delta clamping and bounded catch-up helpers.
 *
 * WHY THIS EXISTS: Calculating offline idle progress requires guarding against
 * backwards NTP/timezone wall-clock jumps, ignoring trivial foreground pauses,
 * capping offline duration, and bounding stateful simulation catch-up so startup
 * never freezes when a player returns after days away.
 */

#include "mu_sci.h"
#include "mu_time.h"

MU_BEGIN_EXTERN_C

typedef struct mu_offline_delta {
    uint64_t raw_seconds;
    uint64_t clamped_seconds;
    uint8_t  skew_detected;
    uint8_t  capped;
    uint8_t  below_threshold;
    uint8_t  reserved_;
} mu_offline_delta;

MU_STATIC_ASSERT(sizeof(mu_offline_delta) == 24, "mu_offline_delta expected packed layout");

typedef void (*mu_offline_step_fn)(double dt, void* ctx);

/* Computes clamped offline seconds between saved and current UTC unix seconds. */
MU_INLINE mu_offline_delta mu_offline_compute_delta(int64_t saved_unix_s,
                                                    int64_t now_unix_s,
                                                    uint64_t min_threshold_s,
                                                    uint64_t max_cap_s)
{
    mu_offline_delta r;
    r.raw_seconds = 0u;
    r.clamped_seconds = 0u;
    r.skew_detected = 0u;
    r.capped = 0u;
    r.below_threshold = 0u;
    r.reserved_ = 0u;

    if (now_unix_s < saved_unix_s) {
        r.skew_detected = 1u;
        return r;
    }

    uint64_t delta = (uint64_t)(now_unix_s - saved_unix_s);
    r.raw_seconds = delta;

    if (delta < min_threshold_s) {
        r.below_threshold = 1u;
        return r;
    }

    if (max_cap_s > 0u && delta > max_cap_s) {
        r.clamped_seconds = max_cap_s;
        r.capped = 1u;
    } else {
        r.clamped_seconds = delta;
    }
    return r;
}

/* Convenience wrapper reading the current wall clock from mu_time.h. */
MU_INLINE mu_offline_delta mu_offline_since(int64_t saved_unix_s,
                                            uint64_t min_threshold_s,
                                            uint64_t max_cap_s)
{
    return mu_offline_compute_delta(saved_unix_s, mu_wall_unix_s(), min_threshold_s, max_cap_s);
}

/* Analytical O(1) earnings: rate_per_sec * clamped_seconds * efficiency. */
MU_INLINE mu_sci mu_offline_earn_sci(mu_sci rate_per_sec, uint64_t clamped_seconds, double efficiency)
{
    if (clamped_seconds == 0u || efficiency <= 0.0 || mu_sci_is_zero(rate_per_sec))
        return mu_sci_zero();
    return mu_sci_mul_f64(mu_sci_mul(rate_per_sec, mu_sci_from_u64(clamped_seconds)), efficiency);
}

/* Bounded catch-up loop: runs <= max_steps ticks, widening step_dt when needed. */
MU_INLINE uint32_t mu_offline_simulate(uint64_t clamped_seconds,
                                       double base_step_dt,
                                       uint32_t max_steps,
                                       mu_offline_step_fn step_fn,
                                       void* ctx)
{
    MU_ASSERT(base_step_dt > 0.0 && max_steps > 0u && step_fn != NULL);
    if (clamped_seconds == 0u)
        return 0u;

    double total = (double)clamped_seconds;
    double exact_steps = ceil(total / base_step_dt);
    uint32_t steps = (exact_steps >= (double)max_steps) ? max_steps : (uint32_t)exact_steps;
    if (steps == 0u)
        steps = 1u;

    double dt = total / (double)steps;
    for (uint32_t i = 0u; i < steps; ++i)
        step_fn(dt, ctx);
    return steps;
}

MU_END_EXTERN_C

#endif /* MU_OFFLINE_H */
