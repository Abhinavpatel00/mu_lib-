#define MU_AUDIO_MAX_VOICES 8u
#define MU_AUDIO_MAX_ASSETS 16u
#define MU_AUDIO_RECLAIM_CAPACITY 16u
#define MU_AUDIO_COMMAND_CAPACITY 32u
#define MU_AUDIO_COMMAND_BATCH 8u
#define MU_AUDIO_IMPLEMENTATION
#include "../mu/mu_audio.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>

static mu_audio_context audio;

typedef struct audio_worker_state
{
    mu_audio_context *audio;
    mu_atomic32_t done;
} audio_worker_state;

static void *audio_consumer(void *user)
{
    audio_worker_state *state = (audio_worker_state *)user;
    float block[64 * 2];
    do {
        mu_audio_render(state->audio, block, 64u);
    } while (!mu_atomic32_load_acquire(&state->done) || !mu_spsc_empty(&state->audio->commands));
    return NULL;
}

static void nearf(float got, float want)
{
    assert(fabsf(got - want) < 0.0002f);
}

static void put_u16(FILE *f, unsigned v)
{
    fputc((int)(v & 255u), f); fputc((int)((v >> 8) & 255u), f);
}

static void put_u32(FILE *f, unsigned v)
{
    put_u16(f, v & 65535u); put_u16(f, v >> 16);
}

static void write_wav_fixture(const char *path)
{
    const short pcm[4] = { 0, 16384, -16384, 0 };
    FILE *f = fopen(path, "wb");
    assert(f);
    fwrite("RIFF", 1, 4, f); put_u32(f, 36u + sizeof pcm); fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f); put_u32(f, 16); put_u16(f, 1); put_u16(f, 1);
    put_u32(f, 48000); put_u32(f, 96000); put_u16(f, 2); put_u16(f, 16);
    fwrite("data", 1, 4, f); put_u32(f, sizeof pcm);
    for (unsigned i = 0; i < 4; ++i) put_u16(f, (unsigned)(unsigned short)pcm[i]);
    assert(fclose(f) == 0);
}

