/* mu/color_palette.slang — palettes, Oklab quantization & false-color ramps.
 * ============================================================================
 *  Leaf-only, descriptor-free colour transforms and ramps:
 *    - Inigo Quilez cosine gradient palettes
 *    - Oklab nearest-color quantization (composable step + 4/8-color helpers)
 *    - split-toning, duotone, tritone, film-stock grade
 *    - thermal, spectral, viridis, cyanotype false-color ramps
 *
 *  Rules: leaf-only, branch-free, select() instead of ?:,
 *  mad() for FMA, explicit quarter-rate-op comments.
 * ==========================================================================*/
#ifndef MU_COLOR_PALETTE_SLANG
#define MU_COLOR_PALETTE_SLANG

#include "common.slang"

/* Inigo Quilez cosine palette: a + b * cos(2*pi*(c*t + d)).
 * 3 quarter-rate cos ops (vectorized across RGB). */
float3 mu_cosine_palette(float t, float3 a, float3 b, float3 c, float3 d)
{
    return mu_mad(b, cos(MU_2PI * mu_mad(c, float3(t), d)), a);
}

/* Single-step nearest-color accumulator in Oklab space.
 * Returns float4(best_oklab, best_dist_sq). Keep palette pre-converted to Oklab. */
float4 mu_palette_pick_oklab(float3 oklab, float3 candidate,
                             float3 best_col, float best_d2)
{
    float3 delta = oklab - candidate;
    float  d2    = dot(delta, delta);
    float  take  = select(d2 < best_d2, 1.0, 0.0);
    return float4(lerp(best_col, candidate, take), min(d2, best_d2));
}

/* Nearest of 4 pre-converted Oklab palette colours. Returns matched Oklab. */
float3 mu_palette_quantize_oklab_4(float3 oklab,
                                   float3 p0, float3 p1, float3 p2, float3 p3)
{
    float4 b = float4(p0, dot(oklab - p0, oklab - p0));
    b = mu_palette_pick_oklab(oklab, p1, b.xyz, b.w);
    b = mu_palette_pick_oklab(oklab, p2, b.xyz, b.w);
    b = mu_palette_pick_oklab(oklab, p3, b.xyz, b.w);
    return b.xyz;
}

/* Nearest of 8 pre-converted Oklab palette colours. Returns matched Oklab. */
float3 mu_palette_quantize_oklab_8(float3 oklab,
                                   float3 p0, float3 p1, float3 p2, float3 p3,
                                   float3 p4, float3 p5, float3 p6, float3 p7)
{
    float4 b = float4(p0, dot(oklab - p0, oklab - p0));
    b = mu_palette_pick_oklab(oklab, p1, b.xyz, b.w);
    b = mu_palette_pick_oklab(oklab, p2, b.xyz, b.w);
    b = mu_palette_pick_oklab(oklab, p3, b.xyz, b.w);
    b = mu_palette_pick_oklab(oklab, p4, b.xyz, b.w);
    b = mu_palette_pick_oklab(oklab, p5, b.xyz, b.w);
    b = mu_palette_pick_oklab(oklab, p6, b.xyz, b.w);
    b = mu_palette_pick_oklab(oklab, p7, b.xyz, b.w);
    return b.xyz;
}

/* Shadow / highlight split-toning.
 * `balance`: [-1, 1] shifts crossover between shadow and highlight tint. */
float3 mu_split_tone(float3 c, float3 shadow_tint, float3 highlight_tint,
                     float balance, float strength)
{
    float  lum  = mu_luma709(max(c, float3(0.0)));
    float  pivot = mu_saturate(0.5 - balance * 0.35);
    float  w_hi = smoothstep(pivot - 0.25, pivot + 0.25, lum);
    float3 tint = lerp(shadow_tint, highlight_tint, w_hi);
    return lerp(c, c * tint * 2.0, mu_saturate(strength));
}

/* Duotone remap by Rec.709 luminance. */
float3 mu_duotone(float3 c, float3 dark_col, float3 light_col, float contrast)
{
    float lum = mu_saturate(mu_mad(mu_luma709(c) - 0.5, contrast, 0.5));
    return lerp(dark_col, light_col, lum);
}

