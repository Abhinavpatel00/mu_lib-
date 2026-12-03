# What a game still needs from `mu`

A survey done the way the rest of this repo is done: **a gap is only a gap if
`grep` says the code is not there, a game needs it every day, and there is a
gate that could prove the result.** This is the list I would work down if the
target is shipping a game rather than growing a library.

Status of the evidence: `146` headers under `mu/` (plus `mu.h`), `43` docs in `docs/`, checked against `mu.h` and `docs/README.md`. What follows
is measured against *that* tree, not against a general idea of a game engine.

---

## 1. The gap table

| game subsystem | closest thing in the tree | what is actually missing | verdict |
| --- | --- | --- | --- |
| **save / load / replay** | **`mu_save.h` — shipped** (chunks, CRC32C, migration ladder, atomic write) + `mu/ai/mu_replay.h` | frame/input record-replay wiring in `mu_input.h` | **partial (core shipped)** | |
| **input** | **`mu/mu_input.h` — core shipped** ([input.md](input.md): device state, ordered timestamped events, tap latch, actions-as-data maps, per-axis deadzones, stateless repeat, GLFW adapter) | chord resolution, buffer / coyote windows in ticks, record/replay of the event ring | **partial (core shipped)** |
| **camera** | **`mu/mu_camera.h` — shipped** (in `mu.h`) | — | **shipped** |
| **geometry queries** | **`mu/mu_geom.h`, `mu/mu_geom_extra.h`, `mu/mu_ccd.h` — shipped** ([spatial.md](spatial.md), [ccd.md](ccd.md)) | — | **shipped** |
| **sequencing** | **`mu/mu_timeline.h` — shipped** (in `mu.h`) | — | **shipped** |
| **audio** | **`mu/mu_audio.h` — first pass shipped** (miniaudio device, fixed voice pool, SoA loops/one-shots, per-voice fades, voice groups, buses, gain/pan/pitch, owned PCM + whole-file decode, async-safe unload) | no bus/master ramps, priority stealing, streaming music, spatial attenuation/effects, end events, sample-accurate scheduling; needs target-platform/device and load testing | **partial; production hardening ongoing** |
| **animation** | `mu_math` quaternion `slerp`/`nlerp`, 3×4 skinning matrices | no clips, channels, blend spaces, state machine, additive layers, root motion, event markers | **gap (large)** |
| **text / fonts** | `mu_text_editor.h`, `mu_loom.h` (editing, not rendering) | no glyph atlas, no layout, no kerning, no text shaping | gap |
| **assets** | `mu_files.h` (atomic write, mmap read), `mu_mmap_store.h` (rw/CoW mmap + sync + madvise + checksum header), `mu_handle_pool.h` (generational handle registry + quarantine), `mu_intern.h`, `mu_bulk_storage.h`, `mu_id_pool.h`, `mu_id_alloc.h`, `mu_dag.h` | async streaming task integration, asset hot-reload watcher | **partial (core primitives shipped)** |
| **netcode / rollback** | `mu_bitserial.h`, `mu_spsc_queue.h`, `mu_sync.h`, `mu_fixed.h`, `mu/ai/mu_replay.h` | no snapshot ring (`mu_rollback.h` unshipped), input history, rollback loop, delta encoding | gap (large) |
| **particles** | **`mu/mu_particles.h` — shipped** (in `mu.h`) | — | **shipped** |
| **tilemap** | **`mu/mu_grid.h` — shipped** (chunked tile container in `mu.h`); `mu_roguelike.h` grids | autotiling, chunk streaming | **partial (core shipped)** |
| **behaviour** | **`mu/ai/mu_behavior.h`, `mu_utility.h`, `mu_steering.h`, `mu_goap.h`, `mu_htn.h`, `mu_blackboard.h` — shipped** ([ai.md](ai.md)) | — | **shipped** |
| **profiling** | `mu_perf.h` (`rdtsc`/`rdtsc_fenced`), `mu_profile.h`/`mu_profile.c` (`MU_TIMER` TLS hash + `MU_TRACE_SCOPE` timeline ring & Chrome JSON export), `mu_stats.h`, `mu_bench.h` | ETW/eBPF OS kernel callstack sampler outside scope | **shipped** |
| **entities / hierarchy** | `mu_ecs.h` (generations, flat & 1024-entry paged pools, 64B-aligned SoA archetype tables, transform hierarchy) | multi-threaded hierarchy propagation, archetype edge transition cache | **partial (core & SoA archetypes shipped)** |
| **paths / grids / FOV** | `mu_roguelike.h`: A*, Dijkstra, FOV, schedulers, WFC in `mu_wfc.h` | already good | fine |
| **randomness** | `mu_pcg.h`, `mu_rand.h`, `mu_hash_table.h` | deterministic, seedable, jumpable | fine |
| **determinism primitives** | `mu_fixed.h` (integer trig), `mu_time.h` (steady clock) | the *substrate* for replay exists; the *system* does not | fine as substrate |

