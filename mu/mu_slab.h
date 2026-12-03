#pragma once
#ifndef MU_SLAB_H
#define MU_SLAB_H

#include "mu_common.h"
#include "mu_sync.h"

/* ---------------------------------------------------------------------------
 * mu_slab -- fixed-size block allocator with per-thread free lists.
 *
 * WHY
 * ---
 * A general-purpose malloc pays for size classes, locks and metadata on every
 * allocation. Game/engine code usually has a handful of hot object sizes
 * (nodes, components, command packets) that live, die and are recycled in
 * bulk. A slab serves those without a general heap call per object.
 *
 * LAYOUT
 * ------
 * A parent owns pages and the global free list:
 *
 *     mu_slab_parent
 *       pages      -> [ page | item 0 | item 1 | ... | item N-1 ]
 *                         |
 *                         +-> next page
 *
 *       free_list  -> item -> item -> ...
 *
 * A child (normally one per thread) caches a batch of free items locally, so
 * the hot alloc/free path never touches the parent lock:
 *
 *     mu_slab_child
 *       free_list -> item -> item -> ...
 *
 * Every item starts with a 16-byte header. The user pointer is immediately
 * after it, so a user object is aligned to 16 bytes as long as the page base
 * is. The header's `next` link is the only metadata needed while free.
 *
 * THREADING
 * ---------
 *   - A `mu_slab_child` is NOT thread-safe: one thread at a time per child.
 *   - Different children are independent; they only meet under the parent
 *     spinlock when refilling or being destroyed.
 *   - `mu_slab_free_shared()` may be called from any thread for an object
 *     with no child (IO thread, deferred cleanup, teardown).
 *   - `mu_slab_parent_destroy()` must not race with any child.
 *
 * CONTRACT
 * --------
 *   - `elem_size` and `items_per_page` are fixed at parent init.
 *   - Do not free the same object twice.
 *   - Destroy children before the parent.
 *   - This allocator does not track which child owns a block. Freeing a block
 *     from a different child is fine as long as neither child is accessed
 *     concurrently by two threads.
 * --------------------------------------------------------------------------- */

#define MU_SLAB_ALIGNMENT 16u

typedef struct mu_slab_element
{
    struct mu_slab_element* next;
    uint64_t                _pad; /* keep at least 16-byte header size */
} mu_slab_element;

typedef struct mu_slab_page
{
    void*                raw;  /* original malloc pointer (page may be aligned up) */
    struct mu_slab_page* next;
} mu_slab_page;

typedef struct mu_slab_parent
{
    /* Cold configuration (read-only after init) */
    size_t           elem_size;
    size_t           item_size;      /* payload_offset + elem_size, rounded to alignment */
    size_t           alignment;
    size_t           page_header;
    size_t           payload_offset;
    uint32_t         items_per_page;

    /* Hot parent freelist & page ownership (under lock) */
    MU_ALIGN(MU_CACHE_LINE_SIZE) mu_spinlock lock;
    mu_slab_element* free_list;
    mu_slab_page*    pages;

    /* Lock-free remote-free MPSC head on its own cache line (0 lock contention) */
    MU_ALIGN(MU_CACHE_LINE_SIZE) mu_atomicptr_t remote_free;
    uint8_t          _pad_remote[MU_CACHE_LINE_SIZE - sizeof(mu_atomicptr_t)];
} mu_slab_parent;

/* Cache-line aligned & padded so arrays of per-thread children never false-share */
typedef struct MU_ALIGN(MU_CACHE_LINE_SIZE) mu_slab_child
{
    mu_slab_element* free_list;
    uint32_t         local_count;
    uint32_t         batch;
    uint32_t         payload_offset;
    uint32_t         _pad;
    mu_slab_parent*  parent;
} mu_slab_child;

MU_INLINE size_t mu_slab__align_up_n(size_t x, size_t align)
{
    return (x + (align - 1u)) & ~(align - 1u);
}

