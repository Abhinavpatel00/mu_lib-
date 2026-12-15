#pragma once
#ifndef MU_SCI_H
#define MU_SCI_H

/*
 * mu_sci.h — 16-byte normalized base-10 big-float for idle/incremental games.
 *
 * WHY THIS EXISTS: mu_bignum.h stores exact 288-digit unsigned integers with
 * no fractional arithmetic, division, or non-integer pow. Idle games regularly
 * exceed IEEE-754 double (~1.8e308) while multiplying by fractional growth rates
 * (1.07^level) and formatting suffixes (K/M/B/T/aa..zz).
 *
 * LAYOUT: { double m; int64_t e; } is 16 bytes — passes and returns in two
 * SysV x86-64 registers. Zero is canonically { 0.0, 0 }; non-zero values are
 * normalized to 1.0 <= |m| < 10.0 so exponent comparison is exact.
 */

#include "mu_common.h"

#include <math.h>
#include <stdio.h>

MU_BEGIN_EXTERN_C

enum {
    MU_SCI_SIG_DIGITS = 17,
    MU_SCI_ALPHA_START_TIER = 5,     /* 10^15 = "aa", after K/M/B/T */
    MU_SCI_ALPHA_TIER_COUNT = 26 * 26
};

typedef struct mu_sci {
    double  m; /* 0.0 when zero, else 1.0 <= fabs(m) < 10.0 */
    int64_t e; /* base-10 exponent */
} mu_sci;

MU_STATIC_ASSERT(sizeof(mu_sci) == 16, "mu_sci must fit in two SysV registers");

MU_INLINE mu_sci mu_sci_zero(void)
{
    mu_sci r;
    r.m = 0.0;
    r.e = 0;
    return r;
}

MU_INLINE mu_sci mu_sci_norm(double m, int64_t e)
{
    mu_sci r;
    if (m == 0.0 || !isfinite(m)) {
        r.m = 0.0;
        r.e = 0;
        return r;
    }

    double am = fabs(m);
    if (am >= 1.0 && am < 10.0) {
        r.m = m;
        r.e = e;
        return r;
    }
    if (am >= 10.0 && am < 100.0) {
        r.m = m * 0.1;
        r.e = e + 1;
        return r;
    }
    if (am >= 0.1 && am < 1.0) {
        r.m = m * 10.0;
        r.e = e - 1;
        return r;
    }

    int64_t shift = (int64_t)floor(log10(am));
    m *= pow(10.0, -(double)shift);
    e += shift;
    /* Correct log10 rounding on exact powers of 10 (e.g. 1000.0). */
    while (fabs(m) >= 10.0) {
        m *= 0.1;
        e += 1;
    }
    while (fabs(m) < 1.0 && m != 0.0) {
        m *= 10.0;
        e -= 1;
    }
    r.m = m;
    r.e = e;
    return r;
}

MU_INLINE mu_sci mu_sci_from_parts(double m, int64_t e)
{
    return mu_sci_norm(m, e);
}

MU_INLINE mu_sci mu_sci_from_double(double v)
{
    return mu_sci_norm(v, 0);
}

MU_INLINE mu_sci mu_sci_from_u64(uint64_t v)
{
    return mu_sci_norm((double)v, 0);
}

MU_INLINE double mu_sci_to_double(mu_sci a)
{
    if (a.m == 0.0)
        return 0.0;
    if (a.e > 308)
        return (a.m > 0.0) ? INFINITY : -INFINITY;
    if (a.e < -324)
        return 0.0;
    return a.m * pow(10.0, (double)a.e);
}

MU_INLINE bool mu_sci_is_zero(mu_sci a)
{
    return a.m == 0.0;
}

MU_INLINE mu_sci mu_sci_neg(mu_sci a)
{
    mu_sci r;
    r.m = (a.m == 0.0) ? 0.0 : -a.m;
    r.e = a.e;
    return r;
}

MU_INLINE int mu_sci_cmp(mu_sci a, mu_sci b)
{
    int sa = (a.m > 0.0) - (a.m < 0.0);
    int sb = (b.m > 0.0) - (b.m < 0.0);
    if (sa != sb)
        return (sa > sb) ? 1 : -1;
    if (sa == 0)
        return 0;
    if (a.e != b.e) {
        int e_gt = (a.e > b.e) ? 1 : -1;
        return (sa > 0) ? e_gt : -e_gt;
    }
    if (a.m == b.m)
        return 0;
    return (a.m > b.m) ? 1 : -1;
}

MU_INLINE mu_sci mu_sci_max(mu_sci a, mu_sci b)
{
    return (mu_sci_cmp(a, b) >= 0) ? a : b;
}

MU_INLINE mu_sci mu_sci_min(mu_sci a, mu_sci b)
{
    return (mu_sci_cmp(a, b) <= 0) ? a : b;
}

