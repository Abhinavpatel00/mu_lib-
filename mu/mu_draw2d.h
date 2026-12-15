#pragma once
#ifndef MU_DRAW2D_H
#define MU_DRAW2D_H

/*
 * mu_draw2d.h — split-stream (IDVS-friendly) 2D cartoon vector geometry batcher.
 *
 * WHY THIS EXISTS: 2D/2.5D games on vk_mobile (and desktop Vulkan) frequently
 * draw crisp rounded rectangles, outlined circles, ellipses, capsules, and
 * progress rings without external sprite sheets. Splitting position (8B) and
 * attributes (12B) into separate streams matches vk_mobile's two-stream IDVS
 * binding (stream 0 = positions, stream 1 = uv + RGBA8) and outputs 16-bit
 * triangle indices.
 */

#include "mu_common.h"

#include <math.h>

MU_BEGIN_EXTERN_C

#ifndef MU_DRAW2D_PI
#define MU_DRAW2D_PI 3.14159265358979323846f
#endif

typedef struct mu_pos2d {
    float x;
    float y;
} mu_pos2d;

typedef struct mu_attr2d {
    float    u;
    float    v;
    uint32_t rgba; /* little-endian R8G8B8A8_UNORM */
} mu_attr2d;

MU_STATIC_ASSERT(sizeof(mu_pos2d) == 8, "mu_pos2d must be 8 bytes");
MU_STATIC_ASSERT(sizeof(mu_attr2d) == 12, "mu_attr2d must be 12 bytes");

typedef struct mu_draw2d {
    mu_pos2d*  pos;
    mu_attr2d* attr;
    uint16_t*  idx;
    uint32_t   vtx_count;
    uint32_t   vtx_cap;
    uint32_t   idx_count;
    uint32_t   idx_cap;
    uint32_t   owned;
} mu_draw2d;

MU_INLINE uint32_t mu_rgba8(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    return (uint32_t)r | ((uint32_t)g << 8u) | ((uint32_t)b << 16u) | ((uint32_t)a << 24u);
}

MU_INLINE bool mu_draw2d_init_static(mu_draw2d* d,
                                     mu_pos2d* pos_buf,
                                     mu_attr2d* attr_buf,
                                     uint32_t vtx_cap,
                                     uint16_t* idx_buf,
                                     uint32_t idx_cap)
{
    MU_ASSERT(d != NULL && vtx_cap > 0u && vtx_cap <= 65535u && idx_cap > 0u);
    d->pos = pos_buf;
    d->attr = attr_buf;
    d->idx = idx_buf;
    d->vtx_count = 0u;
    d->vtx_cap = vtx_cap;
    d->idx_count = 0u;
    d->idx_cap = idx_cap;
    d->owned = 0u;
    return true;
}

MU_INLINE bool mu_draw2d_init(mu_draw2d* d, uint32_t vtx_cap, uint32_t idx_cap)
{
    MU_ASSERT(d != NULL && vtx_cap > 0u && vtx_cap <= 65535u && idx_cap > 0u);
    d->pos = (mu_pos2d*)MU_MALLOC((size_t)vtx_cap * sizeof(mu_pos2d));
    d->attr = (mu_attr2d*)MU_MALLOC((size_t)vtx_cap * sizeof(mu_attr2d));
    d->idx = (uint16_t*)MU_MALLOC((size_t)idx_cap * sizeof(uint16_t));
    if (!d->pos || !d->attr || !d->idx) {
        MU_FREE(d->pos);
        MU_FREE(d->attr);
        MU_FREE(d->idx);
        return false;
    }
    d->vtx_count = 0u;
    d->vtx_cap = vtx_cap;
    d->idx_count = 0u;
    d->idx_cap = idx_cap;
    d->owned = 1u;
    return true;
}

MU_INLINE void mu_draw2d_destroy(mu_draw2d* d)
{
    if (d->owned) {
        MU_FREE(d->pos);
        MU_FREE(d->attr);
        MU_FREE(d->idx);
    }
    d->pos = NULL;
    d->attr = NULL;
    d->idx = NULL;
    d->vtx_count = 0u;
    d->vtx_cap = 0u;
    d->idx_count = 0u;
    d->idx_cap = 0u;
    d->owned = 0u;
}

