#pragma once
#ifndef MU_LOOT_H
#define MU_LOOT_H

/*
 * mu_loot.h — O(1) Vose alias-method weighted drop table, pity & unique reroll.
 *
 * WHY THIS EXISTS: Loot boxes, perk drafts, and gear drops roll weighted tables
 * repeatedly. Vose's alias method samples any discrete weight distribution in
 * exact O(1) time (no binary search, no pointer chasing) using two flat arrays,
 * paired with an 8-byte pity state and bitset-backed duplicate reroll.
 */

#include "mu_pcg.h"

MU_BEGIN_EXTERN_C

typedef struct mu_loot_table {
    double*   prob;
    uint32_t* alias;
    uint32_t  count;
    uint32_t  cap;
    uint32_t  owned;
} mu_loot_table;

typedef struct mu_pity_state {
    uint32_t misses;
    uint32_t hard_pity; /* force rare hit when misses >= hard_pity */
} mu_pity_state;

MU_STATIC_ASSERT(sizeof(mu_pity_state) == 8, "mu_pity_state must fit in 8 bytes");

MU_INLINE bool mu_loot_init_static(mu_loot_table* t,
                                   uint32_t cap,
                                   double* prob_buf,
                                   uint32_t* alias_buf)
{
    MU_ASSERT(t != NULL && cap > 0u);
    t->prob = prob_buf;
    t->alias = alias_buf;
    t->count = 0u;
    t->cap = cap;
    t->owned = 0u;
    return true;
}

MU_INLINE bool mu_loot_init(mu_loot_table* t, uint32_t cap)
{
    MU_ASSERT(t != NULL && cap > 0u);
    t->prob = (double*)MU_MALLOC((size_t)cap * sizeof(double));
    t->alias = (uint32_t*)MU_MALLOC((size_t)cap * sizeof(uint32_t));
    if (!t->prob || !t->alias) {
        MU_FREE(t->prob);
        MU_FREE(t->alias);
        return false;
    }
    t->count = 0u;
    t->cap = cap;
    t->owned = 1u;
    return true;
}

MU_INLINE void mu_loot_destroy(mu_loot_table* t)
{
    if (t->owned) {
        MU_FREE(t->prob);
        MU_FREE(t->alias);
    }
    t->prob = NULL;
    t->alias = NULL;
    t->count = 0u;
    t->cap = 0u;
    t->owned = 0u;
}

/* Builds alias table using caller scratch_work[2 * count] (zero allocation). */
MU_INLINE bool mu_loot_build_with_scratch(mu_loot_table* MU_RESTRICT t,
                                          const double* MU_RESTRICT weights,
                                          uint32_t count,
                                          uint32_t* MU_RESTRICT scratch_work)
{
    MU_ASSERT(t != NULL && count > 0u && count <= t->cap);
    double sum = 0.0;
    for (uint32_t i = 0u; i < count; ++i) {
        if (weights[i] < 0.0)
            return false;
        sum += weights[i];
    }
    if (sum <= 0.0)
        return false;

    uint32_t* small_stk = scratch_work;
    uint32_t* large_stk = scratch_work + count;
    uint32_t small_top = 0u;
    uint32_t large_top = 0u;

    double scale = (double)count / sum;
    for (uint32_t i = 0u; i < count; ++i) {
        double p = weights[i] * scale;
        t->prob[i] = p;
        if (p < 1.0)
            small_stk[small_top++] = i;
        else
            large_stk[large_top++] = i;
    }

    while (small_top > 0u && large_top > 0u) {
        uint32_t l = small_stk[--small_top];
        uint32_t g = large_stk[--large_top];
        t->alias[l] = g;
        t->prob[g] = (t->prob[g] + t->prob[l]) - 1.0;
        if (t->prob[g] < 1.0)
            small_stk[small_top++] = g;
        else
            large_stk[large_top++] = g;
    }

    while (large_top > 0u) {
        uint32_t g = large_stk[--large_top];
        t->prob[g] = 1.0;
        t->alias[g] = g;
    }
    while (small_top > 0u) {
        uint32_t l = small_stk[--small_top];
        t->prob[l] = 1.0;
        t->alias[l] = l;
    }

    t->count = count;
    return true;
}

MU_INLINE bool mu_loot_build(mu_loot_table* MU_RESTRICT t,
                             const double* MU_RESTRICT weights,
                             uint32_t count)
{
    MU_ASSERT(count > 0u && count <= t->cap);
    uint32_t* work = (uint32_t*)MU_MALLOC((size_t)count * 2u * sizeof(uint32_t));
    if (!work)
        return false;
    bool ok = mu_loot_build_with_scratch(t, weights, count, work);
    MU_FREE(work);
    return ok;
}

/* Exact O(1) weighted draw. */
MU_INLINE uint32_t mu_loot_roll(const mu_loot_table* t, mu_pcg32* rng)
{
    MU_ASSERT(t->count > 0u);
    /* Lemire-style bounded u32 index + 53-bit uniform [0, 1) threshold */
    uint32_t r0 = mu_pcg32_next_u32(rng);
    uint32_t idx = (uint32_t)(((uint64_t)r0 * (uint64_t)t->count) >> 32u);
    uint32_t r1 = mu_pcg32_next_u32(rng);
    uint32_t r2 = mu_pcg32_next_u32(rng);
    uint64_t u53 = (((uint64_t)r1 << 21u) | ((uint64_t)r2 >> 11u)) & ((1ULL << 53u) - 1ULL);
    double u = (double)u53 * (1.0 / 9007199254740992.0);
    return (u < t->prob[idx]) ? idx : t->alias[idx];
}

/* Updates pity counter; returns true if misses reached hard_pity BEFORE this roll. */
MU_INLINE uint32_t mu_loot_roll_pity(const mu_loot_table* t,
                                     mu_pcg32* rng,
                                     mu_pity_state* pity,
                                     const uint8_t* is_pity_target,
                                     uint32_t forced_idx)
{
    MU_ASSERT(t->count > 0u && forced_idx < t->count);
    uint32_t pick = (pity->misses + 1u >= pity->hard_pity && pity->hard_pity > 0u)
                  ? forced_idx
                  : mu_loot_roll(t, rng);
    if (is_pity_target[pick])
        pity->misses = 0u;
    else
        ++pity->misses;
    return pick;
}

/* Rolls avoiding owned items (1 bit per item in owned_bits); falls back to first unowned. */
MU_INLINE uint32_t mu_loot_roll_unique(const mu_loot_table* t,
                                       mu_pcg32* rng,
                                       const uint64_t* owned_bits,
                                       uint32_t max_rerolls)
{
    MU_ASSERT(t->count > 0u);
    for (uint32_t attempt = 0u; attempt <= max_rerolls; ++attempt) {
        uint32_t pick = mu_loot_roll(t, rng);
        if (((owned_bits[pick >> 6u] >> (pick & 63u)) & 1ULL) == 0ULL)
            return pick;
    }
    for (uint32_t i = 0u; i < t->count; ++i) {
        if (((owned_bits[i >> 6u] >> (i & 63u)) & 1ULL) == 0ULL)
            return i;
    }
    return mu_loot_roll(t, rng);
}

MU_END_EXTERN_C

#endif /* MU_LOOT_H */
