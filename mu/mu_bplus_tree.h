#pragma once
#ifndef MU_BPLUS_TREE_H
#define MU_BPLUS_TREE_H

/*
 * mu_bplus_tree.h -- cache-friendly node-pool B+ tree (uint64_t key -> uint64_t val).
 *
 * Problem & insufficiency of existing containers:
 *   - mu_rb_tree chases one pointer per comparison (O(log2 N) dependent cache
 *     misses) and requires external per-node allocation.
 *   - mu_sorted_map keeps dense arrays fast to read but has O(N) shift cost
 *     on arbitrary inserts and deletes.
 *
 * Memory layout & design:
 *   - Contiguous 64-byte-aligned node pool allocated in bulk via
 *     MU_CACHE_ALIGNED_MALLOC (zero per-node malloc/free; supports external
 *     buffers via mu_bplus_tree_init_static).
 *   - Exact 256-byte (4 cache lines) mu_bplus_node layout:
 *       * 16B header: next/prev leaf cursor links (or freelist), key count, flag
 *       * 120B keys[15]   (14 max active keys + 1 temp slot for clean split)
 *       * 120B union { uint64_t vals[15]; uint32_t children[16]; }
 *   - Branching factor 8..15 keeps height <= 5 up to ~750k keys, fitting upper
 *     internal levels in L1/L2 cache. Leaf prev/next links enable sequential
 *     O(k) range scans without tree re-traversal.
 */

#include "mu_common.h"

MU_BEGIN_EXTERN_C

#define MU_BP_MAX_KEYS 14u
#define MU_BP_MIN_KEYS 7u
#define MU_BP_NIL      UINT32_MAX

typedef struct MU_ALIGN(64) mu_bplus_node
{
    uint32_t next;    /* Leaf next node idx, or freelist link when free */
    uint32_t prev;    /* Leaf prev node idx */
    uint16_t count;   /* Number of valid keys (0..MU_BP_MAX_KEYS) */
    uint8_t  is_leaf; /* 1 for leaf, 0 for internal */
    uint8_t  _pad;
    uint32_t _pad2;
    uint64_t keys[MU_BP_MAX_KEYS + 1u]; /* +1 temp slot during split */
    union
    {
        uint64_t vals[MU_BP_MAX_KEYS + 1u];
        uint32_t children[MU_BP_MAX_KEYS + 2u];
    } u;
} mu_bplus_node;

MU_STATIC_ASSERT(sizeof(mu_bplus_node) == 256u, "mu_bplus_node must be 256 bytes (4 cache lines)");

typedef struct mu_bplus_tree
{
    mu_bplus_node* nodes;
    uint32_t       capacity;
    uint32_t       used;      /* bump high-water mark inside nodes[] */
    uint32_t       free_head; /* intrusive freelist head */
    uint32_t       root;
    uint32_t       head_leaf; /* leftmost leaf for ordered iteration */
    uint32_t       tail_leaf; /* rightmost leaf */
    uint32_t       count;     /* number of stored key-value entries */
    uint8_t        height;    /* number of levels (1 when root is leaf) */
    uint8_t        owned;
} mu_bplus_tree;

typedef struct mu_bplus_cursor
{
    uint32_t node_idx;
    uint16_t slot;
} mu_bplus_cursor;

typedef bool (*mu_bplus_visit_fn)(uint64_t key, uint64_t value, void* user);

/* Branchless binary search: first index i in [0, count) where keys[i] >= key,
   or count if all keys < key. Reads <= 4 lines inside one node. */
MU_INLINE uint16_t mu_bp__lower_bound_key(const uint64_t* keys, uint16_t count, uint64_t key)
{
    uint16_t lo = 0u;
    uint16_t n  = count;
    while (n > 1u)
    {
        uint16_t half = (uint16_t)(n >> 1);
        uint16_t mid  = (uint16_t)(lo + half);
        lo = (keys[mid] < key) ? mid : lo;
        n  = (uint16_t)(n - half);
    }
    if (n == 1u && keys[lo] < key)
        lo = (uint16_t)(lo + 1u);
    return lo;
}

