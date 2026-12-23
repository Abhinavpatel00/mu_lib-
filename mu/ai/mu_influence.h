#pragma once

/*
===============================================================================

mu_influence.h — 2D influence map with flood-fill decay.

Tactical AI toolkit (Game AI Pro: "Modular Tactical Influence Maps",
"Infinite-Resolution Influence Mapping", "Flooding the Influence Map for
Chase in Dishonored 2").

- A grid of cells, each holding a float influence value.
- Sources inject influence at a cell; influence decays with distance.
- Re-flood each frame via breadth-first wave fronts from every source;
  cell value = max over all sources.
- Gradient query returns the direction of increasing influence.

All flat arrays; no per-cell allocation.

===============================================================================
*/

#include "../mu_common.h"

#include <stdlib.h>
#include <string.h>
#include <math.h>

MU_BEGIN_EXTERN_C

typedef struct mu_influence
{
    float*  cells;      /* [width * height] */
    int32_t width;
    int32_t height;

    int32_t*  src_x;
    int32_t*  src_y;
    float*  src_strength;
    uint32_t  src_count;
    uint32_t  src_cap;

    int32_t*  queue;    /* BFS (x,y) frontier pairs [2 * width * height] */
    uint32_t* visited;  /* [width * height] per-source stamp array       */
    float*    decay;    /* [width + height + 1] precomputed powers       */
    uint32_t  visit_stamp;

    float decay_per_cell;   /* 0..1 multiplier per step outward */
    float min_influence;    /* flood stops below this */
} mu_influence;

MU_INLINE int32_t mu_influence_xy_to_cell(const mu_influence* inf, int32_t x,
                                          int32_t y)
{
    return y * inf->width + x;
}

/* ---------- lifecycle ---------- */

MU_INLINE bool mu_influence_init(mu_influence* inf, int32_t width,
                                 int32_t height)
{
    MU_ASSERT(inf != NULL);
    MU_ASSERT(width > 0 && height > 0);
    if (!inf || width <= 0 || height <= 0)
        return false;

    uint64_t ncells64 = (uint64_t)width * (uint64_t)height;
    uint64_t maxd64   = (uint64_t)width + (uint64_t)height + 1ull;
    if (ncells64 > (uint64_t)(SIZE_MAX / (2u * sizeof(int32_t))) ||
        ncells64 > (uint64_t)(SIZE_MAX / sizeof(uint32_t)) ||
        maxd64   > (uint64_t)(SIZE_MAX / sizeof(float)))
        return false;

    size_t ncells = (size_t)ncells64;
    inf->cells = (float*)MU_CALLOC(ncells, sizeof(float));
    inf->visited = (uint32_t*)MU_CALLOC(ncells, sizeof(uint32_t));
    inf->src_x = (int32_t*)MU_MALLOC(sizeof(int32_t) * 64u);
    inf->src_y = (int32_t*)MU_MALLOC(sizeof(int32_t) * 64u);
    inf->src_strength = (float*)MU_MALLOC(sizeof(float) * 64u);
    inf->queue = (int32_t*)MU_MALLOC(sizeof(int32_t) * ncells * 2u);
    inf->decay = (float*)MU_MALLOC(sizeof(float) * (size_t)maxd64);

    bool ok = inf->cells && inf->visited && inf->src_x && inf->src_y &&
              inf->src_strength && inf->queue && inf->decay;
    if(!ok)
    {
        MU_FREE(inf->cells);
        MU_FREE(inf->visited);
        MU_FREE(inf->src_x);
        MU_FREE(inf->src_y);
        MU_FREE(inf->src_strength);
        MU_FREE(inf->queue);
        MU_FREE(inf->decay);
        inf->cells = NULL;
        inf->visited = NULL;
        inf->src_x = NULL;
        inf->src_y = NULL;
        inf->src_strength = NULL;
        inf->queue = NULL;
        inf->decay = NULL;
        return false;
    }

    inf->width = width;
    inf->height = height;
    inf->src_count = 0;
    inf->src_cap = 64u;
    inf->visit_stamp = 0u;
    inf->decay_per_cell = 0.9f;
    inf->min_influence = 0.01f;
    return true;
}

