#pragma once
#ifndef MU_POPUP_H
#define MU_POPUP_H

/*
 * mu_popup.h — data-only SoA pool for floating numbers and fly-to-wallet tracks.
 *
 * WHY THIS EXISTS: Every idle/tycoon game spawns floating "+12.3K" labels and
 * coin/gem icons arcing toward HUD counters. Keeping positions, velocities,
 * bezier targets, and fixed-width labels in a dense swap-remove SoA pool lets
 * simulation stay backend-agnostic while mugfx/mui renders the active span.
 */

#include "mu_common.h"
#include "mu_easing.h"

MU_BEGIN_EXTERN_C

enum {
    MU_POPUP_TEXT_CAP = 24u
};

typedef enum mu_popup_kind {
    MU_POPUP_RISE          = 0u,
    MU_POPUP_FLY_TO_TARGET = 1u
} mu_popup_kind;

typedef struct mu_popups {
    float*        x;
    float*        y;
    float*        sx;
    float*        sy;
    float*        tx;        /* target x (fly mode) or apex/end control */
    float*        ty;        /* target y (fly mode) */
    float*        vx;        /* velocity x (rise mode) or bezier control offset x */
    float*        vy;        /* velocity y (rise mode) or bezier control offset y */
    float*        elapsed;
    float*        duration;
    float*        scale;
    uint32_t*     color;     /* packed 0xRRGGBBAA */
    uint64_t*     user_tag;
    uint8_t*      kind;
    uint8_t*      ease;      /* mu_ease_kind */
    char*         text_buf;  /* flat cap * MU_POPUP_TEXT_CAP bytes */

    uint32_t      count;
    uint32_t      cap;
    uint32_t      owned;
} mu_popups;

MU_INLINE bool mu_popups_init(mu_popups* p, uint32_t cap)
{
    MU_ASSERT(p != NULL && cap > 0u);
    p->x = (float*)MU_MALLOC((size_t)cap * sizeof(float));
    p->y = (float*)MU_MALLOC((size_t)cap * sizeof(float));
    p->sx = (float*)MU_MALLOC((size_t)cap * sizeof(float));
    p->sy = (float*)MU_MALLOC((size_t)cap * sizeof(float));
    p->tx = (float*)MU_MALLOC((size_t)cap * sizeof(float));
    p->ty = (float*)MU_MALLOC((size_t)cap * sizeof(float));
    p->vx = (float*)MU_MALLOC((size_t)cap * sizeof(float));
    p->vy = (float*)MU_MALLOC((size_t)cap * sizeof(float));
    p->elapsed = (float*)MU_MALLOC((size_t)cap * sizeof(float));
    p->duration = (float*)MU_MALLOC((size_t)cap * sizeof(float));
    p->scale = (float*)MU_MALLOC((size_t)cap * sizeof(float));
    p->color = (uint32_t*)MU_MALLOC((size_t)cap * sizeof(uint32_t));
    p->user_tag = (uint64_t*)MU_MALLOC((size_t)cap * sizeof(uint64_t));
    p->kind = (uint8_t*)MU_MALLOC((size_t)cap * sizeof(uint8_t));
    p->ease = (uint8_t*)MU_MALLOC((size_t)cap * sizeof(uint8_t));
    p->text_buf = (char*)MU_MALLOC((size_t)cap * (size_t)MU_POPUP_TEXT_CAP);

    if (!p->x || !p->y || !p->sx || !p->sy || !p->tx || !p->ty ||
        !p->vx || !p->vy || !p->elapsed || !p->duration || !p->scale ||
        !p->color || !p->user_tag || !p->kind || !p->ease || !p->text_buf) {
        MU_FREE(p->x);
        MU_FREE(p->y);
        MU_FREE(p->sx);
        MU_FREE(p->sy);
        MU_FREE(p->tx);
        MU_FREE(p->ty);
        MU_FREE(p->vx);
        MU_FREE(p->vy);
        MU_FREE(p->elapsed);
        MU_FREE(p->duration);
        MU_FREE(p->scale);
        MU_FREE(p->color);
        MU_FREE(p->user_tag);
        MU_FREE(p->kind);
        MU_FREE(p->ease);
        MU_FREE(p->text_buf);
        return false;
    }
    p->count = 0u;
    p->cap = cap;
    p->owned = 1u;
    return true;
}

MU_INLINE void mu_popups_destroy(mu_popups* p)
{
    if (p->owned) {
        MU_FREE(p->x);
        MU_FREE(p->y);
        MU_FREE(p->sx);
        MU_FREE(p->sy);
        MU_FREE(p->tx);
        MU_FREE(p->ty);
        MU_FREE(p->vx);
        MU_FREE(p->vy);
        MU_FREE(p->elapsed);
        MU_FREE(p->duration);
        MU_FREE(p->scale);
        MU_FREE(p->color);
        MU_FREE(p->user_tag);
        MU_FREE(p->kind);
        MU_FREE(p->ease);
        MU_FREE(p->text_buf);
    }
    p->count = 0u;
    p->cap = 0u;
    p->owned = 0u;
}

MU_INLINE const char* mu_popups_text(const mu_popups* p, uint32_t idx)
{
    MU_ASSERT(idx < p->count);
    return p->text_buf + (size_t)idx * (size_t)MU_POPUP_TEXT_CAP;
}