/* First child slot c such that separator keys are <= key cleanly:
   child c handles keys in [keys[c-1], keys[c]), so choose smallest c with key < keys[c]. */
MU_INLINE uint16_t mu_bp__child_slot(const uint64_t* keys, uint16_t count, uint64_t key)
{
    uint16_t lo = 0u;
    uint16_t n  = count;
    while (n > 1u)
    {
        uint16_t half = (uint16_t)(n >> 1);
        uint16_t mid  = (uint16_t)(lo + half);
        lo = (keys[mid] <= key) ? mid : lo;
        n  = (uint16_t)(n - half);
    }
    if (n == 1u && keys[lo] <= key)
        lo = (uint16_t)(lo + 1u);
    return lo;
}

MU_INLINE uint32_t mu_bp__alloc_node(mu_bplus_tree* t, uint8_t is_leaf)
{
    uint32_t idx;
    if (t->free_head != MU_BP_NIL)
    {
        idx          = t->free_head;
        t->free_head = t->nodes[idx].next;
    }
    else
    {
        if (t->used >= t->capacity)
        {
            if (!t->owned)
                return MU_BP_NIL;
            if (t->capacity > (UINT32_MAX / 2u))
                return MU_BP_NIL;
            uint32_t new_cap = (t->capacity == 0u) ? 64u : (t->capacity * 2u);
#if SIZE_MAX <= UINT32_MAX
            if ((size_t)new_cap > SIZE_MAX / sizeof(mu_bplus_node))
                return MU_BP_NIL;
#endif
            mu_bplus_node* next_nodes = (mu_bplus_node*)MU_CACHE_ALIGNED_MALLOC(
                (size_t)new_cap * sizeof(mu_bplus_node));
            if (!next_nodes)
                return MU_BP_NIL;
            if (t->nodes && t->used > 0u)
                MU_MEMCPY(next_nodes, t->nodes, (size_t)t->used * sizeof(mu_bplus_node));
            MU_CACHE_ALIGNED_FREE(t->nodes);
            t->nodes    = next_nodes;
            t->capacity = new_cap;
        }
        idx = t->used++;
    }

    mu_bplus_node* n = &t->nodes[idx];
    n->next    = MU_BP_NIL;
    n->prev    = MU_BP_NIL;
    n->count   = 0u;
    n->is_leaf = is_leaf;
    n->_pad    = 0u;
    n->_pad2   = 0u;
    return idx;
}

MU_INLINE void mu_bp__free_node(mu_bplus_tree* t, uint32_t idx)
{
    t->nodes[idx].next = t->free_head;
    t->free_head       = idx;
}

MU_INLINE bool mu_bplus_tree_init_with_capacity(mu_bplus_tree* t, uint32_t node_capacity)
{
    MU_ASSERT(t);
    MU_MEMSET(t, 0, sizeof(*t));
    uint32_t cap = (node_capacity < 16u) ? 16u : node_capacity;
#if SIZE_MAX <= UINT32_MAX
    if ((size_t)cap > SIZE_MAX / sizeof(mu_bplus_node))
        return false;
#endif
    t->nodes = (mu_bplus_node*)MU_CACHE_ALIGNED_MALLOC((size_t)cap * sizeof(mu_bplus_node));
    if (!t->nodes)
        return false;

    t->capacity  = cap;
    t->used      = 0u;
    t->free_head = MU_BP_NIL;
    t->owned     = 1u;
    t->root      = mu_bp__alloc_node(t, 1u);
    t->head_leaf = t->root;
    t->tail_leaf = t->root;
    t->count     = 0u;
    t->height    = 1u;
    return t->root != MU_BP_NIL;
}

MU_INLINE bool mu_bplus_tree_init(mu_bplus_tree* t)
{
    return mu_bplus_tree_init_with_capacity(t, 64u);
}

