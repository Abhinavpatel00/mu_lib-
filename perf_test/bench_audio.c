#define MU_AUDIO_MAX_VOICES 128u
#define MU_AUDIO_MAX_ASSETS 4u
#define MU_AUDIO_RECLAIM_CAPACITY 4u
#define MU_AUDIO_COMMAND_CAPACITY 256u
#define MU_AUDIO_COMMAND_BATCH 32u
#define MU_AUDIO_IMPLEMENTATION
#include "../mu/mu_audio.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static mu_audio_context audio;
static float pcm[4096];
static float output[1024 * 2];

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void run_case(uint32_t voices, uint32_t block_frames)
{
    mu_audio_config cfg = { 48000u };
    if (mu_audio_init(&audio, &cfg) != MU_AUDIO_OK) exit(2);
    mu_weak_handle asset;
    if (mu_audio_asset_load_pcm(&audio, pcm, 4096u, 48000u, 1u, &asset) != MU_AUDIO_OK) exit(2);
    mu_audio_play_desc desc = { asset, 0.05f, 0.0f, 1.0f, 0u, 1u, 0u };
    for (uint32_t i = 0; i < voices; ++i)
    {
        mu_weak_handle voice;
        if (mu_audio_play(&audio, &desc, &voice) != MU_AUDIO_OK) exit(2);
    }
    mu_audio_render(&audio, output, block_frames); /* consume setup commands */
    for (uint32_t i = 0; i < 50u; ++i) mu_audio_render(&audio, output, block_frames);

    enum { REPS = 7, ITERS = 250 };
    uint64_t samples[REPS];
    volatile float checksum = 0.0f;
    for (uint32_t rep = 0; rep < REPS; ++rep)
    {
        uint64_t begin = now_ns();
        for (uint32_t i = 0; i < ITERS; ++i)
        {
            mu_audio_render(&audio, output, block_frames);
            checksum += output[(i * 2u) % (block_frames * 2u)];
        }
        samples[rep] = (now_ns() - begin) / ITERS;
    }
    qsort(samples, REPS, sizeof(samples[0]), cmp_u64);
    double ns_per_callback = (double)samples[REPS / 2];
    double ns_per_voice_frame = ns_per_callback / ((double)voices * block_frames);
    printf("voices=%3u block=%4u median_ns=%10.1f ns/voice-frame=%8.3f checksum=%g\n",
        voices, block_frames, ns_per_callback, ns_per_voice_frame, (double)checksum);
    mu_audio_shutdown(&audio);
}

int main(void)
{
    for (uint32_t i = 0; i < 4096u; ++i)
        pcm[i] = 0.5f * sinf((float)i * 0.01745329251994329577f);
    const uint32_t voices[] = { 1u, 16u, 64u, 128u };
    const uint32_t blocks[] = { 64u, 256u, 1024u };
    for (uint32_t b = 0; b < sizeof(blocks) / sizeof(blocks[0]); ++b)
        for (uint32_t v = 0; v < sizeof(voices) / sizeof(voices[0]); ++v)
            run_case(voices[v], blocks[b]);
    return 0;
}
