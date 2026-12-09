#pragma once

/*
 * mu_atlas.h — hot/cold 2D sprite atlas & bitmap font table.
 *
 * Designed for mugfx/mu_lib 2D games:
 *   - Hot render metrics (mu_sprite_rect: 32 B aligned) are kept contiguous and
 *     separated from cold name bytes and hash indices.
 *   - Zero hidden heap allocations, zero sscanf, works on non-NUL text spans.
 *   - Init-time batch handle resolution (mu_atlas_resolve) converts string names
 *     to uint16_t IDs once at load time so hot loops pay 1 array index and 0
 *     string comparisons. O(1) open-addressed hash lookup remains available via
 *     mu_atlas_find / mu_atlas_find_id for dynamic lookups.
 */

#include "mu_common.h"

#include <math.h>
#include <string.h>

MU_BEGIN_EXTERN_C

#ifndef MU_ATLAS_MAX_SPRITES
#  define MU_ATLAS_MAX_SPRITES 256u
#endif

#ifndef MU_ATLAS_HASH_CAP
#  define MU_ATLAS_HASH_CAP 512u
#endif

#ifndef MU_ATLAS_NAME_ARENA
#  define MU_ATLAS_NAME_ARENA 8192u
#endif

MU_STATIC_ASSERT((MU_ATLAS_HASH_CAP & (MU_ATLAS_HASH_CAP - 1u)) == 0u,
                 "MU_ATLAS_HASH_CAP must be a power of two");
MU_STATIC_ASSERT(MU_ATLAS_HASH_CAP >= MU_ATLAS_MAX_SPRITES * 2u,
                 "MU_ATLAS_HASH_CAP must be >= 2 * MU_ATLAS_MAX_SPRITES");

/* Hot render payload (32 B = two 128-bit SIMD loads). */
typedef struct MU_ALIGN(16) mu_sprite_rect {
    float u0, v0, u1, v1;
    float w, h, ax, ay;
} mu_sprite_rect;

MU_STATIC_ASSERT(sizeof(mu_sprite_rect) == 32u, "mu_sprite_rect must stay 32 bytes");

typedef struct mu_atlas {
    /* Hot: dense UV/size/anchor array indexed by sprite ID. */
    mu_sprite_rect rects[MU_ATLAS_MAX_SPRITES];
    uint32_t       count;
    uint32_t       tex_w;
    uint32_t       tex_h;

    /* Cold: name arena + pow2 open-addressed hash table (0 = empty, id + 1). */
    uint64_t       slot_hash[MU_ATLAS_HASH_CAP];
    uint16_t       slot_id[MU_ATLAS_HASH_CAP];
    uint32_t       name_off[MU_ATLAS_MAX_SPRITES];
    uint16_t       name_len[MU_ATLAS_MAX_SPRITES];
    uint32_t       arena_used;
    char           name_arena[MU_ATLAS_NAME_ARENA];
} mu_atlas;

typedef struct MU_ALIGN(16) mu_glyph {
    float u0, v0, u1, v1;
    float w, h, ox, oy;
    float adv;
    float pad_[3];
} mu_glyph;

MU_STATIC_ASSERT(sizeof(mu_glyph) == 48u, "mu_glyph must stay 48 bytes");

typedef struct mu_font {
    mu_glyph glyphs[128];
    uint64_t valid_bits[2]; /* 128-bit occupancy bitset for ASCII 0..127 */
    float    size;
    uint32_t tex_w;
    uint32_t tex_h;
} mu_font;

/* ---------------------------------------------------------------------------
 * Internal text scanner & FNV-1a / Murmur-finalized 64-bit string hash
 * --------------------------------------------------------------------------- */

MU_INLINE uint64_t mu_atlas__hash(const char *s, size_t len) {
    uint64_t h = UINT64_C(0xCBF29CE484222325);
    for (size_t i = 0; i < len; i++) {
        h ^= (uint8_t)s[i];
        h *= UINT64_C(0x100000001B3);
    }
    h ^= h >> 33;
    h *= UINT64_C(0xFF51AFD7ED558CCD);
    h ^= h >> 33;
    return h | 1ull; /* never zero (0 marks empty bucket) */
}

