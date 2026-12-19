/* mu/retro.slang — PS1 snapping, bit-crushed colour & VHS tape artifacts.
 * ============================================================================
 *  Leaf-only, descriptor-free retro hardware and analog video helpers:
 *    - PS1 vertex grid snap & nearest texel-center UV snap
 *    - RGB555 / RGB666 bit-crush + ordered 4x4 Bayer dithering
 *    - VHS scanline wobble, tracking tear, chroma lag, rolling hum bar & snow
 *
 *  Rules: leaf-only, branch-free, select() instead of ?:,
 *  mad() for FMA, explicit quarter-rate-op comments.
 * ==========================================================================*/
#ifndef MU_RETRO_SLANG
#define MU_RETRO_SLANG

#include "common.slang"

/* PS1-style clip-space vertex grid snapping (guards near-zero w). */
float4 mu_ps1_snap_clip(float4 clip_pos, float2 snap_res)
{
    float  w = select(abs(clip_pos.w) > MU_EPS, clip_pos.w, MU_EPS);
    float  inv_w = mu_rcp(w);
    float2 ndc = clip_pos.xy * inv_w;
    float2 inv_snap = float2(mu_safe_rcp(snap_res.x), mu_safe_rcp(snap_res.y));
    float2 snapped = floor(mu_mad(ndc, snap_res, float2(0.5))) * inv_snap;
    return float4(snapped * w, clip_pos.z, clip_pos.w);
}

/* Snap UV to the nearest texel center of a texture of size `tex_size`. */
float2 mu_ps1_texel_snap(float2 uv, float2 tex_size)
{
    float2 inv_sz = float2(mu_safe_rcp(tex_size.x), mu_safe_rcp(tex_size.y));
    return (floor(uv * tex_size) + 0.5) * inv_sz;
}

/* Generic per-channel bit-crush (e.g. 31.0 for 5-bit, 63.0 for 6-bit). */
float3 mu_rgb_bitcrush(float3 c, float r_levels, float g_levels, float b_levels)
{
    float3 lv = max(float3(r_levels, g_levels, b_levels), float3(1.0));
    float3 inv_lv = float3(mu_rcp(lv.x), mu_rcp(lv.y), mu_rcp(lv.z));
    return floor(mu_mad(mu_saturate(c), lv, float3(0.5))) * inv_lv;
}

/* RGB555 (5/5/5-bit = 31 levels) bit-crush with ordered 4x4 Bayer dither. */
float3 mu_rgb555_dither(float3 c, float2 pixel, float dither_amt)
{
    float  d = (mu_bayer4(pixel) - 0.5) * dither_amt * (1.0 / 31.0);
    return mu_rgb_bitcrush(c + d, 31.0, 31.0, 31.0);
}

/* RGB666 (6/6/6-bit = 63 levels) bit-crush with ordered 4x4 Bayer dither. */
float3 mu_rgb666_dither(float3 c, float2 pixel, float dither_amt)
{
    float  d = (mu_bayer4(pixel) - 0.5) * dither_amt * (1.0 / 63.0);
    return mu_rgb_bitcrush(c + d, 63.0, 63.0, 63.0);
}

/* VHS horizontal scanline wobble + localized tracking-band tear. */
float2 mu_vhs_uv_jitter(float2 uv, float time, float wobble_amt,
                        float tracking_band_y, float tracking_amt)
{
    float wobble = sin(mu_mad(uv.y, 180.0, time * 14.0)) * 0.5
                 + sin(mu_mad(uv.y, 47.0, -time * 5.3)) * 0.5; /* 2 quarter-rate sin */
    float dy = abs(uv.y - tracking_band_y);
    float band = smoothstep(0.08, 0.0, dy);
    float tear = sin(mu_mad(uv.y, 320.0, time * 40.0)) * band * tracking_amt; /* 1 sin */
    return float2(uv.x + wobble * wobble_amt + tear, uv.y);
}

/* VHS horizontal chroma lag UV offset (analog bandwidth asymmetry). */
float2 mu_vhs_chroma_shift(float2 uv, float time, float shift_px, float inv_width)
{
    float flutter = mu_mad(sin(mu_mad(uv.y, 90.0, time * 7.0)), 0.35, 1.0); /* 1 sin */
    return float2(uv.x + shift_px * flutter * inv_width, uv.y);
}

/* Traveling VHS rolling hum/tracking bar multiplier [0, 1+intensity]. */
float mu_vhs_rolling_bar(float y_uv, float time, float speed,
                         float width, float intensity)
{
    float pos = frac(time * speed);
    float d = abs(y_uv - pos);
    d = min(d, 1.0 - d);
    float bar = smoothstep(max(width, 1e-3), 0.0, d);
    return mu_mad(bar, intensity, 1.0);
}

/* Subtle VHS tape luma grain / snow. */
float mu_vhs_noise_luma(float luma, float2 pixel, float time, float amount)
{
    float frame = floor(time * 24.0);
    float n = mu_hash01(uint3(uint2(pixel), uint(frame))) - 0.5;
    return mu_saturate(mu_mad(n, amount, luma));
}

#endif /* MU_RETRO_SLANG */
