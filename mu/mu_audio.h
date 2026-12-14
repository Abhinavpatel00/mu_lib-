#pragma once
#ifndef MU_AUDIO_H
#define MU_AUDIO_H

/*
 * mu_audio.h — fixed-capacity, data-oriented game audio on miniaudio.
 *
 * One implementation TU:
 *   #define MU_AUDIO_IMPLEMENTATION
 *   #include "mu/mu_audio.h"
 *
 * Requires miniaudio.h on the include path. Unless MINIAUDIO_IMPLEMENTATION
 * was already defined by the application, the implementation TU defines it
 * before including miniaudio.h. See docs/audio.md for lifecycle, ownership,
 * thread, capacity, and platform contracts.
 */

#include "mu_common.h"
#include "mu_spsc_queue.h"
#include "mu_atomic.h"
#include "mu_bulk_storage.h" /* mu_weak_handle: stable {id,generation} values */

#if defined(MU_ATOMIC_FALLBACK)
#error "mu_audio requires the GNU/Clang or MSVC atomic backend; volatile fallback is not real-time safe"
#endif

#ifndef MU_AUDIO_MAX_VOICES
#define MU_AUDIO_MAX_VOICES 128u
#endif
#ifndef MU_AUDIO_MAX_ASSETS
#define MU_AUDIO_MAX_ASSETS 256u
#endif
#ifndef MU_AUDIO_MAX_BUSES
#define MU_AUDIO_MAX_BUSES 16u
#endif
#ifndef MU_AUDIO_MAX_GROUPS
#define MU_AUDIO_MAX_GROUPS 16u
#endif
#ifndef MU_AUDIO_COMMAND_CAPACITY
#define MU_AUDIO_COMMAND_CAPACITY 1024u
#endif
#ifndef MU_AUDIO_RECLAIM_CAPACITY
#define MU_AUDIO_RECLAIM_CAPACITY 256u
#endif
#ifndef MU_AUDIO_COMMAND_BATCH
#define MU_AUDIO_COMMAND_BATCH 32u
#endif
#ifndef MU_AUDIO_MAX_GAIN
#define MU_AUDIO_MAX_GAIN 16.0f
#endif

#if MU_AUDIO_MAX_VOICES < 1 || MU_AUDIO_MAX_ASSETS < 1 || MU_AUDIO_MAX_BUSES < 1 || MU_AUDIO_MAX_GROUPS < 1
#error "mu_audio capacities must be nonzero"
#endif
#if (MU_AUDIO_COMMAND_CAPACITY & (MU_AUDIO_COMMAND_CAPACITY - 1u)) != 0
#error "MU_AUDIO_COMMAND_CAPACITY must be a power of two"
#endif
#if (MU_AUDIO_RECLAIM_CAPACITY & (MU_AUDIO_RECLAIM_CAPACITY - 1u)) != 0
#error "MU_AUDIO_RECLAIM_CAPACITY must be a power of two"
#endif
#if MU_AUDIO_RECLAIM_CAPACITY < MU_AUDIO_MAX_ASSETS
#error "MU_AUDIO_RECLAIM_CAPACITY must be >= MU_AUDIO_MAX_ASSETS"
#endif
#if MU_AUDIO_COMMAND_BATCH < 1 || MU_AUDIO_COMMAND_BATCH > 64
#error "MU_AUDIO_COMMAND_BATCH must be in [1,64] to bound callback stack use"
#endif

#if defined(MU_AUDIO_IMPLEMENTATION) && !defined(MINIAUDIO_IMPLEMENTATION) && \
    !defined(MU_AUDIO_EXTERNAL_MINIAUDIO) && defined(miniaudio_h)
#error "define MU_AUDIO_IMPLEMENTATION before including miniaudio.h (or set MU_AUDIO_EXTERNAL_MINIAUDIO)"
#endif
#if defined(MU_AUDIO_IMPLEMENTATION) && !defined(MINIAUDIO_IMPLEMENTATION) && \
    !defined(MU_AUDIO_EXTERNAL_MINIAUDIO)
#define MINIAUDIO_IMPLEMENTATION
#endif
#include <miniaudio.h>

MU_BEGIN_EXTERN_C

typedef enum mu_audio_result
{
    MU_AUDIO_OK = 0,
    MU_AUDIO_INVALID_ARGUMENT,
    MU_AUDIO_NOT_INITIALIZED,
    MU_AUDIO_CAPACITY_EXHAUSTED,
    MU_AUDIO_COMMAND_QUEUE_FULL,
    MU_AUDIO_ASSET_BUSY,
    MU_AUDIO_STALE_HANDLE,
    MU_AUDIO_DECODE_ERROR,
    MU_AUDIO_DEVICE_ERROR
} mu_audio_result;

typedef struct mu_audio_config
{
    uint32_t sample_rate; /* preferred/virtual rate; 0 selects 48000 Hz */
} mu_audio_config;

typedef struct mu_audio_play_desc
{
    mu_weak_handle asset;
    float gain;
    float pan;       /* balance pan in [-1,+1] */
    float pitch;     /* linear resampling ratio in (0,16] */
    uint32_t bus;    /* 0..MU_AUDIO_MAX_BUSES-1 */
    uint32_t loop;   /* nonzero = loop */
    uint32_t fade_in_frames; /* 0 = immediate; otherwise fade from silence */
} mu_audio_play_desc;

typedef struct mu_audio_command
{
    uint32_t type;
    uint32_t index;
    uint32_t generation;
    uint32_t frames;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t bus;
    uint32_t loop;
    uint32_t asset_id;
    uint32_t asset_generation;
    const float *samples;
    float gain;
    float pan;
    float pitch;
} mu_audio_command;

typedef struct mu_audio_reclaim
{
    uint32_t index;
    uint32_t generation;
} mu_audio_reclaim;

typedef struct mu_audio_context
{
    /* Platform/device state. */
    ma_device device;
    uint32_t initialized;
    uint32_t device_started;
    uint32_t requested_rate;
    uint32_t output_rate;

    /* Explicit SPSC handoffs; storage is embedded and fixed-capacity. */
    mu_spsc commands;
    mu_audio_command command_storage[MU_AUDIO_COMMAND_CAPACITY];
    mu_spsc reclaimed_assets;
    mu_audio_reclaim reclaim_storage[MU_AUDIO_RECLAIM_CAPACITY];

    /* Control-thread-owned asset slot state and PCM ownership. */
    uint32_t asset_cursor;
    uint32_t asset_generation[MU_AUDIO_MAX_ASSETS];
    uint8_t asset_producer_state[MU_AUDIO_MAX_ASSETS]; /* 0 free, 1 live, 2 unloading */
    float *asset_owned_pcm[MU_AUDIO_MAX_ASSETS];

    /* Audio-thread-owned asset columns. */
    const float *asset_pcm[MU_AUDIO_MAX_ASSETS];
    uint32_t asset_frames[MU_AUDIO_MAX_ASSETS];
    uint32_t asset_rate[MU_AUDIO_MAX_ASSETS];
    uint32_t asset_channels[MU_AUDIO_MAX_ASSETS];
    uint32_t asset_audio_generation[MU_AUDIO_MAX_ASSETS];

    /* Control-thread voice ID issuance; audio owns all following voice columns. */
    uint32_t voice_cursor;
    uint32_t voice_generation[MU_AUDIO_MAX_VOICES];
    uint32_t voice_audio_generation[MU_AUDIO_MAX_VOICES];
    const float *voice_pcm[MU_AUDIO_MAX_VOICES];
    uint32_t voice_frames[MU_AUDIO_MAX_VOICES];
    uint32_t voice_asset_id[MU_AUDIO_MAX_VOICES];
    uint32_t voice_asset_generation[MU_AUDIO_MAX_VOICES];
    uint32_t voice_channels[MU_AUDIO_MAX_VOICES];
    uint32_t voice_bus[MU_AUDIO_MAX_VOICES];
    uint32_t voice_kind[MU_AUDIO_MAX_VOICES]; /* 0 dead, 1 one-shot, 2 loop */
    uint32_t voice_pos_in_kind[MU_AUDIO_MAX_VOICES];
    float voice_cursor_frames[MU_AUDIO_MAX_VOICES];
    float voice_step[MU_AUDIO_MAX_VOICES];
    float voice_gain[MU_AUDIO_MAX_VOICES];
    float voice_pan[MU_AUDIO_MAX_VOICES];
    float voice_gain_l[MU_AUDIO_MAX_VOICES]; /* current per-channel gain */
    float voice_gain_r[MU_AUDIO_MAX_VOICES];
    float voice_gain_target_l[MU_AUDIO_MAX_VOICES];
    float voice_gain_target_r[MU_AUDIO_MAX_VOICES];
    float voice_gain_delta_l[MU_AUDIO_MAX_VOICES];
    float voice_gain_delta_r[MU_AUDIO_MAX_VOICES];
    uint32_t voice_ramp_remaining[MU_AUDIO_MAX_VOICES];
    uint32_t voice_stop_after_ramp[MU_AUDIO_MAX_VOICES];
    uint32_t oneshot_ids[MU_AUDIO_MAX_VOICES];
    uint32_t oneshot_count;
    uint32_t loop_ids[MU_AUDIO_MAX_VOICES];
    uint32_t loop_count;

    /* Bus gains are audio-thread-owned; changes arrive through the command ring. */
    float bus_gain[MU_AUDIO_MAX_BUSES];
    float master_gain;

    /* Voice groups are dense membership tables; a voice may belong to many. */
    uint32_t group_generation[MU_AUDIO_MAX_GROUPS];
    uint8_t group_producer_state[MU_AUDIO_MAX_GROUPS];
    uint32_t group_cursor;
    uint32_t group_audio_generation[MU_AUDIO_MAX_GROUPS];
    uint32_t group_voice_count[MU_AUDIO_MAX_GROUPS];
    uint32_t group_voice_ids[MU_AUDIO_MAX_GROUPS][MU_AUDIO_MAX_VOICES];
    uint32_t voice_group_pos[MU_AUDIO_MAX_GROUPS][MU_AUDIO_MAX_VOICES];
    mu_atomic32_t group_count_snapshot[MU_AUDIO_MAX_GROUPS];
    mu_atomic32_t active_voice_snapshot;
} mu_audio_context;

