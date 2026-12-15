#pragma once
#ifndef MU_PATH2D_H
#define MU_PATH2D_H

/*
 * mu_path2d.h — standalone 2D grid A* and multi-goal Dijkstra flow-field.
 *
 * WHY THIS EXISTS: mu_roguelike.h bundles pathfinding inside a 77KB roguelike
 * header. Tycoon/idle games need lightweight 4-way/8-way grid pathing and
 * multi-goal flow fields ("nearest free counter/station") over flat grids or
 * mu_grid.h without pulling in roguelike generation. All scratch is
 * caller-owned and generation-stamped so queries do zero allocations and zero
 * full-grid clears.
 */

#include "mu_grid.h"

MU_BEGIN_EXTERN_C

#define MU_PATH2D_INF UINT16_MAX

typedef bool (*mu_path2d_walkable_fn)(int32_t x, int32_t y, void* ctx);

/* Adapter for mu_grid.h: empty tiles (tile == 0) are walkable. */
MU_INLINE bool mu_path2d_mu_grid_empty_walkable(int32_t x, int32_t y, void* ctx)
{
    const mu_grid* g = (const mu_grid*)ctx;
    return mu_grid_get(g, x, y) == 0u;
}

typedef struct mu_path2d_pos {
    int32_t x;
    int32_t y;
} mu_path2d_pos;

/* ---------- Multi-goal BFS/Dijkstra flow-field ---------- */

typedef struct mu_flow2d {
    int32_t   origin_x;
    int32_t   origin_y;
    uint32_t  w;
    uint32_t  h;
    uint16_t* dist;   /* [w * h], MU_PATH2D_INF if unreachable */
    int8_t*   dir_x;  /* [w * h], next step delta toward nearest goal */
    int8_t*   dir_y;  /* [w * h] */
    int32_t*  queue;  /* [w * h] scratch BFS queue */
} mu_flow2d;

MU_INLINE void mu_flow2d_init_static(mu_flow2d* f,
                                     int32_t origin_x,
                                     int32_t origin_y,
                                     uint32_t w,
                                     uint32_t h,
                                     uint16_t* dist_buf,
                                     int8_t* dir_x_buf,
                                     int8_t* dir_y_buf,
                                     int32_t* queue_buf)
{
    MU_ASSERT(f != NULL && w > 0u && h > 0u);
    f->origin_x = origin_x;
    f->origin_y = origin_y;
    f->w = w;
    f->h = h;
    f->dist = dist_buf;
    f->dir_x = dir_x_buf;
    f->dir_y = dir_y_buf;
    f->queue = queue_buf;
}

MU_INLINE void mu_flow2d_build(mu_flow2d* f,
                               const mu_path2d_pos* goals,
                               uint32_t goal_count,
                               bool allow_diag,
                               mu_path2d_walkable_fn walkable,
                               void* ctx)
{
    static const int8_t dx8[8] = {  0, 1, 0, -1,  1,  1, -1, -1 };
    static const int8_t dy8[8] = { -1, 0, 1,  0, -1,  1,  1, -1 };
    uint32_t dir_count = allow_diag ? 8u : 4u;
    uint32_t total = f->w * f->h;

    for (uint32_t i = 0u; i < total; ++i) {
        f->dist[i] = MU_PATH2D_INF;
        f->dir_x[i] = 0;
        f->dir_y[i] = 0;
    }

    uint32_t q_head = 0u;
    uint32_t q_tail = 0u;
    for (uint32_t gi = 0u; gi < goal_count; ++gi) {
        int32_t lx = goals[gi].x - f->origin_x;
        int32_t ly = goals[gi].y - f->origin_y;
        if (lx < 0 || ly < 0 || (uint32_t)lx >= f->w || (uint32_t)ly >= f->h)
            continue;
        if (!walkable(goals[gi].x, goals[gi].y, ctx))
            continue;
        uint32_t idx = (uint32_t)ly * f->w + (uint32_t)lx;
        if (f->dist[idx] != 0u) {
            f->dist[idx] = 0u;
            f->queue[q_tail++] = (int32_t)idx;
        }
    }

    while (q_head < q_tail) {
        uint32_t cur = (uint32_t)f->queue[q_head++];
        uint16_t next_d = (uint16_t)(f->dist[cur] + 1u);
        if (next_d == MU_PATH2D_INF)
            continue;
        int32_t cx = (int32_t)(cur % f->w);
        int32_t cy = (int32_t)(cur / f->w);

        for (uint32_t d = 0u; d < dir_count; ++d) {
            int32_t nx = cx + dx8[d];
            int32_t ny = cy + dy8[d];
            if (nx < 0 || ny < 0 || (uint32_t)nx >= f->w || (uint32_t)ny >= f->h)
                continue;
            uint32_t nidx = (uint32_t)ny * f->w + (uint32_t)nx;
            if (f->dist[nidx] <= next_d)
                continue;
            int32_t wx = f->origin_x + nx;
            int32_t wy = f->origin_y + ny;
            if (!walkable(wx, wy, ctx))
                continue;
            /* Prevent diagonal corner-cutting through solid cardinal neighbors. */
            if (d >= 4u && (!walkable(f->origin_x + cx + dx8[d], f->origin_y + cy, ctx) ||
                            !walkable(f->origin_x + cx, f->origin_y + cy + dy8[d], ctx)))
                continue;

            f->dist[nidx] = next_d;
            f->dir_x[nidx] = (int8_t)(-dx8[d]);
            f->dir_y[nidx] = (int8_t)(-dy8[d]);
            f->queue[q_tail++] = (int32_t)nidx;
        }
    }
}

