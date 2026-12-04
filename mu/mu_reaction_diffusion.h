#pragma once

/*
===============================================================================

mu_reaction_diffusion.h — Gray-Scott reaction-diffusion (Turing patterns).

Texturing & Modeling: A Procedural Approach — reaction-diffusion chapter.

Two chemicals U and V diffuse across a 2D grid and react:

    du/dt = Du * lap(U) - U * V^2 + F * (1 - U)
    dv/dt = Dv * lap(V) + U * V^2 - (F + k) * V

- 5-point stencil Laplacian with wrap-around (toroidal) boundaries.
- Explicit Euler integration; `dt` is the caller's time step.
- `seed()` fills U with ~1 and V with ~0, then injects a V-rich square spot
  at the center so patterns emerge from a small perturbation.
- `step()` advances one `dt`. `run()` advances `n` steps.
- get_u/get_v read a cell.

All flat arrays; no per-cell allocation after init.

===============================================================================
*/

#include "mu_common.h"

#include <stdlib.h>
#include <string.h>

MU_BEGIN_EXTERN_C

typedef struct mu_rd_grid
{
    float* u;                 /* [width * height] concentration of U    */
    float* v;                 /* [width * height] concentration of V    */
    float* u_next;            /* preallocated ping-pong buffer for U    */
    float* v_next;            /* preallocated ping-pong buffer for V    */
    uint32_t width;
    uint32_t height;

    float Du;                 /* diffusion rate of U                    */
    float Dv;                 /* diffusion rate of V                    */
    float F;                  /* feed rate                              */
    float k;                  /* kill rate                              */
    float dt;                 /* time step                              */
} mu_rd_grid;

/* ---------- lifecycle ---------- */

MU_INLINE bool mu_rd_init(mu_rd_grid* g, uint32_t width, uint32_t height)
{
    MU_ASSERT(g != NULL);
    MU_ASSERT(width > 0u && height > 0u);

    uint64_t ncells64 = (uint64_t)width * (uint64_t)height;
    if(ncells64 == 0u || ncells64 > (uint64_t)(SIZE_MAX / sizeof(float)))
    {
        memset(g, 0, sizeof(*g));
        return false;
    }
    size_t ncells = (size_t)ncells64;
    g->u = (float*)MU_CALLOC(ncells, sizeof(float));
    g->v = (float*)MU_CALLOC(ncells, sizeof(float));
    g->u_next = (float*)MU_MALLOC(sizeof(float) * ncells);
    g->v_next = (float*)MU_MALLOC(sizeof(float) * ncells);
    if(!g->u || !g->v || !g->u_next || !g->v_next)
    {
        MU_FREE(g->u);
        MU_FREE(g->v);
        MU_FREE(g->u_next);
        MU_FREE(g->v_next);
        g->u = g->v = g->u_next = g->v_next = NULL;
        g->width = g->height = 0u;
        return false;
    }

    g->width = width;
    g->height = height;
    g->Du = 0.16f;
    g->Dv = 0.08f;
    g->F = 0.060f;
    g->k = 0.062f;
    g->dt = 1.0f;
    return true;
}

MU_INLINE void mu_rd_destroy(mu_rd_grid* g)
{
    if(g == NULL)
        return;
    MU_FREE(g->u);
    MU_FREE(g->v);
    MU_FREE(g->u_next);
    MU_FREE(g->v_next);
    g->u = g->v = g->u_next = g->v_next = NULL;
    g->width = g->height = 0u;
}

MU_INLINE uint32_t mu_rd_width(const mu_rd_grid* g)  { return g->width; }
MU_INLINE uint32_t mu_rd_height(const mu_rd_grid* g) { return g->height; }

MU_INLINE void mu_rd_set_params(mu_rd_grid* g, float Du, float Dv,
                                float F, float k, float dt)
{
    MU_ASSERT(g != NULL);
    g->Du = Du;
    g->Dv = Dv;
    g->F = F;
    g->k = k;
    g->dt = dt;
}

MU_INLINE float mu_rd_get_u(const mu_rd_grid* g, uint32_t x, uint32_t y)
{
    MU_ASSERT(g != NULL);
    MU_ASSERT(x < g->width && y < g->height);
    return g->u[(size_t)y * (size_t)g->width + (size_t)x];
}

MU_INLINE float mu_rd_get_v(const mu_rd_grid* g, uint32_t x, uint32_t y)
{
    MU_ASSERT(g != NULL);
    MU_ASSERT(x < g->width && y < g->height);
    return g->v[(size_t)y * (size_t)g->width + (size_t)x];
}

MU_INLINE void mu_rd_set_cell(mu_rd_grid* g, uint32_t x, uint32_t y,
                              float u, float v)
{
    MU_ASSERT(g != NULL);
    MU_ASSERT(x < g->width && y < g->height);
    size_t i = (size_t)y * (size_t)g->width + (size_t)x;
    g->u[i] = u;
    g->v[i] = v;
}