/* Initializes queues/state; no device is opened yet. This allows headless tests,
   offline rendering, and explicit control over when audio starts. */
MU_API mu_audio_result mu_audio_init(mu_audio_context *ctx, const mu_audio_config *config);
/* Opens and starts the miniaudio playback device (stereo float output). */
MU_API mu_audio_result mu_audio_start_device(mu_audio_context *ctx);
/* Stops device first, then reclaims every remaining owned asset on this thread. */
MU_API void mu_audio_shutdown(mu_audio_context *ctx);

/* Copies decoded interleaved float PCM using MU_MALLOC. Supported channels: 1/2.
   On success the caller owns a generation handle; call unload + collect to release. */
MU_API mu_audio_result mu_audio_asset_load_pcm(mu_audio_context *ctx,
    const float *samples, uint32_t frames, uint32_t sample_rate, uint32_t channels,
    mu_weak_handle *out_asset);
/* Decodes a whole file to owned float PCM using miniaudio. Use streaming for long music. */
MU_API mu_audio_result mu_audio_asset_load_file(mu_audio_context *ctx,
    const char *path, mu_weak_handle *out_asset);
/* Enqueues an unload. Existing voices are stopped at the audio-thread command boundary. */
MU_API mu_audio_result mu_audio_asset_unload(mu_audio_context *ctx, mu_weak_handle asset);
/* Control thread: frees PCM for completed unloads. Call regularly. Returns count freed. */
MU_API uint32_t mu_audio_collect(mu_audio_context *ctx);

/* Single control-thread producer. Slot reuse is deterministic round-robin; when
   polyphony is exhausted the new play replaces the prior slot occupant. */
MU_API mu_audio_result mu_audio_play(mu_audio_context *ctx,
    const mu_audio_play_desc *desc, mu_weak_handle *out_voice);
MU_API mu_audio_result mu_audio_stop(mu_audio_context *ctx, mu_weak_handle voice);
MU_API mu_audio_result mu_audio_voice_params(mu_audio_context *ctx,
    mu_weak_handle voice, float gain, float pan, float pitch);
/* Linear sample ramp to a new voice gain; ramp_frames==0 changes immediately. */
MU_API mu_audio_result mu_audio_voice_fade(mu_audio_context *ctx,
    mu_weak_handle voice, float target_gain, uint32_t ramp_frames);
/* Fade to silence, then remove the voice. Zero frames is equivalent to stop. */
MU_API mu_audio_result mu_audio_stop_fade(mu_audio_context *ctx,
    mu_weak_handle voice, uint32_t ramp_frames);
MU_API mu_audio_result mu_audio_set_bus_gain(mu_audio_context *ctx, uint32_t bus, float gain);
MU_API mu_audio_result mu_audio_set_master_gain(mu_audio_context *ctx, float gain);

/* Groups are control-thread handles; destroy detaches voices but does not stop them. */
MU_API mu_audio_result mu_audio_group_create(mu_audio_context *ctx, mu_weak_handle *out_group);
MU_API mu_audio_result mu_audio_group_destroy(mu_audio_context *ctx, mu_weak_handle group);
MU_API mu_audio_result mu_audio_group_add_voice(mu_audio_context *ctx,
    mu_weak_handle group, mu_weak_handle voice);
MU_API mu_audio_result mu_audio_group_stop(mu_audio_context *ctx, mu_weak_handle group);
MU_API mu_audio_result mu_audio_group_stop_fade(mu_audio_context *ctx,
    mu_weak_handle group, uint32_t ramp_frames);
MU_API uint32_t mu_audio_group_voice_count(const mu_audio_context *ctx, mu_weak_handle group);

/* Single-consumer offline render. Never call while the device is running. Output
   is interleaved stereo float; summation is not clipped/limited by this module. */
MU_API void mu_audio_render(mu_audio_context *ctx, float *stereo_out, uint32_t frames);
MU_API uint32_t mu_audio_active_voices(const mu_audio_context *ctx);

/* ---------------------------------------------------------------------------
 * Lock-free audio capture (mic -> SPSC ring -> DSP/consumer thread)
 * --------------------------------------------------------------------------- */
typedef enum mu_audio_input_preset
{
    MU_AUDIO_INPUT_DEFAULT = 0,
    MU_AUDIO_INPUT_GENERIC,
    MU_AUDIO_INPUT_CAMCORDER,
    MU_AUDIO_INPUT_VOICE_RECOGNITION,
    MU_AUDIO_INPUT_VOICE_COMMUNICATION,
    MU_AUDIO_INPUT_UNPROCESSED,
    MU_AUDIO_INPUT_VOICE_PERFORMANCE
} mu_audio_input_preset;

typedef struct mu_audio_capture_config
{
    uint32_t sample_rate;         /* 0 selects 48000 Hz */
    uint32_t channels;            /* 0 selects 1 (mono); supports 1 or 2 */
    mu_audio_input_preset preset; /* Android AAudio input preset */
    float gain;                   /* <= 0 selects 1.0f; e.g. 8.0f (+18 dB) for UNPROCESSED */
} mu_audio_capture_config;

typedef struct mu_audio_capture
{
    ma_device device;
    mu_spsc spsc;
    uint32_t ring_capacity;
    uint32_t sample_rate;
    uint32_t channels;
    mu_audio_input_preset preset;
    mu_atomic32_t paused;
    mu_atomic32_t gain_bits;
    uint32_t initialized;
    uint32_t device_started;
} mu_audio_capture;

MU_API mu_audio_result mu_audio_capture_init(mu_audio_capture *cap,
    const mu_audio_capture_config *config, uint32_t ring_capacity_samples);
MU_API mu_audio_result mu_audio_capture_init_static(mu_audio_capture *cap,
    const mu_audio_capture_config *config, float *ring_buf, uint32_t ring_capacity_samples);
MU_API mu_audio_result mu_audio_capture_start(mu_audio_capture *cap);
MU_API void mu_audio_capture_shutdown(mu_audio_capture *cap);
MU_API void mu_audio_capture_set_paused(mu_audio_capture *cap, uint32_t paused);
MU_API void mu_audio_capture_set_gain(mu_audio_capture *cap, float gain);
MU_API uint32_t mu_audio_capture_push_samples(mu_audio_capture *cap,
    const float *samples, uint32_t sample_count);
MU_API uint32_t mu_audio_capture_read(mu_audio_capture *cap,
    float *out_samples, uint32_t max_samples);
MU_API uint32_t mu_audio_capture_available(const mu_audio_capture *cap);