The pattern: **saving (`mu_save.h`), block/integer compression (`mu_compress.h`), camera (`mu_camera.h`), static & dynamic geometry queries (`mu_geom.h`/`mu_ccd.h`/`mu_dbvh.h`), sequencing (`mu_timeline.h`), profiling (`mu_profile.c` + Chrome JSON trace), and AI (`mu/ai/`) are shipped**, while **input ergonomics (`mu_input.h` chords/buffers), audio hardening (`mu_audio.h`), animation, text/fonts, async asset streaming, and rollback (`mu_rollback.h` unshipped)** remain the primary game-level gaps.

---

## 2. The five I would build, in order

### 1. `mu_save.h` — versioned chunks, atomic files, replay (**shipped**)

> **Status:** shipped (`mu/mu_save.h`, doc: [save.md](save.md)). Pre-shipped context below kept for design reference; `mu_bitserial.h` still underlies bit-packed payloads while `mu/ai/mu_replay.h` + `mu_input.h` cover replay integration.

*Shape:*

```c
mu_save_writer w; mu_save_begin(&w, buf, len, MAGIC, 3 /* version */);
mu_save_chunk_begin(&w, MU_SAVE_MAP, 1);
    mu_save_u32(&w, w_grid); mu_save_u32(&w, h_grid);
    mu_save_bytes(&w, tiles, w_grid * h_grid);
mu_save_chunk_end(&w);
mu_save_commit(&w);              /* directory, CRC32C, footer */

mu_save_reader r;                /* tolerant: unknown chunk ids are SKIPPED,  */
                                 /* which is what makes old saves load in a     */
                                 /* new binary at all                           */
if (mu_save_open(&r, buf, len, MAGIC) != MU_SAVE_OK) { /* clean failure */ }
while (mu_save_next(&r)) { ... }
```

*Hard parts worth doing properly:* a chunk directory so a reader can skip
data it does not understand (this is the whole reason old saves keep working);
per-chunk CRC so a corrupt region is reported instead of decoded; **migration
as a chain** (`v3 reader` upgrades a v1 chunk by running v1→v2→v3, each step
gated separately); and an atomic write (temp file → `fsync` → `rename`) so a
crash mid-save cannot eat the previous save, plus an alternating A/B pair so
even the rename cannot.

*Gate (and this one is objectively testable in a way most headers are not):*
round-trip every chunk type; **truncate the save at every byte offset and
require a clean `MU_SAVE_ERR_TRUNCATED`, never a crash or a half-loaded
state**; flip every bit in the payload and require detection; run the
migration chain from each historical version; and a property test that a save
written by the *last* version and read by the *current* one produces identical
state.

*Bench:* bytes/second for write and read against a naive `fwrite`-per-field
baseline, plus a comparison of "CRC32C with SSE4.2" vs the table version (the
library's first hardware-accelerated checksum, so it needs a scalar fallback
that matches bit for bit).

### 2. `mu_input.h` — actions, buffering, chords

> **Status:** the core shipped (`mu/mu_input.h`, doc: [input.md](input.md)) —
> device state, ordered timestamped events, tap latch, actions-as-data maps,
> per-axis deadzones, stateless repeat, plus the GLFW adapter in
> `demos/common/`. Still open from the sketch below: chord resolution, buffer /
> coyote windows in ticks, and record/replay of the event ring.

*Gap:* nothing. Every game writes this badly, and the parts that make a game
*feel* good (buffer windows, coyote time, chords) are exactly the parts that
get left out.