MU_INLINE void mu_draw2d_reset(mu_draw2d* d)
{
    d->vtx_count = 0u;
    d->idx_count = 0u;
}

MU_INLINE bool mu_draw2d__reserve(mu_draw2d* d, uint32_t nv, uint32_t ni)
{
    return (d->vtx_count + nv <= d->vtx_cap) && (d->idx_count + ni <= d->idx_cap);
}

MU_INLINE void mu_draw2d__push_vtx(mu_draw2d* d, float x, float y, float u, float v, uint32_t rgba)
{
    uint32_t i = d->vtx_count++;
    d->pos[i].x = x;
    d->pos[i].y = y;
    d->attr[i].u = u;
    d->attr[i].v = v;
    d->attr[i].rgba = rgba;
}

MU_INLINE void mu_draw2d_tri(mu_draw2d* d,
                             float x0, float y0,
                             float x1, float y1,
                             float x2, float y2,
                             uint32_t rgba)
{
    if (!mu_draw2d__reserve(d, 3u, 3u))
        return;
    uint16_t base = (uint16_t)d->vtx_count;
    mu_draw2d__push_vtx(d, x0, y0, 0.0f, 0.0f, rgba);
    mu_draw2d__push_vtx(d, x1, y1, 1.0f, 0.0f, rgba);
    mu_draw2d__push_vtx(d, x2, y2, 0.0f, 1.0f, rgba);
    d->idx[d->idx_count++] = base;
    d->idx[d->idx_count++] = (uint16_t)(base + 1u);
    d->idx[d->idx_count++] = (uint16_t)(base + 2u);
}

MU_INLINE void mu_draw2d_rect(mu_draw2d* d, float x, float y, float w, float h, uint32_t rgba)
{
    if (w <= 0.0f || h <= 0.0f || !mu_draw2d__reserve(d, 4u, 6u))
        return;
    uint16_t base = (uint16_t)d->vtx_count;
    mu_draw2d__push_vtx(d, x,     y,     0.0f, 0.0f, rgba);
    mu_draw2d__push_vtx(d, x + w, y,     0.0f, 0.0f, rgba);
    mu_draw2d__push_vtx(d, x + w, y + h, 0.0f, 0.0f, rgba);
    mu_draw2d__push_vtx(d, x,     y + h, 0.0f, 0.0f, rgba);
    d->idx[d->idx_count++] = base;
    d->idx[d->idx_count++] = (uint16_t)(base + 1u);
    d->idx[d->idx_count++] = (uint16_t)(base + 2u);
    d->idx[d->idx_count++] = base;
    d->idx[d->idx_count++] = (uint16_t)(base + 2u);
    d->idx[d->idx_count++] = (uint16_t)(base + 3u);
}

MU_INLINE void mu_draw2d_sprite(mu_draw2d* d,
                                float x, float y, float w, float h,
                                float u0, float v0, float u1, float v1,
                                uint32_t rgba)
{
    if (w <= 0.0f || h <= 0.0f || !mu_draw2d__reserve(d, 4u, 6u))
        return;
    uint16_t base = (uint16_t)d->vtx_count;
    mu_draw2d__push_vtx(d, x,     y,     u0, v0, rgba);
    mu_draw2d__push_vtx(d, x + w, y,     u1, v0, rgba);
    mu_draw2d__push_vtx(d, x + w, y + h, u1, v1, rgba);
    mu_draw2d__push_vtx(d, x,     y + h, u0, v1, rgba);
    d->idx[d->idx_count++] = base;
    d->idx[d->idx_count++] = (uint16_t)(base + 1u);
    d->idx[d->idx_count++] = (uint16_t)(base + 2u);
    d->idx[d->idx_count++] = base;
    d->idx[d->idx_count++] = (uint16_t)(base + 2u);
    d->idx[d->idx_count++] = (uint16_t)(base + 3u);
}