MU_END_EXTERN_C

#ifdef MU_AUDIO_IMPLEMENTATION
#include <math.h>

static int mu_audio__finite(float x) { return isfinite(x) != 0; }
static int mu_audio__valid_rate(uint32_t rate) { return rate >= 8000u && rate <= 192000u; }
static int mu_audio__valid_pitch(float pitch) { return mu_audio__finite(pitch) && pitch >= 0.01f && pitch <= 16.0f; }
static int mu_audio__valid_gain(float gain) { return mu_audio__finite(gain) && gain >= 0.0f && gain <= MU_AUDIO_MAX_GAIN; }

static void mu_audio__set_gain_target(mu_audio_context *ctx, uint32_t id,
                                      float gain, uint32_t ramp_frames, uint32_t stop_after)
{
    float pan = ctx->voice_pan[id];
    float pan_l = (pan > 0.0f) ? 1.0f - pan : 1.0f;
    float pan_r = (pan < 0.0f) ? 1.0f + pan : 1.0f;
    float bus = ctx->bus_gain[ctx->voice_bus[id]];
    float target_l = gain * pan_l * bus;
    float target_r = gain * pan_r * bus;
    ctx->voice_gain[id] = gain;
    ctx->voice_gain_target_l[id] = target_l;
    ctx->voice_gain_target_r[id] = target_r;
    ctx->voice_stop_after_ramp[id] = stop_after;
    if (!ramp_frames)
    {
        ctx->voice_gain_l[id] = target_l;
        ctx->voice_gain_r[id] = target_r;
        ctx->voice_gain_delta_l[id] = 0.0f;
        ctx->voice_gain_delta_r[id] = 0.0f;
        ctx->voice_ramp_remaining[id] = 0u;
    }
    else
    {
        ctx->voice_gain_delta_l[id] = (target_l - ctx->voice_gain_l[id]) / (float)ramp_frames;
        ctx->voice_gain_delta_r[id] = (target_r - ctx->voice_gain_r[id]) / (float)ramp_frames;
        ctx->voice_ramp_remaining[id] = ramp_frames;
    }
}

static void mu_audio__calc_gains(mu_audio_context *ctx, uint32_t id)
{
    mu_audio__set_gain_target(ctx, id, ctx->voice_gain[id], 0u, 0u);
}

static void mu_audio__retarget_bus_voice(mu_audio_context *ctx, uint32_t id,
                                         float old_bus_gain, float new_bus_gain)
{
    float ratio = (old_bus_gain > 0.0f) ? new_bus_gain / old_bus_gain : 0.0f;
    ctx->voice_gain_l[id] *= ratio;
    ctx->voice_gain_r[id] *= ratio;
    float pan = ctx->voice_pan[id];
    float pan_l = (pan > 0.0f) ? 1.0f - pan : 1.0f;
    float pan_r = (pan < 0.0f) ? 1.0f + pan : 1.0f;
    ctx->voice_gain_target_l[id] = ctx->voice_gain[id] * pan_l * new_bus_gain;
    ctx->voice_gain_target_r[id] = ctx->voice_gain[id] * pan_r * new_bus_gain;
    uint32_t left = ctx->voice_ramp_remaining[id];
    if (left)
    {
        ctx->voice_gain_delta_l[id] = (ctx->voice_gain_target_l[id] - ctx->voice_gain_l[id]) / (float)left;
        ctx->voice_gain_delta_r[id] = (ctx->voice_gain_target_r[id] - ctx->voice_gain_r[id]) / (float)left;
    }
    else
    {
        ctx->voice_gain_l[id] = ctx->voice_gain_target_l[id];
        ctx->voice_gain_r[id] = ctx->voice_gain_target_r[id];
        ctx->voice_gain_delta_l[id] = 0.0f;
        ctx->voice_gain_delta_r[id] = 0.0f;
    }
}

MU_INLINE void mu_audio__advance_gain(float *gain_l, float *gain_r,
    uint32_t *remaining, float delta_l, float delta_r, float target_l, float target_r)
{
    if (*remaining)
    {
        *gain_l += delta_l;
        *gain_r += delta_r;
        --*remaining;
        if (!*remaining)
        {
            *gain_l = target_l;
            *gain_r = target_r;
        }
    }
}

static int mu_audio__push(mu_audio_context *ctx, const mu_audio_command *command)
{
    return mu_spsc_push(&ctx->commands, command);
}

static void mu_audio__group_remove_voice(mu_audio_context *ctx, uint32_t group_id, uint32_t voice_id)
{
    uint32_t p = ctx->voice_group_pos[group_id][voice_id];
    if (p == UINT32_MAX) return;
    uint32_t count = --ctx->group_voice_count[group_id];
    uint32_t moved = ctx->group_voice_ids[group_id][count];
    if (p < count)
    {
        ctx->group_voice_ids[group_id][p] = moved;
        ctx->voice_group_pos[group_id][moved] = p;
    }
    ctx->voice_group_pos[group_id][voice_id] = UINT32_MAX;
    mu_atomic32_store_release(&ctx->group_count_snapshot[group_id], count);
}

static void mu_audio__remove_voice(mu_audio_context *ctx, uint32_t id)
{
    uint32_t kind = ctx->voice_kind[id];
    if (kind == 1u)
    {
        uint32_t p = ctx->voice_pos_in_kind[id];
        uint32_t moved = ctx->oneshot_ids[--ctx->oneshot_count];
        if (p < ctx->oneshot_count)
        {
            ctx->oneshot_ids[p] = moved;
            ctx->voice_pos_in_kind[moved] = p;
        }
    }
    else if (kind == 2u)
    {
        uint32_t p = ctx->voice_pos_in_kind[id];
        uint32_t moved = ctx->loop_ids[--ctx->loop_count];
        if (p < ctx->loop_count)
        {
            ctx->loop_ids[p] = moved;
            ctx->voice_pos_in_kind[moved] = p;
        }
    }
    for (uint32_t g = 0; g < MU_AUDIO_MAX_GROUPS; ++g)
        mu_audio__group_remove_voice(ctx, g, id);
    ctx->voice_kind[id] = 0u;
}

static void mu_audio__mix_loops(mu_audio_context *ctx, float *out, uint32_t n)
{
    uint32_t v = 0;
    while (v < ctx->loop_count)
    {
        uint32_t id = ctx->loop_ids[v];
        const float *src = ctx->voice_pcm[id];
        uint32_t frames = ctx->voice_frames[id];
        uint32_t channels = ctx->voice_channels[id];
        float pos = ctx->voice_cursor_frames[id];
        float step = ctx->voice_step[id];
        float gl = ctx->voice_gain_l[id], gr = ctx->voice_gain_r[id];
        float dl = ctx->voice_gain_delta_l[id], dr = ctx->voice_gain_delta_r[id];
        float tl = ctx->voice_gain_target_l[id], tr = ctx->voice_gain_target_r[id];
        uint32_t ramp = ctx->voice_ramp_remaining[id];
        if (frames == 0u) { ++v; continue; }
        if (channels == 1u)
        {
            for (uint32_t f = 0; f < n; ++f)
            {
                if (MU_UNLIKELY(pos >= (float)frames))
                    pos = fmodf(pos, (float)frames);
                if (MU_UNLIKELY(pos < 0.0f || pos >= (float)frames))
                    pos = 0.0f;
                uint32_t i0 = (uint32_t)pos;
                if (MU_UNLIKELY(i0 >= frames)) i0 = 0u;
                uint32_t i1 = (i0 + 1u >= frames) ? 0u : i0 + 1u;
                float t = pos - (float)i0;
                float s0 = src[i0], s1 = src[i1];
                float sample = s0 + (s1 - s0) * t;
                out[(size_t)f * 2u] += sample * gl;
                out[(size_t)f * 2u + 1u] += sample * gr;
                mu_audio__advance_gain(&gl, &gr, &ramp, dl, dr, tl, tr);
                pos += step;
            }
        }
        else
        {
            for (uint32_t f = 0; f < n; ++f)
            {
                if (MU_UNLIKELY(pos >= (float)frames))
                    pos = fmodf(pos, (float)frames);
                if (MU_UNLIKELY(pos < 0.0f || pos >= (float)frames))
                    pos = 0.0f;
                uint32_t i0 = (uint32_t)pos;
                if (MU_UNLIKELY(i0 >= frames)) i0 = 0u;
                uint32_t i1 = (i0 + 1u >= frames) ? 0u : i0 + 1u;
                float t = pos - (float)i0;
                size_t p0 = (size_t)i0 * 2u, p1 = (size_t)i1 * 2u;
                float left = src[p0] + (src[p1] - src[p0]) * t;
                float right = src[p0 + 1u] + (src[p1 + 1u] - src[p0 + 1u]) * t;
                out[(size_t)f * 2u] += left * gl;
                out[(size_t)f * 2u + 1u] += right * gr;
                mu_audio__advance_gain(&gl, &gr, &ramp, dl, dr, tl, tr);
                pos += step;
            }
        }
        if (pos >= (float)frames)
            pos = fmodf(pos, (float)frames);
        if (pos < 0.0f || pos >= (float)frames)
            pos = 0.0f;
        ctx->voice_cursor_frames[id] = pos;
        ctx->voice_gain_l[id] = gl; ctx->voice_gain_r[id] = gr;
        ctx->voice_ramp_remaining[id] = ramp;
        if (ctx->voice_stop_after_ramp[id] && !ramp) mu_audio__remove_voice(ctx, id);
        else ++v;
    }
}

