#pragma once
#ifndef MU_MOD_H
#define MU_MOD_H

/*
 * mu_mod.h — SoA stat modifier accumulator and dense active timed-buff pool.
 *
 * WHY THIS EXISTS: Games accumulate flat, additive-percent, and multiplicative
 * modifiers from upgrades, gear, and temporary boosts onto stats (cook speed,
 * walk speed, profit, crit chance). Storing stats as parallel SoA arrays and
 * keeping timed buffs in a dense swap-remove pool avoids per-entity flag scans
 * and eliminates floating-point drift on buff expiry by recomputing only stats
 * touched by active/expired buffs.
 */

#include "mu_common.h"

MU_BEGIN_EXTERN_C

typedef enum mu_mod_op {
    MU_MOD_FLAT    = 0u,
    MU_MOD_ADD_PCT = 1u,
    MU_MOD_MUL     = 2u
} mu_mod_op;

typedef struct mu_mod_table {
    double*   base;
    double*   perm_flat;
    double*   perm_add_pct;
    double*   perm_mul;
    double*   cached;       /* (base + total_flat) * (1 + total_add_pct) * total_mul */
    uint64_t* dirty_bits;   /* 1 bit per stat, ceil(cap / 64) words */
    uint32_t  count;
    uint32_t  cap;
    uint32_t  owned;
} mu_mod_table;

typedef struct mu_buff_pool {
    uint32_t* stat_id;
    uint8_t*  op;
    double*   value;
    double*   remaining;
    uint32_t  count;
    uint32_t  cap;
    uint32_t  owned;
} mu_buff_pool;

MU_INLINE uint32_t mu_mod_dirty_words(uint32_t cap)
{
    return (cap + 63u) >> 6u;
}

MU_INLINE void mu_mod_mark_dirty(mu_mod_table* t, uint32_t stat_id)
{
    MU_ASSERT(stat_id < t->count);
    t->dirty_bits[stat_id >> 6u] |= ((uint64_t)1u << (stat_id & 63u));
}

MU_INLINE void mu_mod_reset_values(mu_mod_table* t, uint32_t count)
{
    MU_ASSERT(count <= t->cap);
    t->count = count;
    for (uint32_t i = 0u; i < count; ++i) {
        t->base[i] = 0.0;
        t->perm_flat[i] = 0.0;
        t->perm_add_pct[i] = 0.0;
        t->perm_mul[i] = 1.0;
        t->cached[i] = 0.0;
    }
    uint32_t words = mu_mod_dirty_words(t->cap);
    for (uint32_t w = 0u; w < words; ++w)
        t->dirty_bits[w] = 0u;
}

MU_INLINE bool mu_mod_table_init_static(mu_mod_table* t,
                                        uint32_t cap,
                                        double* base,
                                        double* perm_flat,
                                        double* perm_add_pct,
                                        double* perm_mul,
                                        double* cached,
                                        uint64_t* dirty_bits)
{
    MU_ASSERT(t != NULL && cap > 0u);
    t->base = base;
    t->perm_flat = perm_flat;
    t->perm_add_pct = perm_add_pct;
    t->perm_mul = perm_mul;
    t->cached = cached;
    t->dirty_bits = dirty_bits;
    t->cap = cap;
    t->owned = 0u;
    mu_mod_reset_values(t, cap);
    return true;
}

MU_INLINE bool mu_mod_table_init(mu_mod_table* t, uint32_t cap)
{
    MU_ASSERT(t != NULL && cap > 0u);
    uint32_t words = mu_mod_dirty_words(cap);
    t->base = (double*)MU_MALLOC((size_t)cap * sizeof(double));
    t->perm_flat = (double*)MU_MALLOC((size_t)cap * sizeof(double));
    t->perm_add_pct = (double*)MU_MALLOC((size_t)cap * sizeof(double));
    t->perm_mul = (double*)MU_MALLOC((size_t)cap * sizeof(double));
    t->cached = (double*)MU_MALLOC((size_t)cap * sizeof(double));
    t->dirty_bits = (uint64_t*)MU_MALLOC((size_t)words * sizeof(uint64_t));
    if (!t->base || !t->perm_flat || !t->perm_add_pct || !t->perm_mul || !t->cached || !t->dirty_bits) {
        MU_FREE(t->base);
        MU_FREE(t->perm_flat);
        MU_FREE(t->perm_add_pct);
        MU_FREE(t->perm_mul);
        MU_FREE(t->cached);
        MU_FREE(t->dirty_bits);
        return false;
    }
    t->cap = cap;
    t->owned = 1u;
    mu_mod_reset_values(t, cap);
    return true;
}

MU_INLINE void mu_mod_table_destroy(mu_mod_table* t)
{
    if (t->owned) {
        MU_FREE(t->base);
        MU_FREE(t->perm_flat);
        MU_FREE(t->perm_add_pct);
        MU_FREE(t->perm_mul);
        MU_FREE(t->cached);
        MU_FREE(t->dirty_bits);
    }
    t->base = NULL;
    t->perm_flat = NULL;
    t->perm_add_pct = NULL;
    t->perm_mul = NULL;
    t->cached = NULL;
    t->dirty_bits = NULL;
    t->count = 0u;
    t->cap = 0u;
    t->owned = 0u;
}

MU_INLINE void mu_mod_set_base(mu_mod_table* t, uint32_t stat_id, double base_val)
{
    MU_ASSERT(stat_id < t->count);
    t->base[stat_id] = base_val;
    mu_mod_mark_dirty(t, stat_id);
}

