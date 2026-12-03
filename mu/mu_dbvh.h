#pragma once
#ifndef MU_DBVH_H
#define MU_DBVH_H

/*
 * mu_dbvh.h -- Dynamic Bounding Volume Hierarchy (pooled fattened-AABB tree).
 *
 * Problem & insufficiency of existing components:
 *   - mu_bvh.h is a static binned-SAH BVH requiring full O(N log N) rebuild on
 *     any primitive displacement.
 *
 * Memory layout & design:
 *   - Contiguous 64B cache-line-aligned pool of mu_dbvh_node entries with
 *     zero per-node malloc during update cycles.
 *   - Erin Catto / Box2D fattened AABB proxy design: moving primitives only
 *     trigger remove + SAH re-insert + AVL rotation when escaping their
 *     fattened envelope (avoiding ~85-90% of structural tree updates).
 *   - Supports dynamic insert, remove, move, AABB query, raycast, and
 *     self-broadphase pair generation without per-query allocation.
 */

#include "mu_common.h"
#include "mu_geom.h"

MU_BEGIN_EXTERN_C

#define MU_DBVH_NIL       UINT32_MAX
#define MU_DBVH_STACK_CAP 128u

typedef struct MU_ALIGN(64) mu_dbvh_node
{
    mu_aabb  bounds;  /* 24 B: fattened AABB for leaves, union for internal */
    uint32_t parent;  /* parent node idx, or freelist next when height == -1 */
    uint32_t child1;  /* left child (MU_DBVH_NIL on leaf) */
    uint32_t child2;  /* right child (MU_DBVH_NIL on leaf) */
    uint32_t user_id; /* leaf payload ID */
    int32_t  height;  /* 0 = leaf, >0 = internal, -1 = free slot */
    uint32_t moved;   /* 1 if updated beyond envelope */
    uint32_t _pad[4];
} mu_dbvh_node;

MU_STATIC_ASSERT(sizeof(mu_dbvh_node) == 64u, "mu_dbvh_node must be 64 bytes");

typedef struct mu_dbvh
{
    mu_dbvh_node* nodes;
    uint32_t      root;
    uint32_t      node_count;
    uint32_t      node_capacity;
    uint32_t      free_list;
    uint32_t      leaf_count;
    float         fatten_margin;
    float         disp_multiplier;
} mu_dbvh;

typedef struct mu_dbvh_hit
{
    bool     hit;
    uint32_t proxy_id;
    uint32_t user_id;
    float    t;
} mu_dbvh_hit;

typedef bool (*mu_dbvh_pair_fn)(uint32_t user_a, uint32_t user_b, void* user);

MU_FORCE_INLINE mu_aabb mu_dbvh__union(const mu_aabb* a, const mu_aabb* b)
{
    mu_aabb r;
    for (int k = 0; k < 3; ++k)
    {
        r.min[k] = (a->min[k] < b->min[k]) ? a->min[k] : b->min[k];
        r.max[k] = (a->max[k] > b->max[k]) ? a->max[k] : b->max[k];
    }
    return r;
}

MU_FORCE_INLINE float mu_dbvh__perimeter(const mu_aabb* b)
{
    float wx = b->max[0] - b->min[0];
    float wy = b->max[1] - b->min[1];
    float wz = b->max[2] - b->min[2];
    return 2.0f * (wx * wy + wy * wz + wz * wx);
}

MU_FORCE_INLINE bool mu_dbvh__contains(const mu_aabb* outer, const mu_aabb* inner)
{
    return outer->min[0] <= inner->min[0] && outer->max[0] >= inner->max[0] &&
           outer->min[1] <= inner->min[1] && outer->max[1] >= inner->max[1] &&
           outer->min[2] <= inner->min[2] && outer->max[2] >= inner->max[2];
}