static void mu_audio__mix_oneshots(mu_audio_context *ctx, float *out, uint32_t n)
{
    uint32_t v = 0;
    while (v < ctx->oneshot_count)
    {
        uint32_t id = ctx->oneshot_ids[v];
        const float *src = ctx->voice_pcm[id];
        uint32_t frames = ctx->voice_frames[id];
        uint32_t channels = ctx->voice_channels[id];
        float pos = ctx->voice_cursor_frames[id];
        float step = ctx->voice_step[id];
        float gl = ctx->voice_gain_l[id], gr = ctx->voice_gain_r[id];
        float dl = ctx->voice_gain_delta_l[id], dr = ctx->voice_gain_delta_r[id];
        float tl = ctx->voice_gain_target_l[id], tr = ctx->voice_gain_target_r[id];
        uint32_t ramp = ctx->voice_ramp_remaining[id];
        uint32_t f = 0;
        if (channels == 1u)
        {
            for (; f < n && pos < (float)frames; ++f)
            {
                uint32_t i0 = (uint32_t)pos;
                uint32_t i1 = (i0 + 1u < frames) ? i0 + 1u : i0;
                float t = pos - (float)i0;
                float sample = src[i0] + (src[i1] - src[i0]) * t;
                out[(size_t)f * 2u] += sample * gl;
                out[(size_t)f * 2u + 1u] += sample * gr;
                mu_audio__advance_gain(&gl, &gr, &ramp, dl, dr, tl, tr);
                pos += step;
            }
        }
        else
        {
            for (; f < n && pos < (float)frames; ++f)
            {
                uint32_t i0 = (uint32_t)pos;
                uint32_t i1 = (i0 + 1u < frames) ? i0 + 1u : i0;
                float t = pos - (float)i0;
                size_t p0 = (size_t)i0 * 2u, p1 = (size_t)i1 * 2u;
                float left = src[p0] + (src[p1] - src[p0]) * t;
                float right = src[p0 + 1u] + (src[p1 + 1u] - src[p0 + 1u]) * t;
                out[(size_t)f * 2u] += left * gl;
                out[(size_t)f * 2u + 1u] += right * gr;
                mu_audio__advance_gain(&gl, &gr, &ramp, dl, dr, tl, tr);
                pos += step;
            }
        }
        ctx->voice_cursor_frames[id] = pos;
        ctx->voice_gain_l[id] = gl; ctx->voice_gain_r[id] = gr;
        ctx->voice_ramp_remaining[id] = ramp;
        if (pos >= (float)frames || (ctx->voice_stop_after_ramp[id] && !ramp))
            mu_audio__remove_voice(ctx, id);
        else ++v;
    }
}

static void mu_audio__callback(ma_device *device, void *output, const void *input, ma_uint32 frames)
{
    (void)input;
    mu_audio_render((mu_audio_context *)device->pUserData, (float *)output, frames);
}

MU_API mu_audio_result mu_audio_init(mu_audio_context *ctx, const mu_audio_config *config)
{
    if (!ctx) return MU_AUDIO_INVALID_ARGUMENT;
    MU_MEMSET(ctx, 0, sizeof(*ctx));
    uint32_t rate = (config && config->sample_rate) ? config->sample_rate : 48000u;
    if (!mu_audio__valid_rate(rate)) return MU_AUDIO_INVALID_ARGUMENT;
    if (!mu_spsc_init_static(&ctx->commands, ctx->command_storage,
            (uint32_t)sizeof(mu_audio_command), MU_AUDIO_COMMAND_CAPACITY) ||
        !mu_spsc_init_static(&ctx->reclaimed_assets, ctx->reclaim_storage,
            (uint32_t)sizeof(mu_audio_reclaim), MU_AUDIO_RECLAIM_CAPACITY))
        return MU_AUDIO_INVALID_ARGUMENT;
    ctx->requested_rate = rate;
    ctx->output_rate = rate;
    ctx->master_gain = 1.0f;
    mu_atomic32_init(&ctx->active_voice_snapshot, 0u);
    for (uint32_t i = 0; i < MU_AUDIO_MAX_BUSES; ++i) ctx->bus_gain[i] = 1.0f;
    for (uint32_t g = 0; g < MU_AUDIO_MAX_GROUPS; ++g)
    {
        mu_atomic32_init(&ctx->group_count_snapshot[g], 0u);
        for (uint32_t v = 0; v < MU_AUDIO_MAX_VOICES; ++v)
            ctx->voice_group_pos[g][v] = UINT32_MAX;
    }
    ctx->initialized = 1u;
    return MU_AUDIO_OK;
}

MU_API mu_audio_result mu_audio_start_device(mu_audio_context *ctx)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (ctx->device_started) return MU_AUDIO_INVALID_ARGUMENT;
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = 2;
    config.sampleRate = ctx->requested_rate;
    config.dataCallback = mu_audio__callback;
    config.pUserData = ctx;
    if (ma_device_init(NULL, &config, &ctx->device) != MA_SUCCESS) return MU_AUDIO_DEVICE_ERROR;
    if (!mu_audio__valid_rate(ctx->device.sampleRate))
    {
        ma_device_uninit(&ctx->device);
        return MU_AUDIO_DEVICE_ERROR;
    }
    ctx->output_rate = ctx->device.sampleRate; /* publish before callback starts */
    if (ma_device_start(&ctx->device) != MA_SUCCESS)
    {
        ma_device_uninit(&ctx->device);
        return MU_AUDIO_DEVICE_ERROR;
    }
    ctx->device_started = 1u;
    return MU_AUDIO_OK;
}

MU_API void mu_audio_shutdown(mu_audio_context *ctx)
{
    if (!ctx || !ctx->initialized) return;
    if (ctx->device_started) ma_device_uninit(&ctx->device);
    /* The callback is stopped. Each asset has one producer-owned allocation,
       even if a load/unload command was still queued when shutdown began. */
    for (uint32_t i = 0; i < MU_AUDIO_MAX_ASSETS; ++i)
        if (ctx->asset_owned_pcm[i]) MU_FREE(ctx->asset_owned_pcm[i]);
    mu_spsc_destroy(&ctx->commands);
    mu_spsc_destroy(&ctx->reclaimed_assets);
    ctx->initialized = 0u;
    ctx->device_started = 0u;
}

static mu_audio_result mu_audio__load_pcm_owned(mu_audio_context *ctx, float *owned,
    uint32_t frames, uint32_t rate, uint32_t channels, mu_weak_handle *out_asset)
{
    uint32_t id = ctx->asset_cursor;
    uint32_t checked = 0;
    while (checked < MU_AUDIO_MAX_ASSETS && ctx->asset_producer_state[id] != 0u)
    {
        id = (id + 1u) % MU_AUDIO_MAX_ASSETS;
        ++checked;
    }
    if (checked == MU_AUDIO_MAX_ASSETS) { MU_FREE(owned); return MU_AUDIO_CAPACITY_EXHAUSTED; }
    uint32_t generation = ctx->asset_generation[id] + 1u;
    if (!generation) generation = 1u;
    mu_audio_command c;
    MU_MEMSET(&c, 0, sizeof(c));
    c.type = 1u; c.index = id; c.generation = generation;
    c.frames = frames; c.sample_rate = rate; c.channels = channels; c.samples = owned;
    if (!mu_audio__push(ctx, &c)) { MU_FREE(owned); return MU_AUDIO_COMMAND_QUEUE_FULL; }
    ctx->asset_generation[id] = generation;
    ctx->asset_producer_state[id] = 1u;
    ctx->asset_owned_pcm[id] = owned;
    ctx->asset_cursor = (id + 1u) % MU_AUDIO_MAX_ASSETS;
    out_asset->id = id;
    out_asset->generation = generation;
    return MU_AUDIO_OK;
}