MU_INLINE bool mu_bplus_tree_init_static(mu_bplus_tree* t, mu_bplus_node* pool, uint32_t node_cap)
{
    MU_ASSERT(t);
    if (!pool || node_cap == 0u)
        return false;
    MU_MEMSET(t, 0, sizeof(*t));
    t->nodes     = pool;
    t->capacity  = node_cap;
    t->used      = 0u;
    t->free_head = MU_BP_NIL;
    t->owned     = 0u;
    t->root      = mu_bp__alloc_node(t, 1u);
    t->head_leaf = t->root;
    t->tail_leaf = t->root;
    t->count     = 0u;
    t->height    = 1u;
    return true;
}

MU_INLINE void mu_bplus_tree_destroy(mu_bplus_tree* t)
{
    if (!t)
        return;
    if (t->owned && t->nodes)
        MU_CACHE_ALIGNED_FREE(t->nodes);
    MU_MEMSET(t, 0, sizeof(*t));
}

MU_INLINE void mu_bplus_tree_clear(mu_bplus_tree* t)
{
    MU_ASSERT(t && t->nodes && t->capacity > 0u);
    t->used      = 0u;
    t->free_head = MU_BP_NIL;
    t->root      = mu_bp__alloc_node(t, 1u);
    t->head_leaf = t->root;
    t->tail_leaf = t->root;
    t->count     = 0u;
    t->height    = 1u;
}

MU_INLINE uint32_t mu_bplus_tree_count(const mu_bplus_tree* t)
{
    return t ? t->count : 0u;
}

MU_INLINE uint32_t mu_bp__find_leaf(const mu_bplus_tree* t, uint64_t key)
{
    uint32_t cur = t->root;
    while (cur != MU_BP_NIL && !t->nodes[cur].is_leaf)
    {
        const mu_bplus_node* n    = &t->nodes[cur];
        uint16_t             slot = mu_bp__child_slot(n->keys, n->count, key);
        uint32_t             nxt  = n->u.children[slot];
        MU_PREFETCH_READ(&t->nodes[nxt], 3);
        cur = nxt;
    }
    return cur;
}

MU_INLINE bool mu_bplus_tree_get(const mu_bplus_tree* t, uint64_t key, uint64_t* out_val)
{
    if (!t || t->count == 0u || !t->nodes)
        return false;

    uint32_t             leaf_idx = mu_bp__find_leaf(t, key);
    const mu_bplus_node* leaf     = &t->nodes[leaf_idx];
    uint16_t             pos      = mu_bp__lower_bound_key(leaf->keys, leaf->count, key);
    if (pos < leaf->count && leaf->keys[pos] == key)
    {
        if (out_val)
            *out_val = leaf->u.vals[pos];
        return true;
    }
    return false;
}

MU_INLINE bool mu_bplus_tree_lower_bound(const mu_bplus_tree* t, uint64_t key, mu_bplus_cursor* out)
{
    if (!t || !out || t->count == 0u || !t->nodes)
        return false;

    uint32_t             leaf_idx = mu_bp__find_leaf(t, key);
    const mu_bplus_node* leaf     = &t->nodes[leaf_idx];
    uint16_t             pos      = mu_bp__lower_bound_key(leaf->keys, leaf->count, key);
    if (pos >= leaf->count)
    {
        leaf_idx = leaf->next;
        pos      = 0u;
    }
    if (leaf_idx == MU_BP_NIL)
        return false;

    out->node_idx = leaf_idx;
    out->slot     = pos;
    return true;
}

MU_INLINE bool mu_bplus_tree_cursor_get(
    const mu_bplus_tree* t, const mu_bplus_cursor* c, uint64_t* out_key, uint64_t* out_val)
{
    if (!t || !c || c->node_idx == MU_BP_NIL)
        return false;
    const mu_bplus_node* n = &t->nodes[c->node_idx];
    if (c->slot >= n->count)
        return false;
    if (out_key) *out_key = n->keys[c->slot];
    if (out_val) *out_val = n->u.vals[c->slot];
    return true;
}

