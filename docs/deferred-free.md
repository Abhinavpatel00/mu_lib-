# `mu_deferred_free.h` — keyed retirement queue

A single circular FIFO of `{ retire_value, ptr }` entries. The caller chooses a
monotonic key (GPU timeline value, frame counter, job completion counter, ...);
`reap(completed)` releases entries whose key is `<= completed`. Pushes never
allocate; growth happens only at a safe point through `reserve`.

```c
#include "mu.h"

static void release_buffer(void* ptr, void* user)
{
    mu_vk_ctx* ctx = (mu_vk_ctx*)user;
    retire_record* rec = (retire_record*)ptr;
    vmaDestroyBuffer(ctx->vma, rec->buffer, rec->alloc);
    retire_record_free(ctx, rec);
}

mu_deferred_free retired;
mu_deferred_free_init(&retired, 1024, release_buffer, ctx);

/* GPU path: retire after the current frame's timeline value (42). */
mu_deferred_free_push(&retired, frame.timeline_value, rec);

/* CPU path: free after three frame ticks. */
mu_deferred_free_push_after(&retired, frame_counter, 3, ptr);

/* once per tick, after reading the completion clock */
mu_deferred_free_reap(&retired, completed_value);

/* shutdown */
mu_deferred_free_destroy(&retired);
```

## Layout

```
entries: [ k=40 ][ k=40 ][ k=42 ][ k=45 ][ free ][ free ]
              ^head                     ^tail
```

- `push(q, key, ptr)` appends at `tail`; keys must be non-decreasing so the
  ring stays sorted by retire value. Equal keys are allowed. A key smaller than
  the live tail key asserts in debug and is rejected (`false`) in release.
- `reap(q, completed)` pops from `head` while `head.key <= completed` and stops
  at the first entry still in flight. FIFO order is preserved across
  wraparound and `reserve` growth.
- After the queue is empty (`reap` reaps everything or `drain`), any key may
  start a new run.
- Each entry is `{ uint64_t retire_value; void* ptr; }` (16 bytes on 64-bit).

## API

```c
typedef void (*mu_deferred_free_fn)(void* ptr, void* user);
typedef struct mu_deferred_free_entry {
    uint64_t retire_value;
    void*    ptr;
} mu_deferred_free_entry;

typedef struct mu_deferred_free {
    mu_deferred_free_entry* entries;
    mu_deferred_free_fn     free_fn;
    void*                   user;
    uint32_t                capacity, head, tail, count;
} mu_deferred_free;

bool     mu_deferred_free_init(mu_deferred_free* q, uint32_t capacity,
                               mu_deferred_free_fn free_fn, void* user);
bool     mu_deferred_free_reserve(mu_deferred_free* q, uint32_t capacity);
bool     mu_deferred_free_push(mu_deferred_free* q, uint64_t retire_value, void* ptr);
bool     mu_deferred_free_push_after(mu_deferred_free* q, uint64_t current,
                                     uint32_t delay, void* ptr);
uint32_t mu_deferred_free_reap(mu_deferred_free* q, uint64_t completed_value);
uint32_t mu_deferred_free_pending(const mu_deferred_free* q);
void     mu_deferred_free_drain(mu_deferred_free* q);
void     mu_deferred_free_destroy(mu_deferred_free* q);
```

- `free_fn == NULL` means `MU_FREE(ptr)`.
- `push` rejects `NULL` pointers and a full ring (`false`), leaving the queue
  unchanged. It never allocates.
- `push_after(q, current, delay, ptr)` is `push(q, current + delay, ptr)` with
  an explicit overflow check: if `current + delay` would wrap `uint64_t` it
  returns `false` without pushing.
- `reap` returns the number of released entries. An entry is removed from the
  ring before its callback runs, so a callback may push new entries; it must
  not `reserve`, `drain`, `destroy`, or re-`init` the same queue reentrantly.
- `reserve` grows to at least `capacity`. It allocates a new array, copies the
  live entries in FIFO order into a linearized ring (`head = 0`), and frees the
  old array. It returns `true` as a no-op when the existing capacity is enough.
  Call it at a safe point (frame boundary/load), never from the hot push path.
- `drain` releases everything in FIFO order, keeps the allocation and capacity,
  and resets the queue to empty.
- `destroy` drains, frees the entry array, and leaves a zeroed queue safe to
  destroy again. `init` with `capacity == 0` returns `false` and leaves a safe
  zeroed queue.
- `pending` reports the number of live entries.

## Complexity and failure behaviour

| Operation | Cost |
|---|---|
| `push` / `push_after` | O(1), no allocation, one monotonic-key check |
| `reap` | O(entries released); O(1) when head is still in flight |
| `pending` | O(1) |
| `reserve` | O(count) copy + one allocation; no-op when capacity is enough |
| `drain` / `destroy` | O(pending entries) + optional free |

`init` and `reserve` return `false` on allocation failure or size overflow,
leaving the queue unchanged. A failed `push` leaves the object untouched;
nothing is silently dropped.

## Threading

The queue is **not internally synchronised**. Typical patterns:

- one producer thread pushes, the frame boundary/consumer reaps;
- or guard it with an external lock if producers are multiple threads.

For a lock-free single-producer/single-consumer handoff, use `mu_spsc_queue.h`
and drain completed messages into this queue at the safe point.

## Design notes (rejected alternatives)

- **Frame-bucket ring (previous API).** Frame count is not tied to actual GPU
  or job completion, cannot express arbitrary completion keys, and over-retains
  or frees unsafely when GPU lag/multiple submits differ from frame count.
- **Separate `mu_retire_queue` container.** Two deferred-free concepts with the
  same callback/drain/growth semantics; prefer one canonical `mu` container.
- **Dual-mode additive struct.** Leaves dead frame-mode fields and branches in
  every keyed operation; a breaking keyed redesign is smaller and clearer.
- **Heap allocation per push (closure).** Violates the no-allocation hot path
  and adds an OOM path inside a void destroy operation; payload ownership stays
  with the caller's preallocated record/token pool.
- **Sorted insertion / heap for arbitrary order.** The monotonic key contract
  makes FIFO O(1) and matches timelines/frame/job counters; out-of-order keys
  are rejected (debug assert, release `false`).
- **Layer-local private ring.** Duplicates a generic container and breaks the
  "prefer `mu`" rule; keeping it in `mu_lib` makes it reusable outside `mu_vk`.