MU_API mu_audio_result mu_audio_asset_load_pcm(mu_audio_context *ctx,
    const float *samples, uint32_t frames, uint32_t sample_rate, uint32_t channels,
    mu_weak_handle *out_asset)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (!samples || !frames || !mu_audio__valid_rate(sample_rate) ||
        (channels != 1u && channels != 2u) || !out_asset ||
        (size_t)frames > SIZE_MAX / ((size_t)channels * sizeof(float)))
        return MU_AUDIO_INVALID_ARGUMENT;
    size_t bytes = (size_t)frames * channels * sizeof(float);
    float *copy = (float *)MU_MALLOC(bytes);
    if (!copy) return MU_AUDIO_CAPACITY_EXHAUSTED;
    MU_MEMCPY(copy, samples, bytes);
    return mu_audio__load_pcm_owned(ctx, copy, frames, sample_rate, channels, out_asset);
}

MU_API mu_audio_result mu_audio_asset_load_file(mu_audio_context *ctx,
    const char *path, mu_weak_handle *out_asset)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (!path || !out_asset) return MU_AUDIO_INVALID_ARGUMENT;
    ma_decoder decoder;
    ma_decoder_config dc = ma_decoder_config_init(ma_format_f32, 0, 0);
    if (ma_decoder_init_file(path, &dc, &decoder) != MA_SUCCESS) return MU_AUDIO_DECODE_ERROR;
    ma_format format;
    ma_uint32 channels, rate;
    ma_uint64 frames64;
    ma_result result = ma_decoder_get_data_format(&decoder, &format, &channels, &rate, NULL, 0);
    if (result != MA_SUCCESS || format != ma_format_f32 ||
        (channels != 1u && channels != 2u) || !mu_audio__valid_rate(rate) ||
        ma_decoder_get_length_in_pcm_frames(&decoder, &frames64) != MA_SUCCESS ||
        !frames64 || frames64 > UINT32_MAX ||
        frames64 > (ma_uint64)(SIZE_MAX / ((size_t)channels * sizeof(float))))
    {
        ma_decoder_uninit(&decoder);
        return MU_AUDIO_DECODE_ERROR;
    }
    uint32_t frames = (uint32_t)frames64;
    float *pcm = (float *)MU_MALLOC((size_t)frames * channels * sizeof(float));
    if (!pcm) { ma_decoder_uninit(&decoder); return MU_AUDIO_CAPACITY_EXHAUSTED; }
    ma_uint64 read_frames = 0;
    while (read_frames < frames64)
    {
        ma_uint64 n = 0;
        ma_result read_result = ma_decoder_read_pcm_frames(&decoder,
            pcm + (size_t)read_frames * channels, frames64 - read_frames, &n);
        if (read_result != MA_SUCCESS || !n) break;
        read_frames += n;
    }
    ma_decoder_uninit(&decoder);
    if (read_frames != frames64)
    {
        MU_FREE(pcm);
        return MU_AUDIO_DECODE_ERROR;
    }
    return mu_audio__load_pcm_owned(ctx, pcm, frames, rate, channels, out_asset);
}

MU_API mu_audio_result mu_audio_asset_unload(mu_audio_context *ctx, mu_weak_handle asset)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (asset.id >= MU_AUDIO_MAX_ASSETS || !asset.generation ||
        ctx->asset_generation[asset.id] != asset.generation ||
        ctx->asset_producer_state[asset.id] == 0u)
        return MU_AUDIO_STALE_HANDLE;
    if (ctx->asset_producer_state[asset.id] == 2u) return MU_AUDIO_ASSET_BUSY;
    mu_audio_command c;
    MU_MEMSET(&c, 0, sizeof(c));
    c.type = 2u; c.index = asset.id; c.generation = asset.generation;
    if (!mu_audio__push(ctx, &c)) return MU_AUDIO_COMMAND_QUEUE_FULL;
    ctx->asset_producer_state[asset.id] = 2u;
    return MU_AUDIO_OK;
}

MU_API uint32_t mu_audio_collect(mu_audio_context *ctx)
{
    if (!ctx || !ctx->initialized) return 0u;
    mu_audio_reclaim item;
    uint32_t count = 0;
    while (mu_spsc_pop(&ctx->reclaimed_assets, &item))
    {
        if (item.index < MU_AUDIO_MAX_ASSETS &&
            ctx->asset_generation[item.index] == item.generation &&
            ctx->asset_producer_state[item.index] == 2u)
        {
            if (ctx->asset_owned_pcm[item.index]) MU_FREE(ctx->asset_owned_pcm[item.index]);
            ctx->asset_owned_pcm[item.index] = NULL;
            ctx->asset_producer_state[item.index] = 0u;
            ++count;
        }
    }
    return count;
}

MU_API mu_audio_result mu_audio_play(mu_audio_context *ctx,
    const mu_audio_play_desc *desc, mu_weak_handle *out_voice)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (!desc || !out_voice || desc->asset.id >= MU_AUDIO_MAX_ASSETS ||
        desc->bus >= MU_AUDIO_MAX_BUSES || !desc->asset.generation ||
        !mu_audio__valid_gain(desc->gain) ||
        !mu_audio__finite(desc->pan) || desc->pan < -1.0f || desc->pan > 1.0f ||
        !mu_audio__valid_pitch(desc->pitch)) return MU_AUDIO_INVALID_ARGUMENT;
    uint32_t a = desc->asset.id;
    if (ctx->asset_generation[a] != desc->asset.generation || ctx->asset_producer_state[a] != 1u)
        return MU_AUDIO_STALE_HANDLE;
    uint32_t id = ctx->voice_cursor;
    uint32_t generation = ctx->voice_generation[id] + 1u;
    if (!generation) generation = 1u;
    mu_audio_command c;
    MU_MEMSET(&c, 0, sizeof(c));
    c.type = 3u; c.index = id; c.generation = generation;
    c.asset_id = desc->asset.id;
    c.asset_generation = desc->asset.generation;
    c.bus = desc->bus; c.loop = desc->loop != 0u;
    c.frames = desc->fade_in_frames;
    c.gain = desc->gain; c.pan = desc->pan; c.pitch = desc->pitch;
    if (!mu_audio__push(ctx, &c)) return MU_AUDIO_COMMAND_QUEUE_FULL;
    ctx->voice_generation[id] = generation;
    ctx->voice_cursor = (id + 1u) % MU_AUDIO_MAX_VOICES;
    out_voice->id = id;
    out_voice->generation = generation;
    return MU_AUDIO_OK;
}

MU_API mu_audio_result mu_audio_stop(mu_audio_context *ctx, mu_weak_handle voice)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (voice.id >= MU_AUDIO_MAX_VOICES || !voice.generation ||
        ctx->voice_generation[voice.id] != voice.generation) return MU_AUDIO_STALE_HANDLE;
    mu_audio_command c;
    MU_MEMSET(&c, 0, sizeof(c));
    c.type = 4u; c.index = voice.id; c.generation = voice.generation;
    return mu_audio__push(ctx, &c) ? MU_AUDIO_OK : MU_AUDIO_COMMAND_QUEUE_FULL;
}

MU_API mu_audio_result mu_audio_voice_params(mu_audio_context *ctx,
    mu_weak_handle voice, float gain, float pan, float pitch)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (voice.id >= MU_AUDIO_MAX_VOICES || !voice.generation ||
        ctx->voice_generation[voice.id] != voice.generation) return MU_AUDIO_STALE_HANDLE;
    if (!mu_audio__valid_gain(gain) || !mu_audio__finite(pan) ||
        pan < -1.0f || pan > 1.0f || !mu_audio__valid_pitch(pitch))
        return MU_AUDIO_INVALID_ARGUMENT;
    mu_audio_command c;
    MU_MEMSET(&c, 0, sizeof(c));
    c.type = 5u; c.index = voice.id; c.generation = voice.generation;
    c.gain = gain; c.pan = pan; c.pitch = pitch;
    return mu_audio__push(ctx, &c) ? MU_AUDIO_OK : MU_AUDIO_COMMAND_QUEUE_FULL;
}