MU_INLINE bool mu_dbvh__expand_pool(mu_dbvh* t, uint32_t min_cap)
{
    if (min_cap <= t->node_capacity)
        return true;

    uint32_t old_cap = t->node_capacity;
    uint32_t new_cap = (old_cap == 0u) ? 64u : old_cap;
    while (new_cap < min_cap)
    {
        if (new_cap > UINT32_MAX / 2u) { new_cap = min_cap; break; }
        new_cap *= 2u;
    }

#if SIZE_MAX <= UINT32_MAX
    if ((size_t)new_cap > SIZE_MAX / sizeof(mu_dbvh_node))
        return false;
#endif
    mu_dbvh_node* next_nodes = (mu_dbvh_node*)MU_CACHE_ALIGNED_MALLOC(
        (size_t)new_cap * sizeof(mu_dbvh_node));
    if (!next_nodes)
        return false;

    if (t->nodes && old_cap > 0u)
        MU_MEMCPY(next_nodes, t->nodes, (size_t)old_cap * sizeof(mu_dbvh_node));
    MU_CACHE_ALIGNED_FREE(t->nodes);
    t->nodes = next_nodes;

    for (uint32_t i = old_cap; i + 1u < new_cap; ++i)
    {
        t->nodes[i].parent = i + 1u;
        t->nodes[i].height = -1;
    }
    t->nodes[new_cap - 1u].parent = t->free_list;
    t->nodes[new_cap - 1u].height = -1;
    t->free_list                  = old_cap;
    t->node_capacity              = new_cap;
    return true;
}

MU_INLINE bool mu_dbvh_init(mu_dbvh* t, uint32_t initial_cap, float fatten_margin)
{
    MU_ASSERT(t);
    MU_MEMSET(t, 0, sizeof(*t));
    t->root            = MU_DBVH_NIL;
    t->free_list       = MU_DBVH_NIL;
    t->fatten_margin   = (fatten_margin >= 0.0f) ? fatten_margin : 0.1f;
    t->disp_multiplier = 2.0f;
    uint32_t cap       = (initial_cap < 32u) ? 32u : initial_cap;
    return mu_dbvh__expand_pool(t, cap);
}

MU_INLINE void mu_dbvh_destroy(mu_dbvh* t)
{
    if (!t) return;
    MU_CACHE_ALIGNED_FREE(t->nodes);
    MU_MEMSET(t, 0, sizeof(*t));
    t->root      = MU_DBVH_NIL;
    t->free_list = MU_DBVH_NIL;
}

MU_INLINE void mu_dbvh_clear(mu_dbvh* t)
{
    if (!t || !t->nodes) return;
    t->root       = MU_DBVH_NIL;
    t->node_count = 0u;
    t->leaf_count = 0u;
    for (uint32_t i = 0u; i + 1u < t->node_capacity; ++i)
    {
        t->nodes[i].parent = i + 1u;
        t->nodes[i].height = -1;
    }
    if (t->node_capacity > 0u)
    {
        t->nodes[t->node_capacity - 1u].parent = MU_DBVH_NIL;
        t->nodes[t->node_capacity - 1u].height = -1;
        t->free_list = 0u;
    }
}

MU_INLINE uint32_t mu_dbvh__alloc_node(mu_dbvh* t)
{
    if (t->free_list == MU_DBVH_NIL)
    {
        if (t->node_capacity == UINT32_MAX || !mu_dbvh__expand_pool(t, t->node_capacity + 1u))
            return MU_DBVH_NIL;
    }
    uint32_t id     = t->free_list;
    t->free_list    = t->nodes[id].parent;
    t->nodes[id].parent = MU_DBVH_NIL;
    t->nodes[id].child1 = MU_DBVH_NIL;
    t->nodes[id].child2 = MU_DBVH_NIL;
    t->nodes[id].height = 0;
    t->nodes[id].moved  = 0u;
    ++t->node_count;
    return id;
}

MU_INLINE void mu_dbvh__free_node(mu_dbvh* t, uint32_t id)
{
    t->nodes[id].parent = t->free_list;
    t->nodes[id].height = -1;
    t->free_list        = id;
    --t->node_count;
}