MU_INLINE bool mu_bplus_tree_cursor_next(const mu_bplus_tree* t, mu_bplus_cursor* c)
{
    if (!t || !c || c->node_idx == MU_BP_NIL)
        return false;
    const mu_bplus_node* n = &t->nodes[c->node_idx];
    if ((uint16_t)(c->slot + 1u) < n->count)
    {
        ++c->slot;
        return true;
    }
    if (n->next == MU_BP_NIL)
    {
        c->node_idx = MU_BP_NIL;
        c->slot     = 0u;
        return false;
    }
    c->node_idx = n->next;
    c->slot     = 0u;
    MU_PREFETCH_READ(&t->nodes[c->node_idx], 0);
    return t->nodes[c->node_idx].count > 0u;
}

/* Scans all entries with key in [min_key, max_key] sequentially via leaf links. */
MU_INLINE uint32_t mu_bplus_tree_range_for_each(
    const mu_bplus_tree* t, uint64_t min_key, uint64_t max_key, mu_bplus_visit_fn fn, void* user)
{
    if (!t || !fn || t->count == 0u || min_key > max_key)
        return 0u;

    mu_bplus_cursor cur;
    if (!mu_bplus_tree_lower_bound(t, min_key, &cur))
        return 0u;

    uint32_t visited = 0u;
    while (cur.node_idx != MU_BP_NIL)
    {
        const mu_bplus_node* leaf = &t->nodes[cur.node_idx];
        if (leaf->next != MU_BP_NIL)
            MU_PREFETCH_READ(&t->nodes[leaf->next], 0);
        for (uint16_t i = cur.slot; i < leaf->count; ++i)
        {
            uint64_t k = leaf->keys[i];
            if (k > max_key)
                return visited;
            ++visited;
            if (!fn(k, leaf->u.vals[i], user))
                return visited;
        }
        cur.node_idx = leaf->next;
        cur.slot     = 0u;
    }
    return visited;
}

typedef struct mu_bp__split
{
    uint8_t  did_split;
    uint64_t sep_key;
    uint32_t right_idx;
} mu_bp__split;