MU_INLINE void mu_popups__set_text(mu_popups* p, uint32_t idx, const char* text)
{
    char* dst = p->text_buf + (size_t)idx * (size_t)MU_POPUP_TEXT_CAP;
    if (text == NULL) {
        dst[0] = '\0';
        return;
    }
    uint32_t k = 0u;
    while (k + 1u < MU_POPUP_TEXT_CAP && text[k] != '\0') {
        dst[k] = text[k];
        ++k;
    }
    dst[k] = '\0';
}

MU_INLINE bool mu_popups_spawn_rise(mu_popups* p,
                                    float x,
                                    float y,
                                    float vx,
                                    float vy,
                                    float duration_s,
                                    float scale,
                                    uint32_t color,
                                    mu_ease_kind ease,
                                    uint64_t user_tag,
                                    const char* text)
{
    if (p->count >= p->cap || duration_s <= 0.0f)
        return false;
    uint32_t idx = p->count++;
    p->x[idx] = x;
    p->y[idx] = y;
    p->sx[idx] = x;
    p->sy[idx] = y;
    p->tx[idx] = x + vx * duration_s;
    p->ty[idx] = y + vy * duration_s;
    p->vx[idx] = vx;
    p->vy[idx] = vy;
    p->elapsed[idx] = 0.0f;
    p->duration[idx] = duration_s;
    p->scale[idx] = scale;
    p->color[idx] = color;
    p->user_tag[idx] = user_tag;
    p->kind[idx] = (uint8_t)MU_POPUP_RISE;
    p->ease[idx] = (uint8_t)ease;
    mu_popups__set_text(p, idx, text);
    return true;
}

/* Spawns a quadratic bezier fly-to-HUD animation with control offset (ctrl_dx, ctrl_dy). */
MU_INLINE bool mu_popups_spawn_fly(mu_popups* p,
                                   float start_x,
                                   float start_y,
                                   float target_x,
                                   float target_y,
                                   float ctrl_dx,
                                   float ctrl_dy,
                                   float duration_s,
                                   float scale,
                                   uint32_t color,
                                   mu_ease_kind ease,
                                   uint64_t user_tag,
                                   const char* text)
{
    if (p->count >= p->cap || duration_s <= 0.0f)
        return false;
    uint32_t idx = p->count++;
    p->x[idx] = start_x;
    p->y[idx] = start_y;
    p->sx[idx] = start_x;
    p->sy[idx] = start_y;
    p->tx[idx] = target_x;
    p->ty[idx] = target_y;
    p->vx[idx] = (start_x + target_x) * 0.5f + ctrl_dx;
    p->vy[idx] = (start_y + target_y) * 0.5f + ctrl_dy;
    p->elapsed[idx] = 0.0f;
    p->duration[idx] = duration_s;
    p->scale[idx] = scale;
    p->color[idx] = color;
    p->user_tag[idx] = user_tag;
    p->kind[idx] = (uint8_t)MU_POPUP_FLY_TO_TARGET;
    p->ease[idx] = (uint8_t)ease;
    mu_popups__set_text(p, idx, text);
    return true;
}

/* Advances active popups, swap-removing expired ones; returns count expired this tick. */
MU_INLINE uint32_t mu_popups_tick(mu_popups* p, float dt)
{
    uint32_t expired = 0u;
    uint32_t i = 0u;
    while (i < p->count) {
        float el = p->elapsed[i] + dt;
        float dur = p->duration[i];
        if (el >= dur) {
            uint32_t last = --p->count;
            if (i != last) {
                p->x[i] = p->x[last];
                p->y[i] = p->y[last];
                p->sx[i] = p->sx[last];
                p->sy[i] = p->sy[last];
                p->tx[i] = p->tx[last];
                p->ty[i] = p->ty[last];
                p->vx[i] = p->vx[last];
                p->vy[i] = p->vy[last];
                p->elapsed[i] = p->elapsed[last];
                p->duration[i] = p->duration[last];
                p->scale[i] = p->scale[last];
                p->color[i] = p->color[last];
                p->user_tag[i] = p->user_tag[last];
                p->kind[i] = p->kind[last];
                p->ease[i] = p->ease[last];
                MU_MEMCPY(p->text_buf + (size_t)i * (size_t)MU_POPUP_TEXT_CAP,
                          p->text_buf + (size_t)last * (size_t)MU_POPUP_TEXT_CAP,
                          (size_t)MU_POPUP_TEXT_CAP);
            }
            ++expired;
            continue;
        }

        p->elapsed[i] = el;
        float u = mu_ease_get((mu_ease_kind)p->ease[i])(el / dur);
        if (p->kind[i] == (uint8_t)MU_POPUP_RISE) {
            p->x[i] = p->sx[i] + (p->tx[i] - p->sx[i]) * u;
            p->y[i] = p->sy[i] + (p->ty[i] - p->sy[i]) * u;
        } else {
            float inv = 1.0f - u;
            float w0 = inv * inv;
            float w1 = 2.0f * inv * u;
            float w2 = u * u;
            p->x[i] = w0 * p->sx[i] + w1 * p->vx[i] + w2 * p->tx[i];
            p->y[i] = w0 * p->sy[i] + w1 * p->vy[i] + w2 * p->ty[i];
        }
        ++i;
    }
    return expired;
}

MU_INLINE float mu_popups_alpha(const mu_popups* p, uint32_t idx)
{
    MU_ASSERT(idx < p->count);
    float t = p->elapsed[idx] / p->duration[idx];
    if (t <= 0.0f)
        return 1.0f;
    if (t >= 1.0f)
        return 0.0f;
    return 1.0f - t;
}

MU_END_EXTERN_C

#endif /* MU_POPUP_H */