MU_INLINE void mu_influence_destroy(mu_influence* inf)
{
    if(inf == NULL)
        return;
    MU_FREE(inf->cells);
    MU_FREE(inf->visited);
    MU_FREE(inf->src_x);
    MU_FREE(inf->src_y);
    MU_FREE(inf->src_strength);
    MU_FREE(inf->queue);
    MU_FREE(inf->decay);
    inf->cells = NULL;
    inf->visited = NULL;
    inf->src_x = NULL;
    inf->src_y = NULL;
    inf->src_strength = NULL;
    inf->queue = NULL;
    inf->decay = NULL;
    inf->width = inf->height = 0;
    inf->src_count = inf->src_cap = 0;
    inf->visit_stamp = 0;
}

MU_INLINE void mu_influence_clear(mu_influence* inf)
{
    MU_ASSERT(inf != NULL);
    size_t ncells = (size_t)inf->width * (size_t)inf->height;
    MU_MEMSET(inf->cells, 0, ncells * sizeof(float));
    MU_MEMSET(inf->visited, 0, ncells * sizeof(uint32_t));
    inf->src_count = 0;
    inf->visit_stamp = 0u;
}

MU_INLINE void mu_influence_set_decay(mu_influence* inf, float decay_per_cell,
                                      float min_influence)
{
    MU_ASSERT(inf != NULL);
    inf->decay_per_cell = MU_CLAMP(decay_per_cell, 0.0f, 1.0f);
    inf->min_influence = min_influence;
}

MU_INLINE int32_t mu_influence_width(const mu_influence* inf)  { return inf->width; }
MU_INLINE int32_t mu_influence_height(const mu_influence* inf) { return inf->height; }

/* ---------- sources ---------- */

MU_INLINE bool mu_influence_add_source(mu_influence* inf, int32_t x, int32_t y,
                                       float strength)
{
    MU_ASSERT(inf != NULL);
    if(x < 0 || x >= inf->width || y < 0 || y >= inf->height)
        return false;
    if(inf->src_count == inf->src_cap)
    {
        if(inf->src_cap > UINT32_MAX / 2u)
            return false;
        uint32_t nc = inf->src_cap * 2u;
        int32_t* sx = (int32_t*)MU_REALLOC(inf->src_x, sizeof(int32_t) * (size_t)nc);
        if(sx) inf->src_x = sx;
        int32_t* sy = (int32_t*)MU_REALLOC(inf->src_y, sizeof(int32_t) * (size_t)nc);
        if(sy) inf->src_y = sy;
        float* ss = (float*)MU_REALLOC(inf->src_strength, sizeof(float) * (size_t)nc);
        if(ss) inf->src_strength = ss;
        if(!sx || !sy || !ss)
            return false;
        inf->src_cap = nc;
    }
    inf->src_x[inf->src_count] = x;
    inf->src_y[inf->src_count] = y;
    inf->src_strength[inf->src_count] = strength;
    ++inf->src_count;
    return true;
}

/* ---------- flood fill ---------- */

/* Recompute influence grid from all sources. Multi-source BFS: each cell gets
 * max(decayed strength from any source that reaches it). */