MU_INLINE void mu_draw2d_ellipse(mu_draw2d* d,
                                 float cx, float cy,
                                 float rx, float ry,
                                 uint32_t segments,
                                 uint32_t rgba)
{
    if (rx <= 0.0f || ry <= 0.0f || segments < 3u)
        return;
    if (!mu_draw2d__reserve(d, segments + 1u, segments * 3u))
        return;
    uint16_t center = (uint16_t)d->vtx_count;
    mu_draw2d__push_vtx(d, cx, cy, 0.5f, 0.5f, rgba);
    float step = (2.0f * MU_DRAW2D_PI) / (float)segments;
    for (uint32_t i = 0u; i < segments; ++i) {
        float a = (float)i * step;
        float ca = cosf(a);
        float sa = sinf(a);
        mu_draw2d__push_vtx(d, cx + ca * rx, cy + sa * ry, 0.5f + 0.5f * ca, 0.5f + 0.5f * sa, rgba);
    }
    for (uint32_t i = 0u; i < segments; ++i) {
        uint16_t cur = (uint16_t)(center + 1u + i);
        uint16_t nxt = (uint16_t)(center + 1u + ((i + 1u) % segments));
        d->idx[d->idx_count++] = center;
        d->idx[d->idx_count++] = cur;
        d->idx[d->idx_count++] = nxt;
    }
}

MU_INLINE void mu_draw2d_outlined_ellipse(mu_draw2d* d,
                                          float cx, float cy,
                                          float rx, float ry,
                                          float border_px,
                                          uint32_t segments,
                                          uint32_t fill_rgba,
                                          uint32_t border_rgba)
{
    if (border_px > 0.0f)
        mu_draw2d_ellipse(d, cx, cy, rx + border_px, ry + border_px, segments, border_rgba);
    mu_draw2d_ellipse(d, cx, cy, rx, ry, segments, fill_rgba);
}

MU_INLINE void mu_draw2d_round_rect(mu_draw2d* d,
                                    float x, float y,
                                    float w, float h,
                                    float radius,
                                    uint32_t corner_segs,
                                    uint32_t rgba)
{
    if (w <= 0.0f || h <= 0.0f)
        return;
    float max_r = 0.5f * (w < h ? w : h);
    if (radius <= 0.0f || corner_segs == 0u) {
        mu_draw2d_rect(d, x, y, w, h, rgba);
        return;
    }
    float r = (radius > max_r) ? max_r : radius;
    uint32_t perim = (corner_segs + 1u) * 4u;
    if (!mu_draw2d__reserve(d, perim + 1u, perim * 3u))
        return;

    uint16_t center = (uint16_t)d->vtx_count;
    mu_draw2d__push_vtx(d, x + w * 0.5f, y + h * 0.5f, 0.5f, 0.5f, rgba);

    /* Screen-space continuous sweep: top-right (-pi/2..0), bottom-right (0..pi/2),
     * bottom-left (pi/2..pi), top-left (pi..3pi/2). */
    float cxs[4] = { x + w - r, x + w - r, x + r,     x + r };
    float cys[4] = { y + r,     y + h - r, y + h - r, y + r };
    float a0s[4] = { -0.5f * MU_DRAW2D_PI, 0.0f, 0.5f * MU_DRAW2D_PI, MU_DRAW2D_PI };

    float step = (0.5f * MU_DRAW2D_PI) / (float)corner_segs;
    for (uint32_t c = 0u; c < 4u; ++c) {
        for (uint32_t s = 0u; s <= corner_segs; ++s) {
            float a = a0s[c] + (float)s * step;
            float px = cxs[c] + cosf(a) * r;
            float py = cys[c] + sinf(a) * r;
            mu_draw2d__push_vtx(d, px, py, (px - x) / w, (py - y) / h, rgba);
        }
    }

    for (uint32_t i = 0u; i < perim; ++i) {
        uint16_t cur = (uint16_t)(center + 1u + i);
        uint16_t nxt = (uint16_t)(center + 1u + ((i + 1u) % perim));
        d->idx[d->idx_count++] = center;
        d->idx[d->idx_count++] = cur;
        d->idx[d->idx_count++] = nxt;
    }
}