MU_INLINE bool mu_bp__insert_rec(
    mu_bplus_tree* t,
    uint32_t       node_idx,
    uint64_t       key,
    uint64_t       value,
    uint64_t*      out_prev,
    bool*          out_inserted,
    mu_bp__split*  out_split)
{
    out_split->did_split = 0u;

    if (t->nodes[node_idx].is_leaf)
    {
        mu_bplus_node* leaf = &t->nodes[node_idx];
        uint16_t       pos  = mu_bp__lower_bound_key(leaf->keys, leaf->count, key);
        if (pos < leaf->count && leaf->keys[pos] == key)
        {
            if (out_prev) *out_prev = leaf->u.vals[pos];
            leaf->u.vals[pos] = value;
            *out_inserted     = false;
            return true;
        }

        /* Shift right into spare +1 slot safely (count <= MU_BP_MAX_KEYS). */
        uint16_t n = leaf->count;
        for (uint16_t j = n; j > pos; --j)
        {
            leaf->keys[j]   = leaf->keys[j - 1u];
            leaf->u.vals[j] = leaf->u.vals[j - 1u];
        }
        leaf->keys[pos]   = key;
        leaf->u.vals[pos] = value;
        leaf->count       = (uint16_t)(n + 1u);
        *out_inserted     = true;
        ++t->count;

        if (leaf->count <= MU_BP_MAX_KEYS)
            return true;

        /* Leaf overflow (count == 15): split into 7 + 8. */
        uint32_t right_idx = mu_bp__alloc_node(t, 1u);
        if (right_idx == MU_BP_NIL)
        {
            /* Rollback insertion on OOM so state stays valid. */
            leaf = &t->nodes[node_idx];
            for (uint16_t j = pos; j + 1u < leaf->count; ++j)
            {
                leaf->keys[j]   = leaf->keys[j + 1u];
                leaf->u.vals[j] = leaf->u.vals[j + 1u];
            }
            --leaf->count;
            --t->count;
            *out_inserted = false;
            return false;
        }

        /* Re-fetch pointer in case pool reallocated inside alloc_node. */
        leaf               = &t->nodes[node_idx];
        mu_bplus_node* r   = &t->nodes[right_idx];
        uint16_t       mid = MU_BP_MIN_KEYS; /* 7 */
        uint16_t       rc  = (uint16_t)(leaf->count - mid);

        MU_MEMCPY(r->keys, leaf->keys + mid, (size_t)rc * sizeof(uint64_t));
        MU_MEMCPY(r->u.vals, leaf->u.vals + mid, (size_t)rc * sizeof(uint64_t));
        r->count    = rc;
        leaf->count = mid;

        r->next    = leaf->next;
        r->prev    = node_idx;
        leaf->next = right_idx;
        if (r->next != MU_BP_NIL)
            t->nodes[r->next].prev = right_idx;
        else
            t->tail_leaf = right_idx;

        out_split->did_split = 1u;
        out_split->sep_key   = r->keys[0];
        out_split->right_idx = right_idx;
        return true;
    }

    uint16_t slot = mu_bp__child_slot(t->nodes[node_idx].keys, t->nodes[node_idx].count, key);
    uint32_t ch   = t->nodes[node_idx].u.children[slot];

    mu_bp__split child_split;
    if (!mu_bp__insert_rec(t, ch, key, value, out_prev, out_inserted, &child_split))
        return false;

    if (!child_split.did_split)
        return true;

    mu_bplus_node* node = &t->nodes[node_idx];
    uint16_t       n    = node->count;
    for (uint16_t j = n; j > slot; --j)
    {
        node->keys[j]           = node->keys[j - 1u];
        node->u.children[j + 1u] = node->u.children[j];
    }
    node->keys[slot]           = child_split.sep_key;
    node->u.children[slot + 1u] = child_split.right_idx;
    node->count                = (uint16_t)(n + 1u);

    if (node->count <= MU_BP_MAX_KEYS)
        return true;

    uint32_t right_idx = mu_bp__alloc_node(t, 0u);
    if (right_idx == MU_BP_NIL)
    {
        /* Rare OOM during internal split: child already split and retains valid data,
           but tree cannot finish propagation cleanly -> reserve nodes beforehand when critical.
           Keep node valid without corrupting existing keys/children count (unreachable with headroom). */
        return false;
    }

    node               = &t->nodes[node_idx];
    mu_bplus_node* r   = &t->nodes[right_idx];
    uint16_t       mid = MU_BP_MIN_KEYS; /* 7 */
    uint64_t       up  = node->keys[mid];
    uint16_t       rc  = (uint16_t)(node->count - (mid + 1u)); /* 7 */

    MU_MEMCPY(r->keys, node->keys + mid + 1u, (size_t)rc * sizeof(uint64_t));
    MU_MEMCPY(r->u.children, node->u.children + mid + 1u, (size_t)(rc + 1u) * sizeof(uint32_t));
    r->count    = rc;
    node->count = mid;

    out_split->did_split = 1u;
    out_split->sep_key   = up;
    out_split->right_idx = right_idx;
    return true;
}