MU_INLINE bool mu_flow2d_step(const mu_flow2d* f, int32_t x, int32_t y, int32_t* out_nx, int32_t* out_ny)
{
    int32_t lx = x - f->origin_x;
    int32_t ly = y - f->origin_y;
    if (lx < 0 || ly < 0 || (uint32_t)lx >= f->w || (uint32_t)ly >= f->h)
        return false;
    uint32_t idx = (uint32_t)ly * f->w + (uint32_t)lx;
    if (f->dist[idx] == MU_PATH2D_INF || f->dist[idx] == 0u)
        return false;
    *out_nx = x + (int32_t)f->dir_x[idx];
    *out_ny = y + (int32_t)f->dir_y[idx];
    return true;
}

/* ---------- Generation-stamped bounded A* ---------- */

typedef struct mu_astar2d_node {
    uint32_t g;
    int32_t  parent;
    uint32_t stamp;
    uint8_t  closed;
    uint8_t  pad_[3];
} mu_astar2d_node;

typedef struct mu_astar2d_heap_item {
    uint32_t f;
    uint32_t idx;
} mu_astar2d_heap_item;

typedef struct mu_astar2d_scratch {
    mu_astar2d_node*      nodes; /* [w * h] */
    mu_astar2d_heap_item* heap;  /* [w * h * 4] or [w * h * 8] */
    uint32_t              heap_cap;
    uint32_t              stamp;
} mu_astar2d_scratch;

MU_INLINE void mu_astar2d_scratch_init(mu_astar2d_scratch* s,
                                       mu_astar2d_node* nodes,
                                       uint32_t node_count,
                                       mu_astar2d_heap_item* heap,
                                       uint32_t heap_cap)
{
    MU_ASSERT(s != NULL && node_count > 0u && heap_cap > 0u);
    s->nodes = nodes;
    s->heap = heap;
    s->heap_cap = heap_cap;
    s->stamp = 0u;
    for (uint32_t i = 0u; i < node_count; ++i)
        s->nodes[i].stamp = 0u;
}

