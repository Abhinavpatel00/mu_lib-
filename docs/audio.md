# `mu/mu_audio.h` — game audio on miniaudio

`mu_audio` is an opt-in game-audio subsystem over [miniaudio](https://github.com/mackron/miniaudio). It is a single header in the `mu/` module family, but unlike the dependency-free core it requires `miniaudio.h` on the include path. It is not included by `mu.h`.

## One implementation translation unit

```c
/* audio_impl.c */
#define MU_AUDIO_IMPLEMENTATION
#include "mu/mu_audio.h"  /* builds miniaudio too unless built separately */
```

Every other TU includes `mu/mu_audio.h` without `MU_AUDIO_IMPLEMENTATION`. By default, that implementation TU also compiles miniaudio. If the application compiles miniaudio in a separate TU, define `MU_AUDIO_EXTERNAL_MINIAUDIO` in the audio implementation TU to prevent a second miniaudio implementation; define `MINIAUDIO_IMPLEMENTATION` in the separate miniaudio TU before its first include. Do not compile miniaudio twice. If miniaudio declarations were already included in the audio implementation TU, either move `MU_AUDIO_IMPLEMENTATION` before that include or use the external-miniaudio mode.

The public header supports C99/C11 and C++14 inclusion. The implementation should be compiled with the same supported C/C++ mode and platform settings as the application’s miniaudio implementation. Link platform libraries required by miniaudio (for example, `-pthread -ldl -lm` on many Linux toolchains).

## Minimal lifecycle

```c
#include "mu/mu_audio.h"

static mu_audio_context audio; /* large fixed-capacity object; static/heap, not a small stack */

static mu_weak_handle fx_click;

int game_audio_init(const float *decoded_mono, uint32_t frame_count)
{
    mu_audio_config config = { 48000u };
    if (mu_audio_init(&audio, &config) != MU_AUDIO_OK) return 0;
    if (mu_audio_asset_load_pcm(&audio, decoded_mono, frame_count,
                                48000u, 1u, &fx_click) != MU_AUDIO_OK) {
        mu_audio_shutdown(&audio);
        return 0;
    }
    if (mu_audio_start_device(&audio) != MU_AUDIO_OK) {
        mu_audio_shutdown(&audio);
        return 0;
    }
    return 1;
}

void play_effect(void)
{
    mu_audio_play_desc desc = { fx_click, 0.7f, 0.0f, 1.0f, 0u, 0u, 64u }; /* 64-frame fade-in */
    mu_weak_handle voice;
    (void)mu_audio_play(&audio, &desc, &voice);
}

void game_audio_shutdown(void)
{
    mu_audio_shutdown(&audio); /* stops callback and frees the owned asset */
}
```

Most games should load each sound once into an asset table, play it many times, and unload it when its owning level/game scope ends. `mu_audio_asset_load_file` decodes an entire file to float PCM on the calling thread; use it for short effects, not long music. PCM load copies the source samples, so the caller may mutate/free its input after the call succeeds.

## Ownership and thread contract

- The `mu_audio_context` and its command/reclaim queues are caller-owned fixed storage. Defaults: 128 voices, 256 assets, 16 buses, 16 voice groups, 1024 commands, 256 reclaim records. Override `MU_AUDIO_MAX_VOICES`, `MU_AUDIO_MAX_ASSETS`, `MU_AUDIO_MAX_BUSES`, `MU_AUDIO_MAX_GROUPS`, `MU_AUDIO_COMMAND_CAPACITY`, and `MU_AUDIO_RECLAIM_CAPACITY` consistently in every TU before including the header. Queue capacities are powers of two; reclaim capacity must be at least asset capacity.
- Asset PCM is copied with `MU_MALLOC` and released with `MU_FREE`. The audio callback never allocates/frees. Override the project allocator macros before the header if needed.
- Exactly **one control/game thread** may call asset, play, stop, parameter, and bus/master APIs. These publish into the `mu_spsc` command ring. Job-system producers must stage/merge their requests onto one thread; this API is not MPSC.
- The miniaudio callback is the other SPSC endpoint and owns active voices, mixer state, buses, and audio-side asset columns. It does not call user code, log, block on a mutex, or perform file I/O.
- Asset unload is deferred: `mu_audio_asset_unload` queues the request; the callback stops voices using that generation and returns a reclamation record; the producer calls `mu_audio_collect` regularly to free the PCM and release the slot. Until collect succeeds, the handle’s slot remains unavailable. `mu_audio_shutdown` stops the device before reclaiming all remaining allocations.
- `mu_audio_render` is the offline/headless consumer alternative. Never call it concurrently with the device callback.
- `mu_audio_active_voices` is an acquire/release snapshot; it may lag by one render block.
- A full command queue returns `MU_AUDIO_COMMAND_QUEUE_FULL`; it never spins. Coalesce controls, retry on a later frame, or increase capacity. Do not retry in a tight loop from the audio callback.

## Data layout and behavior

The mixer stores voice properties in parallel columns and processes dense ID arrays for one-shots and loops. Inactive slots are not scanned. Expired one-shots and stopped/unloaded voices use swap-remove. Voice handles are `{id,generation}` values, independent of dense iteration order. New voices use deterministic round-robin slots; when all slots are occupied a new play steals the old occupant of that slot. This is a bounded simple policy, not a priority scheduler.

SoLoud-inspired voice groups provide shared control without object graphs: groups hold dense voice-ID sets, a voice may be in multiple groups, ended/stolen voices are removed automatically, group stop/fade applies to the current members, and destroying a group detaches its members without stopping them. The game-thread `mu_audio_group_voice_count` reads an acquire/release count snapshot.

Each render block drains commands in batches using `mu_spsc_pop_batch`, clears the interleaved stereo output, mixes loops and one-shots as specialized passes, then applies master gain. Per-voice balance pan and bus gain are calculated on command/bus changes, not inside the per-sample loop. Resampling is linear. `fade_in_frames` ramps a new voice from silence; `mu_audio_voice_fade` linearly ramps its gain; `mu_audio_stop_fade` ramps to silence and then retires it. For an N-frame ramp the first output sample uses the starting gain and the Nth advance reaches the target exactly. Bus/master gain changes and asset unload are still immediate. Bus and master gain range is `[0, MU_AUDIO_MAX_GAIN]` (default maximum 16); pitch range is `[0.01, 16]`. PCM is expected to be finite float samples in the conventional approximately `[-1,1]` range. Output is not clipped or limited: leave headroom or apply your own limiter downstream.

## Error and lifetime rules

- `mu_audio_asset_load_file` decodes the whole source and requires a known, nonzero frame length and mono/stereo output. Unsupported channel layouts/unknown-length files return `MU_AUDIO_DECODE_ERROR`.
- Keep the context alive until `mu_audio_shutdown` returns. Call shutdown once after successful init; do not reinitialize a live context.
- Every public API validates inputs at the boundary. Handles become stale when a slot is reclaimed/reused; stale operations are rejected or ignored by the callback.
- No streaming, spatial attenuation, effects graph, event callback, automatic finished-voice notification, priority stealing, or bus/master gain ramps are in this pass. Voice fades are available, but round-robin replacement and asset unload are still hard cuts. Long-form music should not be decoded wholly into memory; streaming is a planned separate path.

## Tests and measured-performance gate

The test helper pins miniaudio v0.11.26 to commit `877ea4a7c2601c7b0f2a44e83dfac42e6470fea6` (override `MINIAUDIO_REV` only when deliberately upgrading). With it downloaded to `third_party/miniaudio/miniaudio.h` (or set `MINIAUDIO_DIR`):

```sh
make -C perf_test fetch-miniaudio
make -C perf_test audio-test
```

The correctness gate covers copied asset lifetime, one-shot/loop mixing, pan/bus gain, exact fade-in/gain-ramp/stop-fade samples, group membership/stop/detach semantics, unload and reclamation, generation invalidation, WAV decode, queue-full behavior, and a concurrent producer/consumer stress case. It is headless and does not require an audio device. ThreadSanitizer and AddressSanitizer/UBSan runs are also part of this first-pass validation.

`audio-bench` sweeps active mono-loop voices and block sizes. One exploratory, unpinned run on x86-64 Intel Xeon Processor @ 2.60 GHz, GCC 14.2.0, `-O3 -march=native`, yielded:

| voices | block frames | median ns/block | ns/voice-frame |
|---:|---:|---:|---:|
| 1 | 64 | 171 | 2.672 |
| 16 | 64 | 3,254 | 3.178 |
| 64 | 64 | 12,441 | 3.037 |
| 128 | 64 | 20,120 | 2.456 |
| 128 | 256 | 80,382 | 2.453 |
| 128 | 1024 | 323,600 | 2.469 |

These are seven-repetition medians (250 renders per repetition), not paired comparison or a cross-platform performance guarantee. The benchmark deliberately does not support a claim that the new mixer beats another implementation. Before publishing such a claim, pin the process, collect confidence intervals, compare a meaningful reference, and measure representative assets, stereo sources, one-shots, device callback sizes and target CPUs.