MU_INLINE void mu_draw2d_outlined_round_rect(mu_draw2d* d,
                                             float x, float y,
                                             float w, float h,
                                             float radius,
                                             float border_px,
                                             uint32_t corner_segs,
                                             uint32_t fill_rgba,
                                             uint32_t border_rgba)
{
    if (border_px > 0.0f) {
        mu_draw2d_round_rect(d,
                             x - border_px, y - border_px,
                             w + border_px * 2.0f, h + border_px * 2.0f,
                             radius + border_px, corner_segs, border_rgba);
    }
    mu_draw2d_round_rect(d, x, y, w, h, radius, corner_segs, fill_rgba);
}

MU_INLINE void mu_draw2d_capsule(mu_draw2d* d,
                                 float x0, float y0,
                                 float x1, float y1,
                                 float radius,
                                 uint32_t cap_segs,
                                 uint32_t rgba)
{
    float dx = x1 - x0;
    float dy = y1 - y0;
    float len = sqrtf(dx * dx + dy * dy);
    if (len < 1e-5f) {
        mu_draw2d_ellipse(d, x0, y0, radius, radius, cap_segs * 2u, rgba);
        return;
    }
    float nx = -dy / len * radius;
    float ny =  dx / len * radius;
    if (mu_draw2d__reserve(d, 4u, 6u)) {
        uint16_t b = (uint16_t)d->vtx_count;
        mu_draw2d__push_vtx(d, x0 + nx, y0 + ny, 0.0f, 0.0f, rgba);
        mu_draw2d__push_vtx(d, x1 + nx, y1 + ny, 1.0f, 0.0f, rgba);
        mu_draw2d__push_vtx(d, x1 - nx, y1 - ny, 1.0f, 1.0f, rgba);
        mu_draw2d__push_vtx(d, x0 - nx, y0 - ny, 0.0f, 1.0f, rgba);
        d->idx[d->idx_count++] = b;
        d->idx[d->idx_count++] = (uint16_t)(b + 1u);
        d->idx[d->idx_count++] = (uint16_t)(b + 2u);
        d->idx[d->idx_count++] = b;
        d->idx[d->idx_count++] = (uint16_t)(b + 2u);
        d->idx[d->idx_count++] = (uint16_t)(b + 3u);
    }
    uint32_t es = (cap_segs < 4u) ? 8u : cap_segs * 2u;
    mu_draw2d_ellipse(d, x0, y0, radius, radius, es, rgba);
    mu_draw2d_ellipse(d, x1, y1, radius, radius, es, rgba);
}

MU_INLINE void mu_draw2d_ring_arc(mu_draw2d* d,
                                  float cx, float cy,
                                  float r_inner, float r_outer,
                                  float a0, float a1,
                                  uint32_t segments,
                                  uint32_t rgba)
{
    if (segments == 0u || r_outer <= r_inner || fabsf(a1 - a0) < 1e-5f)
        return;
    uint32_t nv = (segments + 1u) * 2u;
    uint32_t ni = segments * 6u;
    if (!mu_draw2d__reserve(d, nv, ni))
        return;

    uint16_t base = (uint16_t)d->vtx_count;
    float step = (a1 - a0) / (float)segments;
    for (uint32_t i = 0u; i <= segments; ++i) {
        float a = a0 + (float)i * step;
        float ca = cosf(a);
        float sa = sinf(a);
        float u = (float)i / (float)segments;
        mu_draw2d__push_vtx(d, cx + ca * r_inner, cy + sa * r_inner, u, 0.0f, rgba);
        mu_draw2d__push_vtx(d, cx + ca * r_outer, cy + sa * r_outer, u, 1.0f, rgba);
    }
    for (uint32_t i = 0u; i < segments; ++i) {
        uint16_t i0 = (uint16_t)(base + i * 2u);
        uint16_t o0 = (uint16_t)(i0 + 1u);
        uint16_t i1 = (uint16_t)(i0 + 2u);
        uint16_t o1 = (uint16_t)(i0 + 3u);
        d->idx[d->idx_count++] = i0;
        d->idx[d->idx_count++] = o0;
        d->idx[d->idx_count++] = o1;
        d->idx[d->idx_count++] = i0;
        d->idx[d->idx_count++] = o1;
        d->idx[d->idx_count++] = i1;
    }
}

MU_END_EXTERN_C

#endif /* MU_DRAW2D_H */