*Shape:* a device state (raw), an action map (binding + deadzone per action),
and a **per-tick sampler** producing an immutable `mu_input_frame` that the
game reads for the whole tick — which is also what makes replay possible.

```c
mu_input_map map; mu_input_map_init(&map);
mu_input_bind_action(&map, ACT_JUMP, MU_INPUT_KEY_SPACE);
mu_input_bind_pad_axis(&map, ACT_MOVE_X, 0, MU_INPUT_AXIS_LEFT_X, MU_INPUT_DZ_RADIAL);
mu_input_frame f; mu_input_sample(&map, &devices, tick_dt, &f);
if (mu_input_pressed(&f, ACT_JUMP)) ...
if (mu_input_buffered(&f, ACT_JUMP, 0.12f)) ...   /* pressed within 120 ms  */
```

*Hard parts:* deadzone shapes worth having (radial, axial, and the sloped
`min + (1-min)*t^2` that keeps slow movement controllable); buffer windows and
their expiry in **ticks, not seconds**, so it replays; chord detection with a
resolution window; and *press/release ordering* within a tick — the "was down,
is down, went up and down again" case that naive `is_down` sampling loses.

*Gate:* synthetic device event streams → assert the sampled frame invariants
(pressed ⊆ down, edge counts, buffer expiry exactly at the tick boundary);
a **replay test**: record a raw event stream with tick timestamps, replay it
through the sampler, require bit-identical `mu_input_frame` sequences.

*Bench:* per-tick sampling cost vs per-device naive polling, and the buffered
query cost (should be O(1) per action, not a scan over history).

### 3. `mu_camera.h` + geometry queries in `mu_geom.h` (**shipped**)

> **Status:** shipped (`mu/mu_camera.h` and `mu/mu_geom.h` in `mu.h`; doc: [spatial.md](spatial.md)). Design spec kept below:

*Camera:* deadzone (a rectangle/ellipse the target can move inside without the
camera moving), velocity **lookahead** with a cap, exact critically-damped
smoothing (the closed-form discrete spring — frame-rate independent, unlike
`x += (target-x)*k*dt`), trauma-based shake (`trauma^2`, decaying, driven by
`mu_noise` so it is deterministic and replayable), bounds clamping, zoom, and
`mu_camera_view_proj()` feeding `mu_frustum_from_view_proj`.

*Geometry:* `mu_aabb`, `mu_ray`, `mu_sphere`, `mu_capsule`; slab ray-AABB
written so axis-parallel and zero-direction rays cannot produce NaN; ray-sphere
and swept-AABB (conservative advancement) for bullets and moving platforms;
closest-point segment-segment for capsule-vs-capsule; `mu_aabb_from_points`.

*Gate:* frame-rate independence — the same target trajectory sampled at 30,
60, 144 and 1000 Hz must produce camera positions within 0.1 % (this is where
`k*dt` smoothing fails and the closed form does not); "the camera never shows
outside the bounds" as an invariant over randomised trajectories; and for
geometry, 10⁶ randomised queries against a brute-force reference, with an
explicit "no NaN for any input" property that includes degenerate rays.

*Bench:* camera update per frame (trivial), and — the interesting one —
10⁶ ray-AABB queries, branchless slab vs the early-out version, to see whether
the early-out actually pays on mixed hit/miss data.

### 4. `mu_timeline.h` — a deterministic sequencer (**shipped**)

> **Status:** shipped (`mu/mu_timeline.h` in `mu.h`). Design spec kept below:

*Shape:* tracks (float/vec3/colour/callback), keyframes carrying the easing
curve per segment, loop / ping-pong / hold, and **marker events emitted with
sub-tick accuracy** so a 60 Hz tick can still fire something at 1.3742 s.

*Hard part worth doing properly:* the update must cost O(active tracks), not
O(all tracks), and it must be exact under a variable `dt` accumulated in a
fixed-step fashion — otherwise "the cutscene is 0.3 s longer on a slow frame".

*Gate:* exactness — a timeline stepped with a random `dt` sequence must agree
with a single large step at every marker time (within one tick), and a
recorded timeline play must replay identically; event ordering (multiple
markers inside one step fire in time order, once each).

*Bench:* O(active) update vs a naive full scan over 10 000 tracks.

### 5. `mu_audio.h` — mixer and voices (first pass shipped)