MU_INLINE void mu_influence_flood(mu_influence* inf)
{
    MU_ASSERT(inf != NULL);
    if (!inf || inf->width <= 0 || inf->height <= 0 || !inf->cells || !inf->visited || !inf->queue || !inf->decay)
        return;

    size_t ncells = (size_t)inf->width * (size_t)inf->height;
    MU_MEMSET(inf->cells, 0, ncells * sizeof(float));

    static const int32_t dx[4] = {1, -1, 0, 0};
    static const int32_t dy[4] = {0, 0, 1, -1};

    uint32_t max_dist = (uint32_t)inf->width + (uint32_t)inf->height;
    float* decay = inf->decay;
    decay[0] = 1.0f;
    for(uint32_t d = 1; d <= max_dist; ++d)
        decay[d] = decay[d - 1] * inf->decay_per_cell;

    for(uint32_t s = 0; s < inf->src_count; ++s)
    {
        int32_t sx = inf->src_x[s];
        int32_t sy = inf->src_y[s];
        float strength = inf->src_strength[s];
        if(strength <= inf->min_influence || strength <= inf->cells[(size_t)sy * (size_t)inf->width + (size_t)sx])
            continue;

        ++inf->visit_stamp;
        if(inf->visit_stamp == 0u)
        {
            MU_MEMSET(inf->visited, 0, ncells * sizeof(uint32_t));
            inf->visit_stamp = 1u;
        }
        uint32_t stamp = inf->visit_stamp;
        size_t start_cell = (size_t)sy * (size_t)inf->width + (size_t)sx;
        uint32_t head = 0, tail = 0;
        inf->queue[tail++] = sx;
        inf->queue[tail++] = sy;
        inf->visited[start_cell] = stamp;

        uint32_t level_end = tail;
        uint32_t dist = 0;

        while(head < tail)
        {
            int32_t cx = inf->queue[head++];
            int32_t cy = inf->queue[head++];
            size_t cell = (size_t)cy * (size_t)inf->width + (size_t)cx;
            float decayed = strength * decay[dist];
            if(decayed < inf->min_influence)
                break;
            if(decayed > inf->cells[cell])
                inf->cells[cell] = decayed;

            float next_decay = (dist < max_dist) ? (strength * decay[dist + 1u]) : 0.0f;
            bool expand = (dist < max_dist) && (next_decay >= inf->min_influence);

            if(expand)
            {
                for(int d = 0; d < 4; ++d)
                {
                    int32_t nx = cx + dx[d];
                    int32_t ny = cy + dy[d];
                    if(nx < 0 || nx >= inf->width || ny < 0 || ny >= inf->height)
                        continue;
                    size_t ncell = (size_t)ny * (size_t)inf->width + (size_t)nx;
                    if(inf->visited[ncell] == stamp || inf->cells[ncell] >= next_decay)
                        continue;
                    inf->visited[ncell] = stamp;
                    inf->queue[tail++] = nx;
                    inf->queue[tail++] = ny;
                }
            }

            if(head == level_end)
            {
                level_end = tail;
                ++dist;
                if(dist > max_dist)
                    break;
            }
        }
    }
}

/* ---------- queries ---------- */

MU_INLINE float mu_influence_get(const mu_influence* inf, int32_t x, int32_t y)
{
    MU_ASSERT(inf != NULL);
    if(x < 0 || x >= inf->width || y < 0 || y >= inf->height)
        return 0.0f;
    return inf->cells[(size_t)y * (size_t)inf->width + (size_t)x];
}

/* Gradient at (x, y): direction of steepest increase. Returns false if flat. */
MU_INLINE bool mu_influence_gradient(const mu_influence* inf, int32_t x,
                                     int32_t y, float* gx, float* gy)
{
    MU_ASSERT(inf != NULL);
    *gx = 0.0f;
    *gy = 0.0f;
    if(x < 0 || x >= inf->width || y < 0 || y >= inf->height)
        return false;

    size_t here = (size_t)y * (size_t)inf->width + (size_t)x;
    float c = inf->cells[here];

    float best_dx = 0.0f, best_dy = 0.0f;
    float best_mag = 0.0f;

    /* sample the four neighbors; pick the max increase direction */
    struct { int32_t dx, dy; } nb[4] = {{1,0},{-1,0},{0,1},{0,-1}};
    for(int i = 0; i < 4; ++i)
    {
        int32_t nx = x + nb[i].dx;
        int32_t ny = y + nb[i].dy;
        if(nx < 0 || nx >= inf->width || ny < 0 || ny >= inf->height)
            continue;
        float v = inf->cells[(size_t)ny * (size_t)inf->width + (size_t)nx];
        float diff = v - c;
        if(diff > best_mag)
        {
            best_mag = diff;
            best_dx = (float)nb[i].dx;
            best_dy = (float)nb[i].dy;
        }
    }

    if(best_mag < 1e-6f)
        return false;
    float len = sqrtf(best_dx * best_dx + best_dy * best_dy);
    *gx = best_dx / len;
    *gy = best_dy / len;
    return true;
}

MU_END_EXTERN_C