MU_INLINE mu_sci mu_sci_add(mu_sci a, mu_sci b)
{
    if (a.m == 0.0)
        return b;
    if (b.m == 0.0)
        return a;
    if (a.e < b.e) {
        mu_sci tmp = a;
        a = b;
        b = tmp;
    }
    int64_t diff = a.e - b.e;
    if (diff > MU_SCI_SIG_DIGITS)
        return a;
    return mu_sci_norm(a.m + b.m * pow(10.0, -(double)diff), a.e);
}

MU_INLINE mu_sci mu_sci_sub(mu_sci a, mu_sci b)
{
    return mu_sci_add(a, mu_sci_neg(b));
}

MU_INLINE mu_sci mu_sci_sub_clamp(mu_sci a, mu_sci b)
{
    if (mu_sci_cmp(a, b) <= 0)
        return mu_sci_zero();
    return mu_sci_sub(a, b);
}

MU_INLINE mu_sci mu_sci_mul(mu_sci a, mu_sci b)
{
    if (a.m == 0.0 || b.m == 0.0)
        return mu_sci_zero();
    return mu_sci_norm(a.m * b.m, a.e + b.e);
}

MU_INLINE mu_sci mu_sci_mul_f64(mu_sci a, double k)
{
    if (a.m == 0.0 || k == 0.0)
        return mu_sci_zero();
    return mu_sci_norm(a.m * k, a.e);
}

MU_INLINE mu_sci mu_sci_div(mu_sci a, mu_sci b)
{
    MU_ASSERT(b.m != 0.0);
    if (a.m == 0.0)
        return mu_sci_zero();
    return mu_sci_norm(a.m / b.m, a.e - b.e);
}

MU_INLINE double mu_sci_log10(mu_sci a)
{
    MU_ASSERT(a.m > 0.0);
    return log10(a.m) + (double)a.e;
}

MU_INLINE mu_sci mu_sci_pow10_f64(double exp10)
{
    double whole = floor(exp10);
    double frac = exp10 - whole;
    return mu_sci_norm(pow(10.0, frac), (int64_t)whole);
}

MU_INLINE mu_sci mu_sci_pow_f64(mu_sci base, double exp)
{
    if (exp == 0.0)
        return mu_sci_from_parts(1.0, 0);
    if (base.m == 0.0)
        return mu_sci_zero();
    MU_ASSERT(base.m > 0.0);
    return mu_sci_pow10_f64(mu_sci_log10(base) * exp);
}

MU_INLINE mu_sci mu_sci_pow_u64(mu_sci base, uint64_t exp)
{
    mu_sci res = mu_sci_from_parts(1.0, 0);
    while (exp > 0u) {
        if (exp & 1u)
            res = mu_sci_mul(res, base);
        exp >>= 1u;
        if (exp > 0u)
            base = mu_sci_mul(base, base);
    }
    return res;
}

MU_INLINE int mu_sci_format_sci(mu_sci a, char* buf, size_t cap, uint32_t decimals)
{
    MU_ASSERT(buf != NULL && cap > 0u);
    if (a.m == 0.0)
        return snprintf(buf, cap, "0");
    return snprintf(buf, cap, "%.*fe%lld", (int)decimals, a.m, (long long)a.e);
}

/* Formats with K/M/B/T then aa..zz suffixes; falls back to scientific outside [0, 10^2043). */
MU_INLINE int mu_sci_format(mu_sci a, char* buf, size_t cap, uint32_t decimals)
{
    static const char* const k_short_suffixes[] = { "", "K", "M", "B", "T" };

    MU_ASSERT(buf != NULL && cap > 0u);
    if (a.m == 0.0)
        return snprintf(buf, cap, "0");
    if (a.e < 0)
        return mu_sci_format_sci(a, buf, cap, decimals);
    if (a.e < 3) {
        double v = mu_sci_to_double(a);
        return snprintf(buf, cap, "%.*f", (int)decimals, v);
    }

    int64_t tier = a.e / 3;
    int64_t rem = a.e - tier * 3;
    double scale = (rem == 0) ? 1.0 : ((rem == 1) ? 10.0 : 100.0);
    double disp = a.m * scale;
    double half_ulp = 0.5 * pow(10.0, -(double)decimals);
    if (fabs(disp) >= 1000.0 - half_ulp) {
        disp *= 0.001;
        tier += 1;
    }

    if (tier < MU_SCI_ALPHA_START_TIER)
        return snprintf(buf, cap, "%.*f%s", (int)decimals, disp, k_short_suffixes[tier]);

    int64_t alpha_idx = tier - MU_SCI_ALPHA_START_TIER;
    if (alpha_idx < MU_SCI_ALPHA_TIER_COUNT) {
        char suf[3];
        suf[0] = (char)('a' + (alpha_idx / 26));
        suf[1] = (char)('a' + (alpha_idx % 26));
        suf[2] = '\0';
        return snprintf(buf, cap, "%.*f%s", (int)decimals, disp, suf);
    }
    return mu_sci_format_sci(a, buf, cap, decimals);
}

MU_END_EXTERN_C

#endif /* MU_SCI_H */