MU_API mu_audio_result mu_audio_voice_fade(mu_audio_context *ctx,
    mu_weak_handle voice, float target_gain, uint32_t ramp_frames)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (voice.id >= MU_AUDIO_MAX_VOICES || !voice.generation ||
        ctx->voice_generation[voice.id] != voice.generation) return MU_AUDIO_STALE_HANDLE;
    if (!mu_audio__valid_gain(target_gain)) return MU_AUDIO_INVALID_ARGUMENT;
    mu_audio_command c;
    MU_MEMSET(&c, 0, sizeof(c));
    c.type = 8u; c.index = voice.id; c.generation = voice.generation;
    c.gain = target_gain; c.frames = ramp_frames;
    return mu_audio__push(ctx, &c) ? MU_AUDIO_OK : MU_AUDIO_COMMAND_QUEUE_FULL;
}

MU_API mu_audio_result mu_audio_stop_fade(mu_audio_context *ctx,
    mu_weak_handle voice, uint32_t ramp_frames)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (voice.id >= MU_AUDIO_MAX_VOICES || !voice.generation ||
        ctx->voice_generation[voice.id] != voice.generation) return MU_AUDIO_STALE_HANDLE;
    mu_audio_command c;
    MU_MEMSET(&c, 0, sizeof(c));
    c.type = 9u; c.index = voice.id; c.generation = voice.generation;
    c.frames = ramp_frames;
    return mu_audio__push(ctx, &c) ? MU_AUDIO_OK : MU_AUDIO_COMMAND_QUEUE_FULL;
}

MU_API mu_audio_result mu_audio_set_bus_gain(mu_audio_context *ctx, uint32_t bus, float gain)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (bus >= MU_AUDIO_MAX_BUSES || !mu_audio__valid_gain(gain))
        return MU_AUDIO_INVALID_ARGUMENT;
    mu_audio_command c;
    MU_MEMSET(&c, 0, sizeof(c));
    c.type = 6u; c.index = bus; c.gain = gain;
    return mu_audio__push(ctx, &c) ? MU_AUDIO_OK : MU_AUDIO_COMMAND_QUEUE_FULL;
}

MU_API mu_audio_result mu_audio_set_master_gain(mu_audio_context *ctx, float gain)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (!mu_audio__valid_gain(gain)) return MU_AUDIO_INVALID_ARGUMENT;
    mu_audio_command c;
    MU_MEMSET(&c, 0, sizeof(c));
    c.type = 7u; c.gain = gain;
    return mu_audio__push(ctx, &c) ? MU_AUDIO_OK : MU_AUDIO_COMMAND_QUEUE_FULL;
}

MU_API mu_audio_result mu_audio_group_create(mu_audio_context *ctx, mu_weak_handle *out_group)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (!out_group) return MU_AUDIO_INVALID_ARGUMENT;
    uint32_t id = ctx->group_cursor, checked = 0;
    while (checked < MU_AUDIO_MAX_GROUPS && ctx->group_producer_state[id])
    {
        id = (id + 1u) % MU_AUDIO_MAX_GROUPS;
        ++checked;
    }
    if (checked == MU_AUDIO_MAX_GROUPS) return MU_AUDIO_CAPACITY_EXHAUSTED;
    uint32_t generation = ctx->group_generation[id] + 1u;
    if (!generation) generation = 1u;
    mu_audio_command c;
    MU_MEMSET(&c, 0, sizeof(c));
    c.type = 10u; c.index = id; c.generation = generation;
    if (!mu_audio__push(ctx, &c)) return MU_AUDIO_COMMAND_QUEUE_FULL;
    ctx->group_generation[id] = generation;
    ctx->group_producer_state[id] = 1u;
    ctx->group_cursor = (id + 1u) % MU_AUDIO_MAX_GROUPS;
    out_group->id = id; out_group->generation = generation;
    return MU_AUDIO_OK;
}

static int mu_audio__valid_group(const mu_audio_context *ctx, mu_weak_handle group)
{
    return group.id < MU_AUDIO_MAX_GROUPS && group.generation &&
        ctx->group_generation[group.id] == group.generation &&
        ctx->group_producer_state[group.id] == 1u;
}

MU_API mu_audio_result mu_audio_group_destroy(mu_audio_context *ctx, mu_weak_handle group)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (!mu_audio__valid_group(ctx, group)) return MU_AUDIO_STALE_HANDLE;
    mu_audio_command c;
    MU_MEMSET(&c, 0, sizeof(c));
    c.type = 11u; c.index = group.id; c.generation = group.generation;
    if (!mu_audio__push(ctx, &c)) return MU_AUDIO_COMMAND_QUEUE_FULL;
    ctx->group_producer_state[group.id] = 0u;
    return MU_AUDIO_OK;
}

MU_API mu_audio_result mu_audio_group_add_voice(mu_audio_context *ctx,
    mu_weak_handle group, mu_weak_handle voice)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (!mu_audio__valid_group(ctx, group)) return MU_AUDIO_STALE_HANDLE;
    if (voice.id >= MU_AUDIO_MAX_VOICES || !voice.generation ||
        ctx->voice_generation[voice.id] != voice.generation) return MU_AUDIO_STALE_HANDLE;
    mu_audio_command c;
    MU_MEMSET(&c, 0, sizeof(c));
    c.type = 12u; c.index = group.id; c.generation = group.generation;
    c.asset_id = voice.id; c.asset_generation = voice.generation;
    return mu_audio__push(ctx, &c) ? MU_AUDIO_OK : MU_AUDIO_COMMAND_QUEUE_FULL;
}

MU_API mu_audio_result mu_audio_group_stop(mu_audio_context *ctx, mu_weak_handle group)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (!mu_audio__valid_group(ctx, group)) return MU_AUDIO_STALE_HANDLE;
    mu_audio_command c;
    MU_MEMSET(&c, 0, sizeof(c));
    c.type = 13u; c.index = group.id; c.generation = group.generation;
    return mu_audio__push(ctx, &c) ? MU_AUDIO_OK : MU_AUDIO_COMMAND_QUEUE_FULL;
}