MU_INLINE const char *mu_atlas__skip_ws(const char *p, const char *end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

MU_INLINE bool mu_atlas__parse_tok(const char **p, const char *end, const char **out_s, size_t *out_len) {
    const char *s = mu_atlas__skip_ws(*p, end);
    if (s >= end) return false;
    const char *t = s;
    while (t < end && *t != ' ' && *t != '\t' && *t != '\r' && *t != '\n') t++;
    *out_s   = s;
    *out_len = (size_t)(t - s);
    *p       = t;
    return *out_len > 0u;
}

MU_INLINE bool mu_atlas__parse_u32(const char **p, const char *end, uint32_t *out) {
    const char *s = mu_atlas__skip_ws(*p, end);
    if (s >= end || *s < '0' || *s > '9') return false;
    uint32_t v = 0u;
    while (s < end && *s >= '0' && *s <= '9') {
        v = v * 10u + (uint32_t)(*s - '0');
        s++;
    }
    *out = v;
    *p   = s;
    return true;
}

MU_INLINE bool mu_atlas__parse_f32(const char **p, const char *end, float *out) {
    const char *s = mu_atlas__skip_ws(*p, end);
    if (s >= end) return false;

    bool neg = false;
    if (*s == '-')      { neg = true; s++; }
    else if (*s == '+') { s++; }

    if (s >= end || ((*s < '0' || *s > '9') && *s != '.')) return false;

    double val = 0.0;
    while (s < end && *s >= '0' && *s <= '9') {
        val = val * 10.0 + (double)(*s - '0');
        s++;
    }
    if (s < end && *s == '.') {
        s++;
        double scale = 0.1;
        while (s < end && *s >= '0' && *s <= '9') {
            val += (double)(*s - '0') * scale;
            scale *= 0.1;
            s++;
        }
    }
    if (s < end && (*s == 'e' || *s == 'E')) {
        s++;
        bool eneg = false;
        if (s < end && *s == '-')      { eneg = true; s++; }
        else if (s < end && *s == '+') { s++; }
        int exp = 0;
        while (s < end && *s >= '0' && *s <= '9') {
            exp = exp * 10 + (int)(*s - '0');
            s++;
        }
        if (exp != 0) {
            double mul = 1.0;
            for (int k = 0; k < exp; k++) mul *= 10.0;
            val = eneg ? (val / mul) : (val * mul);
        }
    }

    *out = (float)(neg ? -val : val);
    *p   = s;
    return true;
}

/* ---------------------------------------------------------------------------
 * Atlas API: parse, hash lookup, and batch startup handle resolution
 * --------------------------------------------------------------------------- */

MU_INLINE bool mu_atlas_parse(mu_atlas * MU_RESTRICT a, const void *data, size_t len) {
    memset(a, 0, sizeof *a);
    if (MU_UNLIKELY(!data || len == 0u)) return false;

    const char *p   = (const char *)data;
    const char *end = p + len;
    uint32_t    cnt = 0u;

    if (!mu_atlas__parse_u32(&p, end, &a->tex_w)) return false;
    if (!mu_atlas__parse_u32(&p, end, &a->tex_h)) return false;
    if (!mu_atlas__parse_u32(&p, end, &cnt))      return false;

    const uint32_t mask = MU_ATLAS_HASH_CAP - 1u;
    for (uint32_t i = 0u; i < cnt && a->count < MU_ATLAS_MAX_SPRITES; i++) {
        const char *ns = NULL;
        size_t      nl = 0u;
        mu_sprite_rect r;
        if (!mu_atlas__parse_tok(&p, end, &ns, &nl)) break;
        if (!mu_atlas__parse_f32(&p, end, &r.u0) || !mu_atlas__parse_f32(&p, end, &r.v0) ||
            !mu_atlas__parse_f32(&p, end, &r.u1) || !mu_atlas__parse_f32(&p, end, &r.v1) ||
            !mu_atlas__parse_f32(&p, end, &r.w)  || !mu_atlas__parse_f32(&p, end, &r.h)  ||
            !mu_atlas__parse_f32(&p, end, &r.ax) || !mu_atlas__parse_f32(&p, end, &r.ay)) {
            break;
        }

        uint32_t idx = a->count++;
        a->rects[idx] = r;

        if (nl < (size_t)UINT16_MAX && (size_t)a->arena_used + nl <= MU_ATLAS_NAME_ARENA) {
            uint32_t off = a->arena_used;
            memcpy(a->name_arena + off, ns, nl);
            a->name_off[idx] = off;
            a->name_len[idx] = (uint16_t)nl;
            a->arena_used   += (uint32_t)nl;

            uint64_t h    = mu_atlas__hash(ns, nl);
            uint32_t slot = (uint32_t)h & mask;
            while (a->slot_id[slot] != 0u) {
                slot = (slot + 1u) & mask;
            }
            a->slot_hash[slot] = h;
            a->slot_id[slot]   = (uint16_t)(idx + 1u);
        }
    }
    return a->count > 0u;
}

MU_INLINE bool mu_atlas_try_find_id_n(const mu_atlas *a, const char *name, size_t len, uint16_t *out_id) {
    if (MU_UNLIKELY(!a || !name || a->count == 0u)) return false;
    const uint32_t mask = MU_ATLAS_HASH_CAP - 1u;
    uint64_t       h    = mu_atlas__hash(name, len);
    uint32_t       slot = (uint32_t)h & mask;

    while (a->slot_id[slot] != 0u) {
        if (a->slot_hash[slot] == h) {
            uint16_t idx = (uint16_t)(a->slot_id[slot] - 1u);
            if ((size_t)a->name_len[idx] == len &&
                memcmp(a->name_arena + a->name_off[idx], name, len) == 0) {
                *out_id = idx;
                return true;
            }
        }
        slot = (slot + 1u) & mask;
    }
    return false;
}

MU_INLINE uint16_t mu_atlas_find_id(const mu_atlas *a, const char *name) {
    uint16_t id = 0u;
    if (MU_LIKELY(name != NULL)) {
        (void)mu_atlas_try_find_id_n(a, name, strlen(name), &id);
    }
    return id;
}

MU_INLINE const mu_sprite_rect *mu_atlas_rect(const mu_atlas *a, uint16_t id) {
    return &a->rects[MU_LIKELY(id < a->count) ? id : 0u];
}

MU_INLINE const mu_sprite_rect *mu_atlas_find(const mu_atlas *a, const char *name) {
    return mu_atlas_rect(a, mu_atlas_find_id(a, name));
}

MU_INLINE bool mu_atlas_resolve(const mu_atlas *a, const char *const *names,
                                uint16_t * MU_RESTRICT out_ids, uint32_t n) {
    bool all_ok = true;
    for (uint32_t i = 0u; i < n; i++) {
        uint16_t id = 0u;
        bool     ok = names[i] && mu_atlas_try_find_id_n(a, names[i], strlen(names[i]), &id);
        out_ids[i]  = ok ? id : 0u;
        if (MU_UNLIKELY(!ok)) all_ok = false;
    }
    return all_ok;
}

/* ---------------------------------------------------------------------------
 * Bitmap Font API: zero-sscanf parse & fast ASCII bitset glyph query
 * --------------------------------------------------------------------------- */

MU_INLINE bool mu_font_parse(mu_font * MU_RESTRICT f, const void *data, size_t len) {
    memset(f, 0, sizeof *f);
    if (MU_UNLIKELY(!data || len == 0u)) return false;

    const char *p   = (const char *)data;
    const char *end = p + len;
    uint32_t    cnt = 0u;

    if (!mu_atlas__parse_u32(&p, end, &f->tex_w)) return false;
    if (!mu_atlas__parse_u32(&p, end, &f->tex_h)) return false;
    if (!mu_atlas__parse_f32(&p, end, &f->size))  return false;
    if (!mu_atlas__parse_u32(&p, end, &cnt))      return false;

    for (uint32_t i = 0u; i < cnt; i++) {
        uint32_t code = 0u;
        mu_glyph g;
        memset(&g, 0, sizeof g);
        if (!mu_atlas__parse_u32(&p, end, &code)) break;
        if (!mu_atlas__parse_f32(&p, end, &g.u0) || !mu_atlas__parse_f32(&p, end, &g.v0) ||
            !mu_atlas__parse_f32(&p, end, &g.u1) || !mu_atlas__parse_f32(&p, end, &g.v1) ||
            !mu_atlas__parse_f32(&p, end, &g.w)  || !mu_atlas__parse_f32(&p, end, &g.h)  ||
            !mu_atlas__parse_f32(&p, end, &g.ox) || !mu_atlas__parse_f32(&p, end, &g.oy) ||
            !mu_atlas__parse_f32(&p, end, &g.adv)) {
            break;
        }
        if (code < 128u) {
            f->glyphs[code] = g;
            f->valid_bits[code >> 6u] |= UINT64_C(1) << (code & 63u);
        }
    }
    return f->size > 0.0f;
}

MU_INLINE bool mu_font_has_glyph(const mu_font *f, uint32_t code) {
    return code < 128u && ((f->valid_bits[code >> 6u] >> (code & 63u)) & 1ull) != 0ull;
}

MU_END_EXTERN_C