MU_INLINE uint32_t mu_astar2d_find(mu_astar2d_scratch* s,
                                   int32_t origin_x,
                                   int32_t origin_y,
                                   uint32_t w,
                                   uint32_t h,
                                   mu_path2d_pos start,
                                   mu_path2d_pos goal,
                                   bool allow_diag,
                                   mu_path2d_walkable_fn walkable,
                                   void* ctx,
                                   mu_path2d_pos* out_path,
                                   uint32_t out_cap)
{
    static const int8_t dx8[8] = {  0, 1, 0, -1,  1,  1, -1, -1 };
    static const int8_t dy8[8] = { -1, 0, 1,  0, -1,  1,  1, -1 };
    static const uint32_t step_cost[8] = { 10u, 10u, 10u, 10u, 14u, 14u, 14u, 14u };

    int32_t sx = start.x - origin_x;
    int32_t sy = start.y - origin_y;
    int32_t gx = goal.x - origin_x;
    int32_t gy = goal.y - origin_y;
    if (sx < 0 || sy < 0 || (uint32_t)sx >= w || (uint32_t)sy >= h)
        return 0u;
    if (gx < 0 || gy < 0 || (uint32_t)gx >= w || (uint32_t)gy >= h)
        return 0u;
    if (!walkable(start.x, start.y, ctx) || !walkable(goal.x, goal.y, ctx))
        return 0u;

    uint32_t start_idx = (uint32_t)sy * w + (uint32_t)sx;
    uint32_t goal_idx = (uint32_t)gy * w + (uint32_t)gx;
    if (start_idx == goal_idx) {
        if (out_cap > 0u)
            out_path[0] = start;
        return 1u;
    }

    ++s->stamp;
    if (s->stamp == 0u) {
        uint32_t total = w * h;
        for (uint32_t i = 0u; i < total; ++i)
            s->nodes[i].stamp = 0u;
        s->stamp = 1u;
    }
    uint32_t stamp = s->stamp;
    uint32_t dir_count = allow_diag ? 8u : 4u;

    s->nodes[start_idx].g = 0u;
    s->nodes[start_idx].parent = -1;
    s->nodes[start_idx].stamp = stamp;
    s->nodes[start_idx].closed = 0u;

    uint32_t heap_len = 1u;
    s->heap[0].f = 0u;
    s->heap[0].idx = start_idx;

    bool found = false;
    while (heap_len > 0u) {
        mu_astar2d_heap_item top = s->heap[0];
        s->heap[0] = s->heap[--heap_len];
        uint32_t p = 0u;
        for (;;) {
            uint32_t l = p * 2u + 1u;
            uint32_t r = l + 1u;
            if (l >= heap_len)
                break;
            uint32_t best = (r < heap_len && s->heap[r].f < s->heap[l].f) ? r : l;
            if (s->heap[best].f >= s->heap[p].f)
                break;
            mu_astar2d_heap_item tmp = s->heap[p];
            s->heap[p] = s->heap[best];
            s->heap[best] = tmp;
            p = best;
        }

        uint32_t cur = top.idx;
        if (s->nodes[cur].closed)
            continue;
        s->nodes[cur].closed = 1u;
        if (cur == goal_idx) {
            found = true;
            break;
        }

        int32_t cx = (int32_t)(cur % w);
        int32_t cy = (int32_t)(cur / w);
        uint32_t cur_g = s->nodes[cur].g;

        for (uint32_t d = 0u; d < dir_count; ++d) {
            int32_t nx = cx + dx8[d];
            int32_t ny = cy + dy8[d];
            if (nx < 0 || ny < 0 || (uint32_t)nx >= w || (uint32_t)ny >= h)
                continue;
            uint32_t nidx = (uint32_t)ny * w + (uint32_t)nx;
            if (s->nodes[nidx].stamp == stamp && s->nodes[nidx].closed)
                continue;
            if (!walkable(origin_x + nx, origin_y + ny, ctx))
                continue;
            if (d >= 4u && (!walkable(origin_x + cx + dx8[d], origin_y + cy, ctx) ||
                            !walkable(origin_x + cx, origin_y + cy + dy8[d], ctx)))
                continue;

            uint32_t ng = cur_g + step_cost[d];
            if (s->nodes[nidx].stamp != stamp || ng < s->nodes[nidx].g) {
                s->nodes[nidx].g = ng;
                s->nodes[nidx].parent = (int32_t)cur;
                s->nodes[nidx].stamp = stamp;
                s->nodes[nidx].closed = 0u;

                uint32_t adx = (uint32_t)(nx > gx ? nx - gx : gx - nx);
                uint32_t ady = (uint32_t)(ny > gy ? ny - gy : gy - ny);
                uint32_t h_cost;
                if (allow_diag) {
                    uint32_t dmin = (adx < ady) ? adx : ady;
                    uint32_t dmax = (adx > ady) ? adx : ady;
                    h_cost = 14u * dmin + 10u * (dmax - dmin);
                } else {
                    h_cost = 10u * (adx + ady);
                }

                if (heap_len < s->heap_cap) {
                    uint32_t hi = heap_len++;
                    s->heap[hi].f = ng + h_cost;
                    s->heap[hi].idx = nidx;
                    while (hi > 0u) {
                        uint32_t par = (hi - 1u) >> 1u;
                        if (s->heap[par].f <= s->heap[hi].f)
                            break;
                        mu_astar2d_heap_item tmp = s->heap[par];
                        s->heap[par] = s->heap[hi];
                        s->heap[hi] = tmp;
                        hi = par;
                    }
                }
            }
        }
    }

    if (!found)
        return 0u;

    uint32_t len = 0u;
    int32_t trace = (int32_t)goal_idx;
    while (trace >= 0) {
        ++len;
        trace = s->nodes[(uint32_t)trace].parent;
    }

    uint32_t write_len = (len < out_cap) ? len : out_cap;
    trace = (int32_t)goal_idx;
    uint32_t skip = len - write_len;
    while (skip > 0u && trace >= 0) {
        trace = s->nodes[(uint32_t)trace].parent;
        --skip;
    }
    for (uint32_t i = write_len; i > 0u; --i) {
        uint32_t u = (uint32_t)trace;
        out_path[i - 1u].x = origin_x + (int32_t)(u % w);
        out_path[i - 1u].y = origin_y + (int32_t)(u / w);
        trace = s->nodes[u].parent;
    }
    return len;
}

MU_END_EXTERN_C

#endif /* MU_PATH2D_H */