int main(void)
{
    mu_audio_config config = { 48000u };
    assert(mu_audio_init(&audio, &config) == MU_AUDIO_OK);

    /* Asset input is copied and safe to edit/free immediately after load. */
    float source[] = { 1.0f, 0.5f, -0.5f, 0.0f };
    mu_weak_handle asset;
    assert(mu_audio_asset_load_pcm(&audio, source, 4u, 48000u, 1u, &asset) == MU_AUDIO_OK);
    source[0] = 77.0f;

    mu_audio_play_desc play = { asset, 1.0f, 0.0f, 1.0f, 0u, 0u, 0u };
    mu_weak_handle voice;
    assert(mu_audio_play(&audio, &play, &voice) == MU_AUDIO_OK);
    float out[16];
    mu_audio_render(&audio, out, 4u);
    nearf(out[0], 1.0f); nearf(out[1], 1.0f);
    nearf(out[2], 0.5f); nearf(out[3], 0.5f);
    nearf(out[4], -0.5f); nearf(out[5], -0.5f);
    nearf(out[6], 0.0f); nearf(out[7], 0.0f);
    assert(mu_audio_active_voices(&audio) == 0u);

    /* Fade-in, gain ramp, and stop-fade are sample-count exact and click-free. */
    float fade_pcm[16];
    for (unsigned i = 0; i < 16u; ++i) fade_pcm[i] = 1.0f;
    mu_weak_handle fade_asset;
    assert(mu_audio_asset_load_pcm(&audio, fade_pcm, 16u, 48000u, 1u, &fade_asset) == MU_AUDIO_OK);
    play.asset = fade_asset; play.loop = 1u; play.bus = 0u; play.gain = 1.0f;
    play.pan = 0.0f; play.fade_in_frames = 4u;
    mu_weak_handle fade_voice;
    assert(mu_audio_play(&audio, &play, &fade_voice) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 6u);
    nearf(out[0], 0.0f); nearf(out[2], 0.25f); nearf(out[4], 0.5f);
    nearf(out[6], 0.75f); nearf(out[8], 1.0f); nearf(out[10], 1.0f);
    assert(mu_audio_voice_fade(&audio, fade_voice, 0.5f, 2u) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 2u);
    nearf(out[0], 1.0f); nearf(out[2], 0.75f);
    assert(mu_audio_set_bus_gain(&audio, 0u, 0.5f) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 1u);
    nearf(out[0], 0.25f);
    assert(mu_audio_stop_fade(&audio, fade_voice, 2u) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 2u);
    nearf(out[0], 0.25f); nearf(out[2], 0.125f);
    assert(mu_audio_active_voices(&audio) == 0u);
    assert(mu_audio_set_bus_gain(&audio, 0u, 1.0f) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 1u);
    play.fade_in_frames = 0u;
    assert(mu_audio_play(&audio, &play, &fade_voice) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 1u);
    assert(mu_audio_stop_fade(&audio, fade_voice, 4u) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 2u);
    nearf(out[0], 1.0f); nearf(out[2], 0.75f);
    assert(mu_audio_active_voices(&audio) == 1u);
    mu_audio_render(&audio, out, 2u);
    nearf(out[0], 0.5f); nearf(out[2], 0.25f);
    assert(mu_audio_active_voices(&audio) == 0u);

    /* SoLoud-inspired voice groups: shared fade/stop, self-pruning, detach-only destroy. */
    mu_weak_handle group, grouped_a, grouped_b;
    assert(mu_audio_group_create(&audio, &group) == MU_AUDIO_OK);
    play.asset = fade_asset; play.loop = 1u; play.gain = 1.0f; play.fade_in_frames = 0u;
    assert(mu_audio_play(&audio, &play, &grouped_a) == MU_AUDIO_OK);
    assert(mu_audio_play(&audio, &play, &grouped_b) == MU_AUDIO_OK);
    assert(mu_audio_group_add_voice(&audio, group, grouped_a) == MU_AUDIO_OK);
    assert(mu_audio_group_add_voice(&audio, group, grouped_b) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 1u);
    assert(mu_audio_group_voice_count(&audio, group) == 2u);
    assert(mu_audio_group_stop_fade(&audio, group, 2u) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 1u);
    assert(mu_audio_active_voices(&audio) == 2u);
    mu_audio_render(&audio, out, 1u);
    assert(mu_audio_active_voices(&audio) == 0u);
    assert(mu_audio_group_voice_count(&audio, group) == 0u);
    assert(mu_audio_group_destroy(&audio, group) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 1u);

    mu_weak_handle group2, detached_voice;
    assert(mu_audio_group_create(&audio, &group2) == MU_AUDIO_OK);
    assert(mu_audio_play(&audio, &play, &detached_voice) == MU_AUDIO_OK);
    assert(mu_audio_group_add_voice(&audio, group2, detached_voice) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 1u);
    assert(mu_audio_group_destroy(&audio, group2) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 1u);
    assert(mu_audio_active_voices(&audio) == 1u); /* destroy detaches, does not stop */
    assert(mu_audio_stop(&audio, detached_voice) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 1u);
    assert(mu_audio_active_voices(&audio) == 0u);

    /* Stereo loop, bus gain update, stop and deferred asset reclamation. */
    float stereo[] = { 0.25f, 0.75f, -0.25f, -0.75f };
    mu_weak_handle loop_asset;
    assert(mu_audio_asset_load_pcm(&audio, stereo, 2u, 48000u, 2u, &loop_asset) == MU_AUDIO_OK);
    play.asset = loop_asset; play.gain = 1.0f; play.pan = 0.0f; play.loop = 1u; play.bus = 3u;
    mu_weak_handle loop;
    assert(mu_audio_play(&audio, &play, &loop) == MU_AUDIO_OK);
    assert(mu_audio_set_bus_gain(&audio, 3u, 0.5f) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 1u);
    nearf(out[0], 0.125f); nearf(out[1], 0.375f);
    assert(mu_audio_active_voices(&audio) == 1u);
    assert(mu_audio_voice_params(&audio, loop, 1.0f, -1.0f, 1.0f) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 1u);
    nearf(out[0], -0.125f); nearf(out[1], 0.0f);
    assert(mu_audio_asset_unload(&audio, loop_asset) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 1u);
    nearf(out[0], 0.0f); nearf(out[1], 0.0f);
    assert(mu_audio_active_voices(&audio) == 0u);
    assert(mu_audio_collect(&audio) == 1u);
    assert(mu_audio_asset_unload(&audio, loop_asset) == MU_AUDIO_STALE_HANDLE);

    /* Voice slot reuse invalidates stale handles before commands reach callback. */
    mu_weak_handle a2;
    assert(mu_audio_asset_load_pcm(&audio, stereo, 2u, 48000u, 2u, &a2) == MU_AUDIO_OK);
    play.asset = a2; play.loop = 1u;
    mu_weak_handle first, newest;
    assert(mu_audio_play(&audio, &play, &first) == MU_AUDIO_OK);
    for (unsigned i = 0; i < MU_AUDIO_MAX_VOICES; ++i)
        assert(mu_audio_play(&audio, &play, &newest) == MU_AUDIO_OK);
    assert(mu_audio_stop(&audio, first) == MU_AUDIO_STALE_HANDLE);
    mu_audio_render(&audio, out, 1u);
    assert(mu_audio_active_voices(&audio) == MU_AUDIO_MAX_VOICES);
    assert(mu_audio_stop(&audio, newest) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 1u);
    assert(mu_audio_asset_unload(&audio, a2) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 1u);
    assert(mu_audio_collect(&audio) == 1u);

    /* Decoder path: PCM WAV is decoded to owned float samples. */
    const char *wav_path = "test_audio_fixture.wav";
    write_wav_fixture(wav_path);
    mu_weak_handle file_asset;
    assert(mu_audio_asset_load_file(&audio, wav_path, &file_asset) == MU_AUDIO_OK);
    assert(remove(wav_path) == 0);
    play.asset = file_asset; play.loop = 0u; play.bus = 0u; play.gain = 1.0f;
    assert(mu_audio_play(&audio, &play, &voice) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 4u);
    nearf(out[0], 0.0f); nearf(out[1], 0.0f);
    nearf(out[2], 0.5f); nearf(out[3], 0.5f);
    nearf(out[4], -0.5f); nearf(out[5], -0.5f);

    float slow_pcm[] = { 0.0f, 1.0f };
    mu_weak_handle slow_asset;
    assert(mu_audio_asset_load_pcm(&audio, slow_pcm, 2u, 24000u, 1u, &slow_asset) == MU_AUDIO_OK);
    play.asset = slow_asset; play.loop = 0u; play.gain = 1.0f;
    assert(mu_audio_play(&audio, &play, &voice) == MU_AUDIO_OK);
    mu_audio_render(&audio, out, 4u);
    nearf(out[0], 0.0f); nearf(out[1], 0.0f);
    nearf(out[2], 0.5f); nearf(out[3], 0.5f);
    nearf(out[4], 1.0f); nearf(out[5], 1.0f);
    nearf(out[6], 1.0f); nearf(out[7], 1.0f);

    /* Bounded queue failure is explicit and non-blocking. */
    unsigned accepted = 0;
    for (; accepted < MU_AUDIO_COMMAND_CAPACITY; ++accepted)
        if (mu_audio_set_master_gain(&audio, 1.0f) != MU_AUDIO_OK) break;
    assert(accepted == MU_AUDIO_COMMAND_CAPACITY);
    assert(mu_audio_set_master_gain(&audio, 1.0f) == MU_AUDIO_COMMAND_QUEUE_FULL);
    mu_audio_render(&audio, out, 1u);

    /* SPSC ownership stress: producer API and offline consumer run concurrently. */
    audio_worker_state worker = { &audio, { 0u } };
    mu_atomic32_init(&worker.done, 0u);
    pthread_t thread;
    assert(pthread_create(&thread, NULL, audio_consumer, &worker) == 0);
    for (uint32_t i = 0; i < 10000u; ++i)
    {
        mu_audio_result r;
        do {
            r = mu_audio_set_master_gain(&audio, (i & 1u) ? 0.99f : 1.0f);
            if (r == MU_AUDIO_COMMAND_QUEUE_FULL) mu_cpu_relax();
        } while (r == MU_AUDIO_COMMAND_QUEUE_FULL);
        assert(r == MU_AUDIO_OK);
        (void)mu_audio_active_voices(&audio);
    }
    mu_atomic32_store_release(&worker.done, 1u);
    assert(pthread_join(thread, NULL) == 0);

    mu_audio_shutdown(&audio);

    /* Capture ring + gain + pause path (offline push without device). */
    float cap_ring[64];
    mu_audio_capture cap;
    mu_audio_capture_config ccfg = { 48000u, 1u, MU_AUDIO_INPUT_UNPROCESSED, 8.0f };
    assert(mu_audio_capture_init_static(&cap, &ccfg, cap_ring, 64u) == MU_AUDIO_OK);
    float src[4] = { 0.1f, -0.2f, 0.25f, -0.5f };
    assert(mu_audio_capture_push_samples(&cap, src, 4u) == 4u);
    assert(mu_audio_capture_available(&cap) == 4u);
    float dst[4] = { 0 };
    assert(mu_audio_capture_read(&cap, dst, 4u) == 4u);
    nearf(dst[0], 0.8f); nearf(dst[1], -1.6f); nearf(dst[2], 2.0f); nearf(dst[3], -4.0f);
    mu_audio_capture_set_paused(&cap, 1u);
    assert(mu_audio_capture_push_samples(&cap, src, 4u) == 0u);
    mu_audio_capture_shutdown(&cap);

    puts("mu_audio tests: PASS");
    return 0;
}