MU_INLINE bool mu_slab_parent_init_aligned(mu_slab_parent* parent, size_t elem_size,
                                           uint32_t items_per_page, size_t alignment)
{
    size_t eff_align;
    size_t payload_off;
    size_t item_size;

    if (!parent || elem_size == 0 || items_per_page == 0)
        return false;

    eff_align = (alignment == 0u) ? MU_SLAB_ALIGNMENT : alignment;
    if ((eff_align & (eff_align - 1u)) != 0u)
        return false;
    if (eff_align < MU_SLAB_ALIGNMENT)
        eff_align = MU_SLAB_ALIGNMENT;

    if (sizeof(mu_slab_element) > (size_t)-1 - (eff_align - 1u))
        return false;
    payload_off = mu_slab__align_up_n(sizeof(mu_slab_element), eff_align);

    if (elem_size > (size_t)-1 - payload_off - (eff_align - 1u))
        return false;
    item_size = mu_slab__align_up_n(payload_off + elem_size, eff_align);
    if (item_size < elem_size)
        return false;

    parent->elem_size      = elem_size;
    parent->item_size      = item_size;
    parent->alignment      = eff_align;
    parent->page_header    = mu_slab__align_up_n(sizeof(mu_slab_page), eff_align);
    parent->payload_offset = payload_off;
    parent->items_per_page = items_per_page;

    mu_spinlock_init(&parent->lock);
    parent->free_list      = NULL;
    parent->pages          = NULL;
    mu_atomicptr_init(&parent->remote_free, NULL);
    return true;
}

MU_INLINE bool mu_slab_parent_init(mu_slab_parent* parent, size_t elem_size,
                                   uint32_t items_per_page)
{
    return mu_slab_parent_init_aligned(parent, elem_size, items_per_page, MU_SLAB_ALIGNMENT);
}

MU_INLINE mu_slab_page* mu_slab__add_page(mu_slab_parent* parent)
{
    size_t align  = parent->alignment ? parent->alignment : MU_SLAB_ALIGNMENT;
    size_t header = parent->page_header;
    size_t count  = (size_t)parent->items_per_page;
    size_t bytes;
    void* raw;
    mu_slab_page* page;
    uint8_t* item_base;
    uint32_t i;

    if (count > ((size_t)-1 - (align - 1u) - header) / parent->item_size)
        return NULL;

    /* Extra alignment slack aligns both the page header and every payload slot. */
    bytes = (align - 1u) + header + count * parent->item_size;
    raw = MU_MALLOC(bytes);
    if (!raw)
        return NULL;

    page = (mu_slab_page*)(((uintptr_t)raw + (uintptr_t)(align - 1u))
                           & ~(uintptr_t)(align - 1u));
    page->raw  = raw;
    page->next = parent->pages;
    parent->pages = page;

    item_base = (uint8_t*)page + header;
    for (i = 0; i < parent->items_per_page; ++i)
    {
        mu_slab_element* item =
            (mu_slab_element*)(item_base + (size_t)i * parent->item_size);
        item->next = parent->free_list;
        parent->free_list = item;
    }

    return page;
}

MU_INLINE void mu_slab_parent_destroy(mu_slab_parent* parent)
{
    mu_slab_page* page;

    if (!parent)
        return;

    page = parent->pages;
    while (page)
    {
        mu_slab_page* next = page->next;
        MU_FREE(page->raw);
        page = next;
    }

    parent->free_list      = NULL;
    parent->pages          = NULL;
    mu_atomicptr_init(&parent->remote_free, NULL);
    parent->elem_size      = 0;
    parent->item_size      = 0;
    parent->alignment      = 0;
    parent->page_header    = 0;
    parent->payload_offset = 0;
    parent->items_per_page = 0;
}

MU_INLINE bool mu_slab_child_init_batch(mu_slab_child* child, mu_slab_parent* parent,
                                        uint32_t batch)
{
    if (!child || !parent || parent->item_size == 0)
        return false;

    child->parent         = parent;
    child->free_list      = NULL;
    child->local_count    = 0;
    child->payload_offset = (uint32_t)parent->payload_offset;
    child->_pad           = 0;
    child->batch          = batch ? batch : parent->items_per_page;

    if (child->batch > parent->items_per_page)
        child->batch = parent->items_per_page;

    return true;
}

MU_INLINE bool mu_slab_child_init(mu_slab_child* child, mu_slab_parent* parent)
{
    return mu_slab_child_init_batch(child, parent, 16u);
}

/* Lock-free MPSC push of a pre-linked list [head .. tail] onto parent->remote_free.
 * ABA-safe because concurrent callers only push; draining uses atomic exchange(NULL). */