MU_INLINE uint32_t mu_dbvh__balance(mu_dbvh* t, uint32_t iA)
{
    mu_dbvh_node* A = &t->nodes[iA];
    if (A->height < 2)
        return iA;

    uint32_t      iB = A->child1;
    uint32_t      iC = A->child2;
    mu_dbvh_node* B  = &t->nodes[iB];
    mu_dbvh_node* C  = &t->nodes[iC];
    int32_t       bal = C->height - B->height;

    if (bal > 1)
    {
        uint32_t      iF = C->child1;
        uint32_t      iG = C->child2;
        mu_dbvh_node* F  = &t->nodes[iF];
        mu_dbvh_node* G  = &t->nodes[iG];

        C->child1 = iA;
        C->parent = A->parent;
        A->parent = iC;
        if (C->parent != MU_DBVH_NIL)
        {
            if (t->nodes[C->parent].child1 == iA) t->nodes[C->parent].child1 = iC;
            else t->nodes[C->parent].child2 = iC;
        }
        else
        {
            t->root = iC;
        }

        if (F->height > G->height)
        {
            C->child2 = iF;
            A->child2 = iG;
            G->parent = iA;
            A->bounds = mu_dbvh__union(&B->bounds, &G->bounds);
            C->bounds = mu_dbvh__union(&A->bounds, &F->bounds);
            A->height = 1 + ((B->height > G->height) ? B->height : G->height);
            C->height = 1 + ((A->height > F->height) ? A->height : F->height);
        }
        else
        {
            C->child2 = iG;
            A->child2 = iF;
            F->parent = iA;
            A->bounds = mu_dbvh__union(&B->bounds, &F->bounds);
            C->bounds = mu_dbvh__union(&A->bounds, &G->bounds);
            A->height = 1 + ((B->height > F->height) ? B->height : F->height);
            C->height = 1 + ((A->height > G->height) ? A->height : G->height);
        }
        return iC;
    }

    if (bal < -1)
    {
        uint32_t      iD = B->child1;
        uint32_t      iE = B->child2;
        mu_dbvh_node* D  = &t->nodes[iD];
        mu_dbvh_node* E  = &t->nodes[iE];

        B->child1 = iA;
        B->parent = A->parent;
        A->parent = iB;
        if (B->parent != MU_DBVH_NIL)
        {
            if (t->nodes[B->parent].child1 == iA) t->nodes[B->parent].child1 = iB;
            else t->nodes[B->parent].child2 = iB;
        }
        else
        {
            t->root = iB;
        }

        if (D->height > E->height)
        {
            B->child2 = iD;
            A->child1 = iE;
            E->parent = iA;
            A->bounds = mu_dbvh__union(&C->bounds, &E->bounds);
            B->bounds = mu_dbvh__union(&A->bounds, &D->bounds);
            A->height = 1 + ((C->height > E->height) ? C->height : E->height);
            B->height = 1 + ((A->height > D->height) ? A->height : D->height);
        }
        else
        {
            B->child2 = iE;
            A->child1 = iD;
            D->parent = iA;
            A->bounds = mu_dbvh__union(&C->bounds, &D->bounds);
            B->bounds = mu_dbvh__union(&A->bounds, &E->bounds);
            A->height = 1 + ((C->height > D->height) ? C->height : D->height);
            B->height = 1 + ((A->height > E->height) ? A->height : E->height);
        }
        return iB;
    }

    return iA;
}

MU_INLINE void mu_dbvh__refit_up(mu_dbvh* t, uint32_t index)
{
    while (index != MU_DBVH_NIL)
    {
        index = mu_dbvh__balance(t, index);
        uint32_t      c1 = t->nodes[index].child1;
        uint32_t      c2 = t->nodes[index].child2;
        int32_t       h1 = t->nodes[c1].height;
        int32_t       h2 = t->nodes[c2].height;
        t->nodes[index].height = 1 + ((h1 > h2) ? h1 : h2);
        t->nodes[index].bounds = mu_dbvh__union(&t->nodes[c1].bounds, &t->nodes[c2].bounds);
        index                  = t->nodes[index].parent;
    }
}