/* Returns true if inserted as NEW key, false if updated existing key OR OOM (check out_ok). */
MU_INLINE bool mu_bplus_tree_insert_ex(
    mu_bplus_tree* t, uint64_t key, uint64_t value, uint64_t* out_prev, bool* out_ok)
{
    MU_ASSERT(t && t->nodes);
    /* Ensure worst-case height + 1 headroom before recursion so internal splits never OOM mid-flight. */
    if (t->owned && t->free_head == MU_BP_NIL && t->used + (uint32_t)t->height + 2u > t->capacity)
    {
        uint32_t new_cap = (t->capacity <= UINT32_MAX / 2u) ? (t->capacity * 2u) : t->capacity;
        bool cap_ok = (new_cap > t->capacity);
#if SIZE_MAX <= UINT32_MAX
        if ((size_t)new_cap > SIZE_MAX / sizeof(mu_bplus_node))
            cap_ok = false;
#endif
        if (cap_ok)
        {
            mu_bplus_node* next_nodes = (mu_bplus_node*)MU_CACHE_ALIGNED_MALLOC(
                (size_t)new_cap * sizeof(mu_bplus_node));
            if (!next_nodes)
            {
                if (out_ok) *out_ok = false;
                return false;
            }
            MU_MEMCPY(next_nodes, t->nodes, (size_t)t->used * sizeof(mu_bplus_node));
            MU_CACHE_ALIGNED_FREE(t->nodes);
            t->nodes    = next_nodes;
            t->capacity = new_cap;
        }
    }

    bool         inserted = false;
    mu_bp__split split;
    if (!mu_bp__insert_rec(t, t->root, key, value, out_prev, &inserted, &split))
    {
        if (out_ok) *out_ok = false;
        return false;
    }

    if (split.did_split)
    {
        uint32_t new_root = mu_bp__alloc_node(t, 0u);
        if (new_root == MU_BP_NIL)
        {
            if (out_ok) *out_ok = false;
            return inserted;
        }
        mu_bplus_node* nr = &t->nodes[new_root];
        nr->count         = 1u;
        nr->keys[0]       = split.sep_key;
        nr->u.children[0] = t->root;
        nr->u.children[1] = split.right_idx;
        t->root           = new_root;
        ++t->height;
    }

    if (out_ok) *out_ok = true;
    return inserted;
}

MU_INLINE bool mu_bplus_tree_insert(mu_bplus_tree* t, uint64_t key, uint64_t value)
{
    bool ok = false;
    (void)mu_bplus_tree_insert_ex(t, key, value, NULL, &ok);
    return ok;
}

/* Rebalance child at parent->u.children[slot] after a removal made it < MU_BP_MIN_KEYS. */
MU_INLINE void mu_bp__rebalance_child(mu_bplus_tree* t, uint32_t parent_idx, uint16_t slot)
{
    mu_bplus_node* parent = &t->nodes[parent_idx];
    uint32_t       child_idx = parent->u.children[slot];
    mu_bplus_node* child     = &t->nodes[child_idx];

    if (child->count >= MU_BP_MIN_KEYS)
        return;

    /* 1. Try borrow from left sibling. */
    if (slot > 0u)
    {
        uint32_t       left_idx = parent->u.children[slot - 1u];
        mu_bplus_node* left     = &t->nodes[left_idx];
        if (left->count > MU_BP_MIN_KEYS)
        {
            if (child->is_leaf)
            {
                for (uint16_t j = child->count; j > 0u; --j)
                {
                    child->keys[j]   = child->keys[j - 1u];
                    child->u.vals[j] = child->u.vals[j - 1u];
                }
                --left->count;
                child->keys[0]   = left->keys[left->count];
                child->u.vals[0] = left->u.vals[left->count];
                ++child->count;
                parent->keys[slot - 1u] = child->keys[0];
            }
            else
            {
                for (uint16_t j = child->count; j > 0u; --j)
                    child->keys[j] = child->keys[j - 1u];
                for (uint16_t j = (uint16_t)(child->count + 1u); j > 0u; --j)
                    child->u.children[j] = child->u.children[j - 1u];
                --left->count;
                child->keys[0]          = parent->keys[slot - 1u];
                child->u.children[0]    = left->u.children[left->count + 1u];
                ++child->count;
                parent->keys[slot - 1u] = left->keys[left->count];
            }
            return;
        }
    }

    /* 2. Try borrow from right sibling. */
    if (slot < parent->count)
    {
        uint32_t       right_idx = parent->u.children[slot + 1u];
        mu_bplus_node* right     = &t->nodes[right_idx];
        if (right->count > MU_BP_MIN_KEYS)
        {
            if (child->is_leaf)
            {
                child->keys[child->count]   = right->keys[0];
                child->u.vals[child->count] = right->u.vals[0];
                ++child->count;
                --right->count;
                for (uint16_t j = 0u; j < right->count; ++j)
                {
                    right->keys[j]   = right->keys[j + 1u];
                    right->u.vals[j] = right->u.vals[j + 1u];
                }
                parent->keys[slot] = right->keys[0];
            }
            else
            {
                child->keys[child->count]                = parent->keys[slot];
                child->u.children[child->count + 1u]     = right->u.children[0];
                ++child->count;
                parent->keys[slot] = right->keys[0];
                --right->count;
                for (uint16_t j = 0u; j < right->count; ++j)
                    right->keys[j] = right->keys[j + 1u];
                for (uint16_t j = 0u; j <= right->count; ++j)
                    right->u.children[j] = right->u.children[j + 1u];
            }
            return;
        }
    }

    /* 3. Merge into left sibling if slot > 0, else merge right sibling into child. */
    uint16_t merge_slot = (slot > 0u) ? (uint16_t)(slot - 1u) : slot;
    uint32_t l_idx      = parent->u.children[merge_slot];
    uint32_t r_idx      = parent->u.children[merge_slot + 1u];
    mu_bplus_node* l    = &t->nodes[l_idx];
    mu_bplus_node* r    = &t->nodes[r_idx];

    if (l->is_leaf)
    {
        MU_MEMCPY(l->keys + l->count, r->keys, (size_t)r->count * sizeof(uint64_t));
        MU_MEMCPY(l->u.vals + l->count, r->u.vals, (size_t)r->count * sizeof(uint64_t));
        l->count = (uint16_t)(l->count + r->count);
        l->next  = r->next;
        if (r->next != MU_BP_NIL)
            t->nodes[r->next].prev = l_idx;
        else
            t->tail_leaf = l_idx;
    }
    else
    {
        l->keys[l->count] = parent->keys[merge_slot];
        MU_MEMCPY(l->keys + l->count + 1u, r->keys, (size_t)r->count * sizeof(uint64_t));
        MU_MEMCPY(l->u.children + l->count + 1u, r->u.children,
                  (size_t)(r->count + 1u) * sizeof(uint32_t));
        l->count = (uint16_t)(l->count + 1u + r->count);
    }

    mu_bp__free_node(t, r_idx);
    --parent->count;
    for (uint16_t j = merge_slot; j < parent->count; ++j)
    {
        parent->keys[j]           = parent->keys[j + 1u];
        parent->u.children[j + 1u] = parent->u.children[j + 2u];
    }
}