MU_INLINE void mu_slab__push_remote_chain(mu_slab_parent* parent,
                                          mu_slab_element* head,
                                          mu_slab_element* tail)
{
    void* expected = mu_atomicptr_load_relaxed(&parent->remote_free);
    do
    {
        tail->next = (mu_slab_element*)expected;
    } while (!mu_atomicptr_compare_exchange(&parent->remote_free, &expected, head));
}

MU_INLINE bool mu_slab__child_refill(mu_slab_child* child)
{
    mu_slab_parent* parent = child->parent;
    uint32_t want;

    mu_spinlock_lock(&parent->lock);

    if (!parent->free_list)
    {
        mu_slab_element* drained =
            (mu_slab_element*)mu_atomicptr_exchange(&parent->remote_free, NULL);
        if (drained)
            parent->free_list = drained;
        else if (!mu_slab__add_page(parent))
        {
            mu_spinlock_unlock(&parent->lock);
            return false;
        }
    }

    want = child->batch;
    while (want > 0u)
    {
        mu_slab_element* item;
        if (!parent->free_list)
        {
            mu_slab_element* drained =
                (mu_slab_element*)mu_atomicptr_exchange(&parent->remote_free, NULL);
            if (!drained)
                break;
            parent->free_list = drained;
        }
        item = parent->free_list;
        parent->free_list = item->next;
        item->next = child->free_list;
        child->free_list = item;
        ++child->local_count;
        --want;
    }

    mu_spinlock_unlock(&parent->lock);
    return child->free_list != NULL;
}

MU_INLINE void* mu_slab_alloc(mu_slab_child* child)
{
    mu_slab_element* item;

    if (!child || !child->parent)
        return NULL;

    if (!child->free_list && !mu_slab__child_refill(child))
        return NULL;

    item = child->free_list;
    child->free_list = item->next;
    --child->local_count;
    item->next = NULL;

    return (uint8_t*)item + child->payload_offset;
}

MU_INLINE void* mu_slab_zalloc(mu_slab_child* child)
{
    void* ptr = mu_slab_alloc(child);
    if (ptr)
        MU_MEMSET(ptr, 0, child->parent->elem_size);
    return ptr;
}

/* Free through a child. When local cache exceeds 2 * batch (hysteresis), flush
   `batch` surplus elements locklessly back to parent->remote_free so one thread
   cannot starve other threads. */
MU_INLINE void mu_slab_free(mu_slab_child* child, void* ptr)
{
    mu_slab_element* item;

    if (!child || !child->parent || !ptr)
        return;

    item = (mu_slab_element*)((uint8_t*)ptr - child->payload_offset);
    item->next = child->free_list;
    child->free_list = item;
    ++child->local_count;

    if (MU_UNLIKELY(child->batch > 0u &&
                    child->local_count > child->batch &&
                    (child->local_count - child->batch) > child->batch))
    {
        mu_slab_element* flush_head = child->free_list;
        mu_slab_element* flush_tail = flush_head;
        uint32_t take = child->batch;
        uint32_t i;

        for (i = 1u; i < take && flush_tail->next; ++i)
            flush_tail = flush_tail->next;

        child->free_list = flush_tail->next;
        child->local_count -= i;
        mu_slab__push_remote_chain(child->parent, flush_head, flush_tail);
    }
}

/* Lock-free MPSC free path for objects freed from another thread or without an owning child. */
MU_INLINE void mu_slab_free_shared(mu_slab_parent* parent, void* ptr)
{
    mu_slab_element* item;

    if (!parent || !ptr)
        return;

    item = (mu_slab_element*)((uint8_t*)ptr - parent->payload_offset);
    mu_slab__push_remote_chain(parent, item, item);
}

/* Return this child's cached blocks locklessly to the parent. */
MU_INLINE void mu_slab_child_destroy(mu_slab_child* child)
{
    mu_slab_parent* parent;

    if (!child || !child->parent)
        return;

    parent = child->parent;

    if (child->free_list)
    {
        mu_slab_element* tail = child->free_list;
        while (tail->next)
            tail = tail->next;

        mu_slab__push_remote_chain(parent, child->free_list, tail);
    }

    child->free_list      = NULL;
    child->local_count    = 0;
    child->payload_offset = 0;
    child->parent         = NULL;
}

#endif /* MU_SLAB_H */