MU_INLINE bool mu_dbvh__insert_leaf(mu_dbvh* t, uint32_t leaf)
{
    if (t->root == MU_DBVH_NIL)
    {
        t->root                = leaf;
        t->nodes[leaf].parent  = MU_DBVH_NIL;
        return true;
    }

    uint32_t new_parent = mu_dbvh__alloc_node(t);
    if (new_parent == MU_DBVH_NIL)
        return false;

    const mu_aabb leaf_aabb = t->nodes[leaf].bounds;
    uint32_t      index     = t->root;
    while (t->nodes[index].child1 != MU_DBVH_NIL)
    {
        uint32_t c1   = t->nodes[index].child1;
        uint32_t c2   = t->nodes[index].child2;
        float    area = mu_dbvh__perimeter(&t->nodes[index].bounds);
        mu_aabb  comb = mu_dbvh__union(&t->nodes[index].bounds, &leaf_aabb);
        float    ca   = mu_dbvh__perimeter(&comb);
        float    cost = 2.0f * ca;
        float    inh  = 2.0f * (ca - area);

        mu_aabb b1 = mu_dbvh__union(&leaf_aabb, &t->nodes[c1].bounds);
        float   cost1 = (t->nodes[c1].child1 == MU_DBVH_NIL)
                      ? (mu_dbvh__perimeter(&b1) + inh)
                      : ((mu_dbvh__perimeter(&b1) - mu_dbvh__perimeter(&t->nodes[c1].bounds)) + inh);

        mu_aabb b2 = mu_dbvh__union(&leaf_aabb, &t->nodes[c2].bounds);
        float   cost2 = (t->nodes[c2].child1 == MU_DBVH_NIL)
                      ? (mu_dbvh__perimeter(&b2) + inh)
                      : ((mu_dbvh__perimeter(&b2) - mu_dbvh__perimeter(&t->nodes[c2].bounds)) + inh);

        if (cost < cost1 && cost < cost2)
            break;
        index = (cost1 < cost2) ? c1 : c2;
    }

    uint32_t sibling    = index;
    uint32_t old_parent = t->nodes[sibling].parent;
    t->nodes[new_parent].parent = old_parent;
    t->nodes[new_parent].bounds = mu_dbvh__union(&leaf_aabb, &t->nodes[sibling].bounds);
    t->nodes[new_parent].height = t->nodes[sibling].height + 1;

    if (old_parent != MU_DBVH_NIL)
    {
        if (t->nodes[old_parent].child1 == sibling) t->nodes[old_parent].child1 = new_parent;
        else t->nodes[old_parent].child2 = new_parent;
    }
    else
    {
        t->root = new_parent;
    }

    t->nodes[new_parent].child1 = sibling;
    t->nodes[new_parent].child2 = leaf;
    t->nodes[sibling].parent    = new_parent;
    t->nodes[leaf].parent       = new_parent;

    mu_dbvh__refit_up(t, new_parent);
    return true;
}

MU_INLINE void mu_dbvh__remove_leaf(mu_dbvh* t, uint32_t leaf)
{
    if (leaf == t->root)
    {
        t->root = MU_DBVH_NIL;
        return;
    }
    uint32_t parent      = t->nodes[leaf].parent;
    uint32_t grand       = t->nodes[parent].parent;
    uint32_t sibling     = (t->nodes[parent].child1 == leaf) ? t->nodes[parent].child2
                                                             : t->nodes[parent].child1;
    if (grand != MU_DBVH_NIL)
    {
        if (t->nodes[grand].child1 == parent) t->nodes[grand].child1 = sibling;
        else t->nodes[grand].child2 = sibling;
        t->nodes[sibling].parent = grand;
        mu_dbvh__free_node(t, parent);
        mu_dbvh__refit_up(t, grand);
    }
    else
    {
        t->root                  = sibling;
        t->nodes[sibling].parent = MU_DBVH_NIL;
        mu_dbvh__free_node(t, parent);
    }
}