MU_INLINE bool mu_bp__remove_rec(
    mu_bplus_tree* t, uint32_t node_idx, uint64_t key, uint64_t* out_removed_val)
{
    mu_bplus_node* node = &t->nodes[node_idx];
    if (node->is_leaf)
    {
        uint16_t pos = mu_bp__lower_bound_key(node->keys, node->count, key);
        if (pos >= node->count || node->keys[pos] != key)
            return false;

        if (out_removed_val)
            *out_removed_val = node->u.vals[pos];

        --node->count;
        for (uint16_t j = pos; j < node->count; ++j)
        {
            node->keys[j]   = node->keys[j + 1u];
            node->u.vals[j] = node->u.vals[j + 1u];
        }
        --t->count;
        return true;
    }

    uint16_t slot = mu_bp__child_slot(node->keys, node->count, key);
    uint32_t ch   = node->u.children[slot];
    if (!mu_bp__remove_rec(t, ch, key, out_removed_val))
        return false;

    if (t->nodes[ch].count < MU_BP_MIN_KEYS)
        mu_bp__rebalance_child(t, node_idx, slot);
    return true;
}

MU_INLINE bool mu_bplus_tree_remove(mu_bplus_tree* t, uint64_t key, uint64_t* out_removed_val)
{
    if (!t || t->count == 0u || !t->nodes)
        return false;

    if (!mu_bp__remove_rec(t, t->root, key, out_removed_val))
        return false;

    mu_bplus_node* r = &t->nodes[t->root];
    if (!r->is_leaf && r->count == 0u)
    {
        uint32_t old_root = t->root;
        t->root           = r->u.children[0];
        --t->height;
        mu_bp__free_node(t, old_root);
    }
    return true;
}

MU_END_EXTERN_C

#endif /* MU_BPLUS_TREE_H */
