/* mu/halftone.slang — print screens, overprint inks & error-free dithering.
 * ============================================================================
 *  Leaf-only, descriptor-free helpers for print/comic/risograph rendering:
 *    - rotated AM halftone dot screens (circular & elliptical)
 *    - Ben-Day comic screens
 *    - CMY / spot-ink subtractive overprint & misregistration offsets
 *    - 1-bit & multi-level ordered dithering (Bayer 4x4, IGN, blue-noise)
 *
 *  Rules: leaf-only, branch-free, select() instead of ?:,
 *  mad() for FMA, explicit quarter-rate-op comments.
 * ==========================================================================*/
#ifndef MU_HALFTONE_SLANG
#define MU_HALFTONE_SLANG

#include "common.slang"

/* Pre-rotated 2D coordinate using hoisted (cos_a, sin_a) from mu_sincos(a). */
float2 mu_halftone_rotate(float2 p, float cos_a, float sin_a)
{
    return float2(mu_mad(p.x, cos_a, -p.y * sin_a),
                  mu_mad(p.x, sin_a,  p.y * cos_a));
}

/* Rotated circular AM halftone dot screen.
 * `pixel`: screen pixel coord. `freq`: dots per pixel (e.g. 0.12 for ~8px grid).
 * `coverage`: ink coverage [0,1] (1 = solid ink, 0 = empty paper).
 * `softness`: AA transition width in cell-radius units (e.g. 0.06). */
float mu_halftone_dot(float2 pixel, float freq, float cos_a, float sin_a,
                      float coverage, float softness)
{
    float2 q = mu_halftone_rotate(pixel * freq, cos_a, sin_a);
    float2 f = frac(q) - 0.5;
    float  d = length(f);                                  /* 1 quarter-rate sqrt */
    float  r = sqrt(mu_saturate(coverage)) * 0.70710678;   /* 1 quarter-rate sqrt; area-preserving */
    return 1.0 - smoothstep(r - softness, r + softness, d);
}

/* Rotated elliptical AM halftone dot (classic chain-dot midtone bridge). */
float mu_halftone_dot_elliptic(float2 pixel, float freq, float cos_a, float sin_a,
                               float coverage, float softness)
{
    float2 q = mu_halftone_rotate(pixel * freq, cos_a, sin_a);
    float2 f = frac(q) - 0.5;
    float2 e = float2(f.x * 1.18, f.y * 0.85);
    float  d = length(e);                                  /* 1 quarter-rate sqrt */
    float  r = sqrt(mu_saturate(coverage)) * 0.68;         /* 1 quarter-rate sqrt */
    return 1.0 - smoothstep(r - softness, r + softness, d);
}

/* Ben-Day comic screen: crisp constant-pitch dots scaled by tonal density. */
float mu_benday_screen(float2 pixel, float freq, float cos_a, float sin_a,
                       float density, float aa_width)
{
    float2 q = mu_halftone_rotate(pixel * freq, cos_a, sin_a);
    float2 cell = floor(q);
    float  stagger = select(frac(cell.y * 0.5) > 0.25, 0.5, 0.0);
    float2 f = frac(float2(q.x + stagger, q.y)) - 0.5;
    float  d = length(f);                                  /* 1 quarter-rate sqrt */
    float  r = mu_saturate(density) * 0.48;
    float  w = max(aa_width, 1e-4);
    return 1.0 - smoothstep(r - w, r + w, d);
}

/* Ink-plate misregistration UV offset (offset specified in pixels). */
float2 mu_ink_misregister_uv(float2 uv, float2 texel_size, float2 offset_px)
{
    return mu_mad(offset_px, texel_size, uv);
}

/* Branch-free linear/sRGB [0,1] -> CMYK conversion. */
float4 mu_cmyk_from_rgb(float3 rgb)
{
    float3 c = mu_saturate(rgb);
    float  k = 1.0 - mu_max3(c);
    float  inv = mu_safe_rcp(max(1.0 - k, MU_EPS));
    float3 cmy = mu_saturate((1.0 - c - k) * inv);
    return float4(cmy, k);
}

/* Subtractive CMY overprint blend onto paper color using custom spot inks.
 * `cmy`: ink coverages [0,1]. `ink_c/m/y`: ink transmission tints (e.g. cyan/magenta/yellow). */
float3 mu_cmy_overprint(float3 paper, float3 cmy,
                        float3 ink_c, float3 ink_m, float3 ink_y)
{
    float3 tc = lerp(float3(1.0), ink_c, mu_saturate(cmy.x));
    float3 tm = lerp(float3(1.0), ink_m, mu_saturate(cmy.y));
    float3 ty = lerp(float3(1.0), ink_y, mu_saturate(cmy.z));
    return paper * tc * tm * ty;
}

/* Single spot-ink subtractive overprint (e.g. risograph fluorescent ink pass). */
float3 mu_spot_overprint(float3 base, float3 spot_color, float mask, float opacity)
{
    float w = mu_saturate(mask * opacity);
    return base * lerp(float3(1.0), spot_color, w);
}

/* 1-bit ordered dithering using 4x4 Bayer arithmetic matrix. Returns 0 or 1. */
float mu_dither1_bayer(float v, float2 pixel)
{
    return select(v > mu_bayer4(pixel), 1.0, 0.0);
}

/* 1-bit ordered dithering using Interleaved Gradient Noise. Returns 0 or 1. */
float mu_dither1_ign(float v, float2 pixel)
{
    return select(v > mu_ign(pixel), 1.0, 0.0);
}

/* 1-bit threshold helper for caller-supplied blue-noise value [0,1]. */
float mu_dither1_blue(float v, float blue_sample)
{
    return select(v > blue_sample, 1.0, 0.0);
}

/* Multi-level error-free ordered dither.
 * `threshold`: dither value in [0,1) (Bayer / IGN / blue noise).
 * `levels`: quantization intervals per channel (e.g. 4.0 -> 5 shades). */
float mu_dither_errfree(float v, float threshold, float levels)
{
    float q = mu_mad(v, levels, threshold - 0.5);
    return mu_saturate(floor(q + 0.5) * mu_rcp(max(levels, 1.0)));
}

#endif /* MU_HALFTONE_SLANG */