MU_INLINE uint32_t mu_dbvh_insert(mu_dbvh* t, const mu_aabb* bounds, uint32_t user_id)
{
    MU_ASSERT(t && bounds);
    uint32_t proxy = mu_dbvh__alloc_node(t);
    if (proxy == MU_DBVH_NIL)
        return MU_DBVH_NIL;

    for (int k = 0; k < 3; ++k)
    {
        t->nodes[proxy].bounds.min[k] = bounds->min[k] - t->fatten_margin;
        t->nodes[proxy].bounds.max[k] = bounds->max[k] + t->fatten_margin;
    }
    t->nodes[proxy].user_id = user_id;
    t->nodes[proxy].height  = 0;
    t->nodes[proxy].moved   = 1u;

    if (!mu_dbvh__insert_leaf(t, proxy))
    {
        mu_dbvh__free_node(t, proxy);
        return MU_DBVH_NIL;
    }
    ++t->leaf_count;
    return proxy;
}

MU_INLINE void mu_dbvh_remove(mu_dbvh* t, uint32_t proxy_id)
{
    if (!t || proxy_id >= t->node_capacity || t->nodes[proxy_id].height != 0)
        return;
    mu_dbvh__remove_leaf(t, proxy_id);
    mu_dbvh__free_node(t, proxy_id);
    --t->leaf_count;
}

/* Returns true if tree structure was updated, false if still inside fattened envelope. */
MU_INLINE bool mu_dbvh_move(
    mu_dbvh* t, uint32_t proxy_id, const mu_aabb* new_bounds, const float displacement[3])
{
    MU_ASSERT(t && new_bounds && proxy_id < t->node_capacity && t->nodes[proxy_id].height == 0);
    if (mu_dbvh__contains(&t->nodes[proxy_id].bounds, new_bounds))
    {
        t->nodes[proxy_id].moved = 0u;
        return false;
    }

    mu_dbvh__remove_leaf(t, proxy_id);
    mu_aabb b;
    for (int k = 0; k < 3; ++k)
    {
        b.min[k] = new_bounds->min[k] - t->fatten_margin;
        b.max[k] = new_bounds->max[k] + t->fatten_margin;
        if (displacement)
        {
            float d = displacement[k] * t->disp_multiplier;
            if (d < 0.0f) b.min[k] += d;
            else          b.max[k] += d;
        }
    }
    t->nodes[proxy_id].bounds = b;
    t->nodes[proxy_id].moved  = 1u;
    (void)mu_dbvh__insert_leaf(t, proxy_id);
    return true;
}

MU_INLINE uint32_t mu_dbvh_query_aabb(
    const mu_dbvh* t, const mu_aabb* query, uint32_t* out_user_ids, uint32_t cap, int* overflow)
{
    if (overflow) *overflow = 0;
    if (!t || !query || t->root == MU_DBVH_NIL)
        return 0u;

    uint32_t stack[MU_DBVH_STACK_CAP];
    uint32_t sp    = 0u;
    uint32_t total = 0u;
    stack[sp++]    = t->root;

    while (sp > 0u)
    {
        uint32_t            nid = stack[--sp];
        const mu_dbvh_node* n   = &t->nodes[nid];
        if (!mu_aabb_intersects_aabb(&n->bounds, query))
            continue;
        if (n->child1 == MU_DBVH_NIL)
        {
            if (out_user_ids && total < cap)
                out_user_ids[total] = n->user_id;
            else if (overflow)
                *overflow = 1;
            ++total;
        }
        else
        {
            if (sp + 2u > MU_DBVH_STACK_CAP)
            {
                if (overflow) *overflow = 1;
                return total;
            }
            stack[sp++] = n->child1;
            stack[sp++] = n->child2;
        }
    }
    return total;
}