/* ---------- seeding ---------- */

/* Seed: U = 1, V = 0 everywhere, then a V-rich square spot at the center.
 * This is the classic Gray-Scott start that grows spots/stripes/mazes
 * depending on F and k. */
MU_INLINE void mu_rd_seed(mu_rd_grid* g)
{
    MU_ASSERT(g != NULL);
    size_t ncells = (size_t)g->width * (size_t)g->height;
    for(size_t i = 0; i < ncells; ++i)
    {
        g->u[i] = 1.0f;
        g->v[i] = 0.0f;
    }

    uint32_t cx = g->width / 2u;
    uint32_t cy = g->height / 2u;
    uint32_t r = g->width / 10u;
    if(r < 1u)
        r = 1u;
    uint32_t x0 = cx > r ? cx - r : 0u;
    uint32_t y0 = cy > r ? cy - r : 0u;
    uint32_t x1 = cx + r < g->width ? cx + r : g->width - 1u;
    uint32_t y1 = cy + r < g->height ? cy + r : g->height - 1u;

    for(uint32_t y = y0; y <= y1; ++y)
    {
        size_t row = (size_t)y * (size_t)g->width;
        for(uint32_t x = x0; x <= x1; ++x)
        {
            size_t i = row + (size_t)x;
            g->u[i] = 0.5f;
            g->v[i] = 0.25f;
        }
    }
}

/* ---------- stepping ---------- */

/* Toroidal index helpers. */
MU_INLINE int32_t mu_rd_wrap_i(int32_t v, int32_t n)
{
    v %= (int32_t)n;
    return v < 0 ? v + (int32_t)n : v;
}

/* Advance one explicit-Euler step of size g->dt (zero per-step allocation). */
MU_INLINE void mu_rd_step(mu_rd_grid* g)
{
    MU_ASSERT(g != NULL);
    uint32_t w = g->width, h = g->height;
    if(w == 0u || h == 0u || !g->u || !g->v || !g->u_next || !g->v_next)
        return;

    float* MU_RESTRICT u_cur = g->u;
    float* MU_RESTRICT v_cur = g->v;
    float* MU_RESTRICT un = g->u_next;
    float* MU_RESTRICT vn = g->v_next;

    float dt = g->dt;
    float Du = g->Du * dt;
    float Dv = g->Dv * dt;
    float F  = g->F * dt;
    float fk = (g->F + g->k) * dt;

    for(uint32_t y = 0; y < h; ++y)
    {
        uint32_t ym = y == 0u ? h - 1u : y - 1u;
        uint32_t yp = (y + 1u == h) ? 0u : y + 1u;
        size_t rowm = (size_t)ym * (size_t)w;
        size_t row  = (size_t)y * (size_t)w;
        size_t rowp = (size_t)yp * (size_t)w;

        for(uint32_t x = 0; x < w; ++x)
        {
            uint32_t xm = x == 0u ? w - 1u : x - 1u;
            uint32_t xp = (x + 1u == w) ? 0u : x + 1u;

            size_t i = row + (size_t)x;
            float u = u_cur[i];
            float v = v_cur[i];

            float ul = u_cur[row + (size_t)xm];
            float ur = u_cur[row + (size_t)xp];
            float ut = u_cur[rowm + (size_t)x];
            float ub = u_cur[rowp + (size_t)x];
            float lap_u = ul + ur + ut + ub - 4.0f * u;

            float vl = v_cur[row + (size_t)xm];
            float vr = v_cur[row + (size_t)xp];
            float vt = v_cur[rowm + (size_t)x];
            float vb = v_cur[rowp + (size_t)x];
            float lap_v = vl + vr + vt + vb - 4.0f * v;

            float uv2_dt = (u * v * v) * dt;

            float nu = u + Du * lap_u - uv2_dt + F * (1.0f - u);
            float nv = v + Dv * lap_v + uv2_dt - fk * v;

            /* flush tiny concentrations (< 1e-12) so v*v*dt never enters subnormals (<1e-38) */
            if(nu < 1e-12f) nu = 0.0f;
            if(nv < 1e-12f) nv = 0.0f;
            if(nu > 1.0f) nu = 1.0f;
            if(nv > 1.0f) nv = 1.0f;
            un[i] = nu;
            vn[i] = nv;
        }
    }

    g->u = un;
    g->v = vn;
    g->u_next = u_cur;
    g->v_next = v_cur;
}

/* Advance `n` explicit-Euler steps. */
MU_INLINE void mu_rd_run(mu_rd_grid* g, uint32_t n)
{
    MU_ASSERT(g != NULL);
    for(uint32_t i = 0; i < n; ++i)
        mu_rd_step(g);
}

MU_END_EXTERN_C