MU_INLINE void mu_mod_add_perm(mu_mod_table* t, uint32_t stat_id, mu_mod_op op, double value)
{
    MU_ASSERT(stat_id < t->count);
    if (op == MU_MOD_FLAT)
        t->perm_flat[stat_id] += value;
    else if (op == MU_MOD_ADD_PCT)
        t->perm_add_pct[stat_id] += value;
    else
        t->perm_mul[stat_id] *= value;
    mu_mod_mark_dirty(t, stat_id);
}

MU_INLINE void mu_mod_clear_perm(mu_mod_table* t, uint32_t stat_id)
{
    MU_ASSERT(stat_id < t->count);
    t->perm_flat[stat_id] = 0.0;
    t->perm_add_pct[stat_id] = 0.0;
    t->perm_mul[stat_id] = 1.0;
    mu_mod_mark_dirty(t, stat_id);
}

MU_INLINE bool mu_buff_pool_init_static(mu_buff_pool* p,
                                        uint32_t cap,
                                        uint32_t* stat_id,
                                        uint8_t* op,
                                        double* value,
                                        double* remaining)
{
    MU_ASSERT(p != NULL && cap > 0u);
    p->stat_id = stat_id;
    p->op = op;
    p->value = value;
    p->remaining = remaining;
    p->count = 0u;
    p->cap = cap;
    p->owned = 0u;
    return true;
}

MU_INLINE bool mu_buff_pool_init(mu_buff_pool* p, uint32_t cap)
{
    MU_ASSERT(p != NULL && cap > 0u);
    p->stat_id = (uint32_t*)MU_MALLOC((size_t)cap * sizeof(uint32_t));
    p->op = (uint8_t*)MU_MALLOC((size_t)cap * sizeof(uint8_t));
    p->value = (double*)MU_MALLOC((size_t)cap * sizeof(double));
    p->remaining = (double*)MU_MALLOC((size_t)cap * sizeof(double));
    if (!p->stat_id || !p->op || !p->value || !p->remaining) {
        MU_FREE(p->stat_id);
        MU_FREE(p->op);
        MU_FREE(p->value);
        MU_FREE(p->remaining);
        return false;
    }
    p->count = 0u;
    p->cap = cap;
    p->owned = 1u;
    return true;
}

MU_INLINE void mu_buff_pool_destroy(mu_buff_pool* p)
{
    if (p->owned) {
        MU_FREE(p->stat_id);
        MU_FREE(p->op);
        MU_FREE(p->value);
        MU_FREE(p->remaining);
    }
    p->stat_id = NULL;
    p->op = NULL;
    p->value = NULL;
    p->remaining = NULL;
    p->count = 0u;
    p->cap = 0u;
    p->owned = 0u;
}

MU_INLINE bool mu_buff_push(mu_buff_pool* p,
                            mu_mod_table* t,
                            uint32_t stat_id,
                            mu_mod_op op,
                            double value,
                            double duration_s)
{
    MU_ASSERT(stat_id < t->count);
    if (p->count >= p->cap || duration_s <= 0.0)
        return false;
    uint32_t idx = p->count++;
    p->stat_id[idx] = stat_id;
    p->op[idx] = (uint8_t)op;
    p->value[idx] = value;
    p->remaining[idx] = duration_s;
    mu_mod_mark_dirty(t, stat_id);
    return true;
}

/* Advances active buffs by dt and swap-removes expired entries, dirtying affected stats. */
MU_INLINE uint32_t mu_buff_tick(mu_buff_pool* p, mu_mod_table* t, double dt)
{
    uint32_t expired = 0u;
    uint32_t i = 0u;
    while (i < p->count) {
        double rem = p->remaining[i] - dt;
        if (rem <= 0.0) {
            mu_mod_mark_dirty(t, p->stat_id[i]);
            uint32_t last = --p->count;
            if (i != last) {
                p->stat_id[i] = p->stat_id[last];
                p->op[i] = p->op[last];
                p->value[i] = p->value[last];
                p->remaining[i] = p->remaining[last];
            }
            ++expired;
        } else {
            p->remaining[i] = rem;
            ++i;
        }
    }
    return expired;
}

/* Recomputes only dirty stats from permanent totals + active buffs (zero drift on expiry). */
MU_INLINE void mu_mod_flush(mu_mod_table* MU_RESTRICT t, const mu_buff_pool* MU_RESTRICT p)
{
    uint32_t words = mu_mod_dirty_words(t->count);
    for (uint32_t w = 0u; w < words; ++w) {
        uint64_t bits = t->dirty_bits[w];
        if (!bits)
            continue;
        t->dirty_bits[w] = 0u;
        while (bits) {
            uint32_t bit = mu_trailing_zeroes_u64(bits);
            bits &= bits - 1u;
            uint32_t id = (w << 6u) + bit;
            if (id >= t->count)
                continue;
            double flat = t->perm_flat[id];
            double add_pct = t->perm_add_pct[id];
            double mul = t->perm_mul[id];
            if (p != NULL) {
                for (uint32_t bi = 0u; bi < p->count; ++bi) {
                    if (p->stat_id[bi] != id)
                        continue;
                    uint8_t op = p->op[bi];
                    double val = p->value[bi];
                    if (op == MU_MOD_FLAT)
                        flat += val;
                    else if (op == MU_MOD_ADD_PCT)
                        add_pct += val;
                    else
                        mul *= val;
                }
            }
            t->cached[id] = (t->base[id] + flat) * (1.0 + add_pct) * mul;
        }
    }
}

MU_INLINE double mu_mod_get(const mu_mod_table* t, uint32_t stat_id)
{
    MU_ASSERT(stat_id < t->count);
    return t->cached[stat_id];
}

MU_END_EXTERN_C

#endif /* MU_MOD_H */