`mu/mu_audio.h` is now an opt-in miniaudio-backed module rather than an
OS-device abstraction: miniaudio owns device/backend portability, while the
`mu` layer owns fixed-capacity voices, PCM asset lifetimes, SoA mixing, buses,
and the SPSC command/reclaim boundaries. It is deliberately not in `mu.h` so
the core stays dependency-free. See [audio.md](audio.md) for its contracts and
the headless test gate.

*What is in the first pass:* fixed voice IDs with generation handles,
round-robin bounded stealing, mono/stereo float PCM assets, whole-file decode
for known-length short clips, one-shot/loop kernels, balance pan, bus/master
gain, deferred safe asset unload, and offline rendering. The callback performs
no allocation, file I/O, user callbacks, or mutex waits.

*Production hardening still required:* cross-platform backend/device smoke tests
(Windows WASAPI, Apple CoreAudio, Linux ALSA/Pulse/PipeWire and mobile targets
if supported); long-session queue/asset churn and memory high-water tests;
bus/master gain ramps and click-free voice replacement; voice priorities;
streamed music; spatial attenuation; event delivery; and explicit
clipping/limiter policy.

*Next correctness gates:* randomized asset/voice state-machine traces against a
scalar reference; unload/reload under command pressure; callback-block-size
and sample-rate variation; no UAF under TSan/ASan; and documented behavior for
device disconnect/reopen. Do not describe the module as production-proven
until those platform and lifetime gates have run.

*Next benchmark:* paired samples-per-second and callback-time/p99 measurements
at 1/16/64/128 voices across callback sizes, source rates, compiler flags and
CPUs, including silence/denormal-heavy buffers. Compare against a simple
reference mixer, not a virtual-call strawman.

---

## 3. Smaller ones (half a day each, same standards)

| header | what | status |
| --- | --- | --- |
| `mu_particles.h` | SoA pool, `mu_pcg` per-particle streams, curves via `mu_easing`, stable sort by depth | **shipped** (`mu.h`) |
| `mu_atlas.h` | MaxRects/shelf packing for sprites and glyphs + a simple advance/kerning layout | gap (planned, not yet in tree) |
| `mu_grid.h` | general tile layer (out of `mu_roguelike`), chunked tile container | **shipped** (`mu.h`); autotile/streaming open |
| `mu_rollback.h` | snapshot ring over `mu_bitserial`, input history, `rollback(n)` — sits on `mu_fixed`/`mu_pcg` | gap (planned, not yet in tree; `mu/ai/mu_replay.h` handles deterministic AI replay) |
| `mu_behavior.h` | FSM + behaviour tree + utility scoring (`mu/ai/`) | **shipped** (`mu.h`, [ai.md](ai.md)) |
| `mu_files.h` | path join/normalise, atomic write, mmap read | **shipped** (`mu.h`); watch-for-change open |

## 4. What I would not build

* **A renderer.** Backend-specific, and the library's value is the data it
  hands to one (draw lists, batches, camera matrices).
* **A physics engine** beyond the query primitives above. A correct solver is
  its own project; ray/AABB/sweep queries are what 90 % of 2D games need.
* **A windowing/OS layer.** `mu_input` takes a device state struct; whoever
  owns the window fills it. That boundary is what keeps this testable.
* **An asset *importer*.** Formats churn; a handle registry with hot reload is
  worth having, a glTF loader is not this library's job.

## 5. Recommended order for this repo specifically

The roguelite is the only "game" in the tree, and it has zero persistence and a
hand-rolled input/loop story. So:

1. ~~**`mu_save.h`**~~ — **done** (committed; see `docs/save.md` and
   `perf_test/PERF_SAVE.md`). The roguelite now has a persistence path, and the
   truncate-at-every-offset gate exists before any save format is in the wild.
2. **`mu_input.h`** — **core shipped** (`docs/input.md`); remaining: chord resolution, tick-based buffer/coyote windows, and demo event-ring record/replay.
3. ~~**`mu_camera.h` + `mu_geom.h`**~~ — **shipped** in `mu.h`.
4. ~~**`mu_timeline.h`**~~ — **shipped** in `mu.h`.
5. **`mu_audio.h`** — **first pass shipped** (`docs/audio.md`); production hardening ongoing.