/* Tritone remap by Rec.709 luminance with configurable midtone pivot. */
float3 mu_tritone(float3 c, float3 dark_col, float3 mid_col,
                  float3 light_col, float mid_pos)
{
    float  lum = mu_saturate(mu_luma709(c));
    float  m   = clamp(mid_pos, 0.05, 0.95);
    float3 lo  = lerp(dark_col, mid_col,  mu_saturate(lum * mu_rcp(m)));
    float3 hi  = lerp(mid_col,  light_col, mu_saturate((lum - m) * mu_rcp(1.0 - m)));
    return select(lum < m, lo, hi);
}

/* Stylized film-stock curve: gentle toe, shoulder roll-off, teal shadows / warm highs. */
float3 mu_film_stock(float3 c, float warmth, float teal_shadow, float shoulder)
{
    float3 x = max(c, float3(0.0));
    /* Soft filmic shoulder compression */
    float3 s = x * mu_rcp(max(shoulder, 0.25));
    float3 film = (s * (1.0 + s * 0.22)) / (1.0 + s);
    float  lum = mu_luma709(film);
    float3 cool = float3(1.0 - 0.20 * teal_shadow, 1.0 + 0.04 * teal_shadow, 1.0 + 0.24 * teal_shadow);
    float3 warm = float3(1.0 + 0.18 * warmth,      1.0 + 0.05 * warmth,      1.0 - 0.14 * warmth);
    float3 tint = lerp(cool, warm, smoothstep(0.15, 0.78, lum));
    return mu_saturate(film * tint);
}

/* False-color thermal / infrared ramp (black -> violet -> orange -> yellow -> white). */
float3 mu_ramp_thermal(float t)
{
    float x = mu_saturate(t);
    float3 c0 = float3(0.04, 0.02, 0.14);
    float3 c1 = float3(0.45, 0.06, 0.48);
    float3 c2 = float3(0.92, 0.30, 0.10);
    float3 c3 = float3(1.00, 0.85, 0.22);
    float3 c4 = float3(1.00, 0.99, 0.94);
    float  s  = x * 4.0;
    float3 a  = lerp(c0, c1, mu_saturate(s));
    float3 b  = lerp(a,  c2, mu_saturate(s - 1.0));
    float3 c  = lerp(b,  c3, mu_saturate(s - 2.0));
    return lerp(c, c4, mu_saturate(s - 3.0));
}

/* Smooth spectral / rainbow cosine ramp. */
float3 mu_ramp_spectral(float t)
{
    return mu_saturate(mu_cosine_palette(
        mu_saturate(t),
        float3(0.50, 0.50, 0.50),
        float3(0.50, 0.50, 0.50),
        float3(0.85, 0.85, 0.85),
        float3(0.75, 0.42, 0.08)));
}

/* Viridis perceptual colormap (cubic-quartic polynomial fit, zero quarter-rate ops). */
float3 mu_ramp_viridis(float t)
{
    float x = mu_saturate(t);
    float3 c0 = float3(0.2777273272234177, 0.005407344544966578, 0.3340998053353061);
    float3 c1 = float3(0.1050930431085774, 1.404613529898575,    1.384590162594685);
    float3 c2 = float3(-0.3308618287255563, 0.214847559468213,   0.09509516302823659);
    float3 c3 = float3(-4.634230498983486, -5.799100973351585, -19.33244095627987);
    float3 c4 = float3(6.228269936347081,  14.17993336680509,   56.69055260068105);
    float3 c5 = float3(4.776384997670288, -13.74514537774601,  -65.35303263337234);
    float3 c6 = float3(-5.435455855934631,  4.645852612178535,  26.3124352495832);
    return mu_saturate(mu_mad(x, mu_mad(x, mu_mad(x, mu_mad(x, mu_mad(x, mu_mad(x, c6, c5), c4), c3), c2), c1), c0));
}

/* Cyanotype Prussian-blue photographic print ramp. */
float3 mu_ramp_cyanotype(float t)
{
    float x = mu_saturate(t);
    float3 shadow = float3(0.03, 0.09, 0.22);
    float3 mid    = float3(0.11, 0.34, 0.58);
    float3 paper  = float3(0.95, 0.94, 0.89);
    float3 lo     = lerp(shadow, mid, mu_saturate(x * 1.8));
    return lerp(lo, paper, smoothstep(0.42, 1.0, x));
}

#endif /* MU_COLOR_PALETTE_SLANG */