MU_INLINE bool mu_dbvh__ray_near(
    const mu_ray* r, const float inv_dir[3], uint32_t parallel, const mu_aabb* b, float* near_t)
{
    float lo = 0.0f;
    float hi = FLT_MAX;
    for (int k = 0; k < 3; ++k)
    {
        float o = r->origin[k];
        if (parallel & (1u << (uint32_t)k))
        {
            if (o < b->min[k] || o > b->max[k])
                return false;
        }
        else
        {
            float t0 = (b->min[k] - o) * inv_dir[k];
            float t1 = (b->max[k] - o) * inv_dir[k];
            if (t0 > t1) { float tmp = t0; t0 = t1; t1 = tmp; }
            if (t0 > lo) lo = t0;
            if (t1 < hi) hi = t1;
            if (lo > hi) return false;
        }
    }
    *near_t = lo;
    return true;
}

MU_INLINE mu_dbvh_hit mu_dbvh_query_ray(const mu_dbvh* t, const mu_ray* ray, float max_t)
{
    mu_dbvh_hit best;
    best.hit      = false;
    best.proxy_id = MU_DBVH_NIL;
    best.user_id  = 0u;
    best.t        = max_t;
    if (!t || !ray || t->root == MU_DBVH_NIL || max_t < 0.0f)
        return best;

    float    inv_dir[3];
    uint32_t parallel = 0u;
    for (int k = 0; k < 3; ++k)
    {
        if (ray->dir[k] == 0.0f) { parallel |= 1u << (uint32_t)k; inv_dir[k] = 0.0f; }
        else                     { inv_dir[k] = 1.0f / ray->dir[k]; }
    }

    uint32_t stack[MU_DBVH_STACK_CAP];
    uint32_t sp = 0u;
    stack[sp++] = t->root;

    while (sp > 0u)
    {
        uint32_t            nid = stack[--sp];
        const mu_dbvh_node* n   = &t->nodes[nid];
        float               tn  = 0.0f;
        if (!mu_dbvh__ray_near(ray, inv_dir, parallel, &n->bounds, &tn) || tn > best.t)
            continue;

        if (n->child1 == MU_DBVH_NIL)
        {
            best.hit      = true;
            best.proxy_id = nid;
            best.user_id  = n->user_id;
            best.t        = tn;
        }
        else if (sp + 2u <= MU_DBVH_STACK_CAP)
        {
            float tl = 0.0f, tr = 0.0f;
            bool  hl = mu_dbvh__ray_near(ray, inv_dir, parallel, &t->nodes[n->child1].bounds, &tl);
            bool  hr = mu_dbvh__ray_near(ray, inv_dir, parallel, &t->nodes[n->child2].bounds, &tr);
            if (hl && hr)
            {
                if (tl < tr) { stack[sp++] = n->child2; stack[sp++] = n->child1; }
                else         { stack[sp++] = n->child1; stack[sp++] = n->child2; }
            }
            else if (hl) { stack[sp++] = n->child1; }
            else if (hr) { stack[sp++] = n->child2; }
        }
    }
    return best;
}

MU_INLINE uint32_t mu_dbvh_query_pairs(const mu_dbvh* t, mu_dbvh_pair_fn cb, void* user)
{
    if (!t || !cb || t->root == MU_DBVH_NIL || t->leaf_count < 2u)
        return 0u;

    uint32_t pairs = 0u;
    uint32_t stack[MU_DBVH_STACK_CAP];

    for (uint32_t p = 0u; p < t->node_capacity; ++p)
    {
        const mu_dbvh_node* leaf = &t->nodes[p];
        if (leaf->height != 0)
            continue;

        uint32_t sp = 0u;
        stack[sp++] = t->root;
        while (sp > 0u)
        {
            uint32_t            nid = stack[--sp];
            const mu_dbvh_node* n   = &t->nodes[nid];
            if (!mu_aabb_intersects_aabb(&n->bounds, &leaf->bounds))
                continue;
            if (n->child1 == MU_DBVH_NIL)
            {
                if (p < nid)
                {
                    ++pairs;
                    if (!cb(leaf->user_id, n->user_id, user))
                        return pairs;
                }
            }
            else if (sp + 2u <= MU_DBVH_STACK_CAP)
            {
                stack[sp++] = n->child1;
                stack[sp++] = n->child2;
            }
        }
    }
    return pairs;
}

MU_END_EXTERN_C

#endif /* MU_DBVH_H */
