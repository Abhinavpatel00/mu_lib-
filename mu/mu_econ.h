#pragma once
#ifndef MU_ECON_H
#define MU_ECON_H

/*
 * mu_econ.h — closed-form idle economy, bulk-buy, milestone, and prestige math.
 *
 * WHY THIS EXISTS: Loop-summing geometric upgrade costs (base * r^k) stalls
 * on large bulk buys ("Buy MAX" across thousands of levels) and drifts across
 * implementations. Closed-form geometric series with exact +/-1 boundary checks
 * stay O(1) and guarantee the returned count never exceeds budget.
 */

#include "mu_sci.h"

MU_BEGIN_EXTERN_C

/* Single-upgrade cost at `level`: base * rate^level. */
MU_INLINE mu_sci mu_econ_cost(mu_sci base, double rate, uint64_t level)
{
    MU_ASSERT(rate > 0.0);
    if (level == 0u || rate == 1.0)
        return base;
    return mu_sci_mul(base, mu_sci_pow_f64(mu_sci_from_double(rate), (double)level));
}

/* Total cost of buying `count` levels starting at `level`. */
MU_INLINE mu_sci mu_econ_bulk_cost(mu_sci base, double rate, uint64_t level, uint64_t count)
{
    MU_ASSERT(rate > 0.0);
    if (count == 0u || mu_sci_is_zero(base))
        return mu_sci_zero();

    mu_sci first = mu_econ_cost(base, rate, level);
    if (count == 1u)
        return first;
    if (fabs(rate - 1.0) < 1e-12)
        return mu_sci_mul_f64(first, (double)count);

    mu_sci rn = mu_sci_pow_f64(mu_sci_from_double(rate), (double)count);
    mu_sci one = mu_sci_from_parts(1.0, 0);
    mu_sci num = mu_sci_sub(rn, one);
    mu_sci denom = mu_sci_from_double(rate - 1.0);
    return mu_sci_mul(first, mu_sci_div(num, denom));
}

/* Maximum levels purchasable from `level` without exceeding `budget`. */
MU_INLINE uint64_t mu_econ_max_buy(mu_sci budget, mu_sci base, double rate, uint64_t level)
{
    MU_ASSERT(rate > 0.0);
    if (mu_sci_is_zero(budget) || mu_sci_is_zero(base))
        return 0u;

    mu_sci first = mu_econ_cost(base, rate, level);
    if (mu_sci_cmp(budget, first) < 0)
        return 0u;

    if (fabs(rate - 1.0) < 1e-12) {
        double ratio = mu_sci_to_double(mu_sci_div(budget, first));
        if (!isfinite(ratio) || ratio >= (double)UINT64_MAX)
            return UINT64_MAX;
        return (uint64_t)floor(ratio);
    }

    /* budget * (rate - 1) / first + 1 = rate^n */
    mu_sci term = mu_sci_div(mu_sci_mul_f64(budget, rate - 1.0), first);
    mu_sci rhs = mu_sci_add(term, mu_sci_from_parts(1.0, 0));
    double n_f = mu_sci_log10(rhs) / log10(rate);
    if (n_f <= 0.0)
        return 0u;
    if (n_f >= (double)UINT64_MAX)
        return UINT64_MAX;

    uint64_t n = (uint64_t)floor(n_f);
    /* Guard log10/pow rounding at exact budget boundaries. */
    while (n > 0u && mu_sci_cmp(mu_econ_bulk_cost(base, rate, level, n), budget) > 0)
        --n;
    while (n < UINT64_MAX && mu_sci_cmp(mu_econ_bulk_cost(base, rate, level, n + 1u), budget) <= 0)
        ++n;
    return n;
}

/* Product of milestone multipliers for sorted SoA levels[] <= cur_level. */
MU_INLINE double mu_econ_milestone_mult(const uint32_t* MU_RESTRICT levels,
                                        const float* MU_RESTRICT mults,
                                        uint32_t count,
                                        uint64_t cur_level)
{
    double acc = 1.0;
    for (uint32_t i = 0u; i < count; ++i) {
        if ((uint64_t)levels[i] > cur_level)
            break;
        acc *= (double)mults[i];
    }
    return acc;
}

/* Index of the first milestone strictly above `cur_level`; returns count if none remain. */
MU_INLINE uint32_t mu_econ_next_milestone(const uint32_t* levels,
                                          uint32_t count,
                                          uint64_t cur_level)
{
    uint32_t lo = 0u;
    uint32_t hi = count;
    while (lo < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1u);
        if ((uint64_t)levels[mid] <= cur_level)
            lo = mid + 1u;
        else
            hi = mid;
    }
    return lo;
}

MU_INLINE double mu_econ_softcap(double value, double threshold, double power)
{
    MU_ASSERT(threshold > 0.0);
    if (value <= threshold)
        return value;
    return threshold * pow(value / threshold, power);
}

MU_INLINE mu_sci mu_econ_softcap_sci(mu_sci value, mu_sci threshold, double power)
{
    MU_ASSERT(threshold.m > 0.0);
    if (mu_sci_cmp(value, threshold) <= 0)
        return value;
    mu_sci ratio = mu_sci_div(value, threshold);
    return mu_sci_mul(threshold, mu_sci_pow_f64(ratio, power));
}

/* Prestige currency gained = max(0, floor((lifetime / divisor)^exponent) - claimed). */
MU_INLINE mu_sci mu_econ_prestige_gain(mu_sci lifetime_earned,
                                       mu_sci divisor,
                                       double exponent,
                                       mu_sci already_claimed)
{
    MU_ASSERT(divisor.m > 0.0);
    if (mu_sci_cmp(lifetime_earned, divisor) < 0)
        return mu_sci_zero();

    mu_sci total = mu_sci_pow_f64(mu_sci_div(lifetime_earned, divisor), exponent);
    if (total.e < 16) {
        double v = floor(mu_sci_to_double(total));
        total = mu_sci_from_double(v);
    }
    return mu_sci_sub_clamp(total, already_claimed);
}

MU_END_EXTERN_C

#endif /* MU_ECON_H */