MU_API mu_audio_result mu_audio_group_stop_fade(mu_audio_context *ctx,
    mu_weak_handle group, uint32_t ramp_frames)
{
    if (!ctx || !ctx->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (!mu_audio__valid_group(ctx, group)) return MU_AUDIO_STALE_HANDLE;
    mu_audio_command c;
    MU_MEMSET(&c, 0, sizeof(c));
    c.type = 14u; c.index = group.id; c.generation = group.generation;
    c.frames = ramp_frames;
    return mu_audio__push(ctx, &c) ? MU_AUDIO_OK : MU_AUDIO_COMMAND_QUEUE_FULL;
}

MU_API uint32_t mu_audio_group_voice_count(const mu_audio_context *ctx, mu_weak_handle group)
{
    if (!ctx || !ctx->initialized || !mu_audio__valid_group(ctx, group)) return 0u;
    return mu_atomic32_load_acquire(&ctx->group_count_snapshot[group.id]);
}

static void mu_audio__remove_asset_voices(mu_audio_context *ctx, uint32_t asset, uint32_t generation)
{
    uint32_t i = 0;
    while (i < ctx->oneshot_count)
    {
        uint32_t id = ctx->oneshot_ids[i];
        if (ctx->voice_asset_id[id] == asset && ctx->voice_asset_generation[id] == generation)
            mu_audio__remove_voice(ctx, id);
        else ++i;
    }
    i = 0;
    while (i < ctx->loop_count)
    {
        uint32_t id = ctx->loop_ids[i];
        if (ctx->voice_asset_id[id] == asset && ctx->voice_asset_generation[id] == generation)
            mu_audio__remove_voice(ctx, id);
        else ++i;
    }
}

static void mu_audio__consume_commands(mu_audio_context *ctx)
{
    mu_audio_command batch[MU_AUDIO_COMMAND_BATCH];
    for (;;)
    {
        uint32_t n = mu_spsc_pop_batch(&ctx->commands, batch, MU_AUDIO_COMMAND_BATCH);
        if (!n) break;
        for (uint32_t j = 0; j < n; ++j)
        {
            mu_audio_command *c = &batch[j];
            if (c->type == 1u && c->index < MU_AUDIO_MAX_ASSETS)
            {
                ctx->asset_pcm[c->index] = c->samples;
                ctx->asset_frames[c->index] = c->frames;
                ctx->asset_rate[c->index] = c->sample_rate;
                ctx->asset_channels[c->index] = c->channels;
                ctx->asset_audio_generation[c->index] = c->generation;
            }
            else if (c->type == 2u && c->index < MU_AUDIO_MAX_ASSETS &&
                ctx->asset_audio_generation[c->index] == c->generation)
            {
                mu_audio__remove_asset_voices(ctx, c->index, c->generation);
                mu_audio_reclaim retired = { c->index, c->generation };
                /* Reclaim capacity is >= asset capacity; slots cannot be reused
                   before collection, so this queue cannot fill under the API contract. */
                int reclaimed = mu_spsc_push(&ctx->reclaimed_assets, &retired);
                MU_ASSERT(reclaimed && "mu_audio reclaim capacity invariant violated");
                if (reclaimed)
                {
                    ctx->asset_pcm[c->index] = NULL;
                    ctx->asset_frames[c->index] = 0u;
                    ctx->asset_audio_generation[c->index] = 0u;
                }
            }
            else if (c->type == 3u && c->index < MU_AUDIO_MAX_VOICES &&
                c->asset_id < MU_AUDIO_MAX_ASSETS &&
                ctx->asset_audio_generation[c->asset_id] == c->asset_generation &&
                ctx->asset_pcm[c->asset_id])
            {
                uint32_t id = c->index;
                if (ctx->voice_kind[id]) mu_audio__remove_voice(ctx, id);
                uint32_t a = c->asset_id;
                ctx->voice_pcm[id] = ctx->asset_pcm[a];
                ctx->voice_frames[id] = ctx->asset_frames[a];
                ctx->voice_channels[id] = ctx->asset_channels[a];
                ctx->voice_asset_id[id] = a;
                ctx->voice_asset_generation[id] = c->asset_generation;
                ctx->voice_audio_generation[id] = c->generation;
                ctx->voice_bus[id] = c->bus;
                ctx->voice_cursor_frames[id] = 0.0f;
                ctx->voice_step[id] = ((float)ctx->asset_rate[a] / (float)ctx->output_rate) * c->pitch;
                ctx->voice_gain[id] = c->gain;
                ctx->voice_pan[id] = c->pan;
                mu_audio__calc_gains(ctx, id);
                if (c->frames)
                {
                    ctx->voice_gain_l[id] = 0.0f;
                    ctx->voice_gain_r[id] = 0.0f;
                    ctx->voice_gain_delta_l[id] = ctx->voice_gain_target_l[id] / (float)c->frames;
                    ctx->voice_gain_delta_r[id] = ctx->voice_gain_target_r[id] / (float)c->frames;
                    ctx->voice_ramp_remaining[id] = c->frames;
                }
                if (c->loop)
                {
                    uint32_t p = ctx->loop_count++;
                    ctx->loop_ids[p] = id; ctx->voice_pos_in_kind[id] = p; ctx->voice_kind[id] = 2u;
                }
                else
                {
                    uint32_t p = ctx->oneshot_count++;
                    ctx->oneshot_ids[p] = id; ctx->voice_pos_in_kind[id] = p; ctx->voice_kind[id] = 1u;
                }
            }
            else if (c->type == 4u && c->index < MU_AUDIO_MAX_VOICES &&
                ctx->voice_audio_generation[c->index] == c->generation && ctx->voice_kind[c->index])
            {
                mu_audio__remove_voice(ctx, c->index);
            }
            else if (c->type == 5u && c->index < MU_AUDIO_MAX_VOICES &&
                ctx->voice_audio_generation[c->index] == c->generation && ctx->voice_kind[c->index])
            {
                uint32_t id = c->index;
                ctx->voice_gain[id] = c->gain; ctx->voice_pan[id] = c->pan;
                ctx->voice_step[id] = ((float)ctx->asset_rate[ctx->voice_asset_id[id]] / (float)ctx->output_rate) * c->pitch;
                mu_audio__calc_gains(ctx, id);
            }
            else if ((c->type == 8u || c->type == 9u) && c->index < MU_AUDIO_MAX_VOICES &&
                ctx->voice_audio_generation[c->index] == c->generation && ctx->voice_kind[c->index])
            {
                uint32_t id = c->index;
                float gain = (c->type == 8u) ? c->gain : 0.0f;
                mu_audio__set_gain_target(ctx, id, gain, c->frames, c->type == 9u);
            }
            else if (c->type == 6u && c->index < MU_AUDIO_MAX_BUSES)
            {
                float old_bus_gain = ctx->bus_gain[c->index];
                ctx->bus_gain[c->index] = c->gain;
                for (uint32_t k = 0; k < ctx->oneshot_count; ++k)
                {
                    uint32_t id = ctx->oneshot_ids[k];
                    if (ctx->voice_bus[id] == c->index)
                        mu_audio__retarget_bus_voice(ctx, id, old_bus_gain, c->gain);
                }
                for (uint32_t k = 0; k < ctx->loop_count; ++k)
                {
                    uint32_t id = ctx->loop_ids[k];
                    if (ctx->voice_bus[id] == c->index)
                        mu_audio__retarget_bus_voice(ctx, id, old_bus_gain, c->gain);
                }
            }
            else if (c->type == 7u) ctx->master_gain = c->gain;
            else if (c->type == 10u && c->index < MU_AUDIO_MAX_GROUPS)
            {
                ctx->group_audio_generation[c->index] = c->generation;
                ctx->group_voice_count[c->index] = 0u;
                mu_atomic32_store_release(&ctx->group_count_snapshot[c->index], 0u);
            }
            else if (c->type == 11u && c->index < MU_AUDIO_MAX_GROUPS &&
                ctx->group_audio_generation[c->index] == c->generation)
            {
                while (ctx->group_voice_count[c->index])
                {
                    uint32_t voice_id = ctx->group_voice_ids[c->index][ctx->group_voice_count[c->index] - 1u];
                    mu_audio__group_remove_voice(ctx, c->index, voice_id);
                }
                ctx->group_audio_generation[c->index] = 0u;
            }
            else if (c->type == 12u && c->index < MU_AUDIO_MAX_GROUPS &&
                c->asset_id < MU_AUDIO_MAX_VOICES &&
                ctx->group_audio_generation[c->index] == c->generation &&
                ctx->voice_audio_generation[c->asset_id] == c->asset_generation &&
                ctx->voice_kind[c->asset_id] &&
                ctx->voice_group_pos[c->index][c->asset_id] == UINT32_MAX)
            {
                uint32_t count = ctx->group_voice_count[c->index]++;
                ctx->group_voice_ids[c->index][count] = c->asset_id;
                ctx->voice_group_pos[c->index][c->asset_id] = count;
                mu_atomic32_store_release(&ctx->group_count_snapshot[c->index], count + 1u);
            }
            else if (c->type == 13u && c->index < MU_AUDIO_MAX_GROUPS &&
                ctx->group_audio_generation[c->index] == c->generation)
            {
                while (ctx->group_voice_count[c->index])
                {
                    uint32_t voice_id = ctx->group_voice_ids[c->index][ctx->group_voice_count[c->index] - 1u];
                    mu_audio__remove_voice(ctx, voice_id);
                }
            }
            else if (c->type == 14u && c->index < MU_AUDIO_MAX_GROUPS &&
                ctx->group_audio_generation[c->index] == c->generation)
            {
                uint32_t count = ctx->group_voice_count[c->index];
                for (uint32_t k = 0; k < count; ++k)
                {
                    uint32_t voice_id = ctx->group_voice_ids[c->index][k];
                    mu_audio__set_gain_target(ctx, voice_id, 0.0f, c->frames, 1u);
                }
            }
        }
    }
}

MU_API void mu_audio_render(mu_audio_context *ctx, float *stereo_out, uint32_t frames)
{
    if (!ctx || !ctx->initialized || !stereo_out || !frames) return;
#if SIZE_MAX < UINT64_MAX
    if ((size_t)frames > SIZE_MAX / (2u * sizeof(float))) return;
#endif
    MU_MEMSET(stereo_out, 0, (size_t)frames * 2u * sizeof(float));
    mu_audio__consume_commands(ctx);
    mu_audio__mix_loops(ctx, stereo_out, frames);
    mu_audio__mix_oneshots(ctx, stereo_out, frames);
    if (ctx->master_gain != 1.0f)
        for (size_t i = 0, n = (size_t)frames * 2u; i < n; ++i) stereo_out[i] *= ctx->master_gain;
    mu_atomic32_store_release(&ctx->active_voice_snapshot, ctx->oneshot_count + ctx->loop_count);
}

MU_API uint32_t mu_audio_active_voices(const mu_audio_context *ctx)
{
    return ctx ? mu_atomic32_load_acquire(&ctx->active_voice_snapshot) : 0u;
}

static uint32_t mu_audio__f2u(float f)
{
    uint32_t u;
    MU_MEMCPY(&u, &f, sizeof(u));
    return u;
}

static float mu_audio__u2f(uint32_t u)
{
    float f;
    MU_MEMCPY(&f, &u, sizeof(f));
    return f;
}

static ma_aaudio_input_preset mu_audio__map_preset(mu_audio_input_preset p)
{
    switch (p)
    {
    case MU_AUDIO_INPUT_GENERIC:             return ma_aaudio_input_preset_generic;
    case MU_AUDIO_INPUT_CAMCORDER:           return ma_aaudio_input_preset_camcorder;
    case MU_AUDIO_INPUT_VOICE_RECOGNITION:   return ma_aaudio_input_preset_voice_recognition;
    case MU_AUDIO_INPUT_VOICE_COMMUNICATION: return ma_aaudio_input_preset_voice_communication;
    case MU_AUDIO_INPUT_UNPROCESSED:         return ma_aaudio_input_preset_unprocessed;
    case MU_AUDIO_INPUT_VOICE_PERFORMANCE:   return ma_aaudio_input_preset_voice_performance;
    case MU_AUDIO_INPUT_DEFAULT:
    default:                                 return ma_aaudio_input_preset_default;
    }
}

MU_API uint32_t mu_audio_capture_push_samples(mu_audio_capture *cap,
    const float *samples, uint32_t sample_count)
{
    if (!cap || !cap->initialized || !samples || !sample_count) return 0u;
    if (mu_atomic32_load_relaxed(&cap->paused)) return 0u;
    float g = mu_audio__u2f(mu_atomic32_load_relaxed(&cap->gain_bits));
    if (g == 1.0f) return mu_spsc_push_batch(&cap->spsc, samples, sample_count);

    float scaled[1024];
    uint32_t pushed_total = 0u;
    uint32_t pos = 0u;
    while (pos < sample_count)
    {
        uint32_t n = sample_count - pos;
        if (n > 1024u) n = 1024u;
        for (uint32_t i = 0u; i < n; ++i) scaled[i] = samples[pos + i] * g;
        uint32_t pushed = mu_spsc_push_batch(&cap->spsc, scaled, n);
        pushed_total += pushed;
        if (pushed < n) break;
        pos += n;
    }
    return pushed_total;
}

static void mu_audio__capture_callback(ma_device *device, void *output,
                                       const void *input, ma_uint32 frames)
{
    (void)output;
    mu_audio_capture *cap = (mu_audio_capture *)device->pUserData;
    if (!input || !frames) return;
    (void)mu_audio_capture_push_samples(cap, (const float *)input,
                                        (uint32_t)frames * cap->channels);
}

static mu_audio_result mu_audio__capture_setup(mu_audio_capture *cap,
    const mu_audio_capture_config *config)
{
    uint32_t rate = (config && config->sample_rate) ? config->sample_rate : 48000u;
    uint32_t ch   = (config && config->channels) ? config->channels : 1u;
    if (!mu_audio__valid_rate(rate) || (ch != 1u && ch != 2u))
        return MU_AUDIO_INVALID_ARGUMENT;
    float gain = (config && config->gain > 0.0f) ? config->gain : 1.0f;
    if (!mu_audio__valid_gain(gain)) return MU_AUDIO_INVALID_ARGUMENT;
    cap->sample_rate = rate;
    cap->channels = ch;
    cap->preset = config ? config->preset : MU_AUDIO_INPUT_DEFAULT;
    mu_atomic32_init(&cap->paused, 0u);
    mu_atomic32_init(&cap->gain_bits, mu_audio__f2u(gain));
    cap->initialized = 1u;
    return MU_AUDIO_OK;
}

MU_API mu_audio_result mu_audio_capture_init(mu_audio_capture *cap,
    const mu_audio_capture_config *config, uint32_t ring_capacity_samples)
{
    if (!cap || !ring_capacity_samples) return MU_AUDIO_INVALID_ARGUMENT;
    MU_MEMSET(cap, 0, sizeof(*cap));
    mu_audio_result r = mu_audio__capture_setup(cap, config);
    if (r != MU_AUDIO_OK) return r;
    if (!mu_spsc_init(&cap->spsc, (uint32_t)sizeof(float), ring_capacity_samples))
    {
        cap->initialized = 0u;
        return MU_AUDIO_INVALID_ARGUMENT;
    }
    cap->ring_capacity = mu_spsc_capacity(&cap->spsc);
    return MU_AUDIO_OK;
}

MU_API mu_audio_result mu_audio_capture_init_static(mu_audio_capture *cap,
    const mu_audio_capture_config *config, float *ring_buf, uint32_t ring_capacity_samples)
{
    if (!cap || !ring_buf || !ring_capacity_samples) return MU_AUDIO_INVALID_ARGUMENT;
    MU_MEMSET(cap, 0, sizeof(*cap));
    mu_audio_result r = mu_audio__capture_setup(cap, config);
    if (r != MU_AUDIO_OK) return r;
    if (!mu_spsc_init_static(&cap->spsc, ring_buf, (uint32_t)sizeof(float), ring_capacity_samples))
    {
        cap->initialized = 0u;
        return MU_AUDIO_INVALID_ARGUMENT;
    }
    cap->ring_capacity = ring_capacity_samples;
    return MU_AUDIO_OK;
}

MU_API mu_audio_result mu_audio_capture_start(mu_audio_capture *cap)
{
    if (!cap || !cap->initialized) return MU_AUDIO_NOT_INITIALIZED;
    if (cap->device_started) return MU_AUDIO_INVALID_ARGUMENT;
    ma_device_config cfg = ma_device_config_init(ma_device_type_capture);
    cfg.capture.format = ma_format_f32;
    cfg.capture.channels = cap->channels;
    cfg.sampleRate = cap->sample_rate;
    cfg.aaudio.inputPreset = mu_audio__map_preset(cap->preset);
    cfg.dataCallback = mu_audio__capture_callback;
    cfg.pUserData = cap;
    if (ma_device_init(NULL, &cfg, &cap->device) != MA_SUCCESS) return MU_AUDIO_DEVICE_ERROR;
    if (ma_device_start(&cap->device) != MA_SUCCESS)
    {
        ma_device_uninit(&cap->device);
        return MU_AUDIO_DEVICE_ERROR;
    }
    cap->device_started = 1u;
    return MU_AUDIO_OK;
}

MU_API void mu_audio_capture_shutdown(mu_audio_capture *cap)
{
    if (!cap || !cap->initialized) return;
    if (cap->device_started) ma_device_uninit(&cap->device);
    mu_spsc_destroy(&cap->spsc);
    cap->initialized = 0u;
    cap->device_started = 0u;
}

MU_API void mu_audio_capture_set_paused(mu_audio_capture *cap, uint32_t paused)
{
    if (!cap || !cap->initialized) return;
    mu_atomic32_store_relaxed(&cap->paused, paused ? 1u : 0u);
}

MU_API void mu_audio_capture_set_gain(mu_audio_capture *cap, float gain)
{
    if (!cap || !cap->initialized || !mu_audio__valid_gain(gain)) return;
    mu_atomic32_store_relaxed(&cap->gain_bits, mu_audio__f2u(gain));
}

MU_API uint32_t mu_audio_capture_read(mu_audio_capture *cap,
    float *out_samples, uint32_t max_samples)
{
    if (!cap || !cap->initialized || !out_samples || !max_samples) return 0u;
    return mu_spsc_pop_batch(&cap->spsc, out_samples, max_samples);
}

MU_API uint32_t mu_audio_capture_available(const mu_audio_capture *cap)
{
    if (!cap || !cap->initialized) return 0u;
    return mu_spsc_count(&cap->spsc);
}

#endif /* MU_AUDIO_IMPLEMENTATION */
#endif /* MU_AUDIO_H */
