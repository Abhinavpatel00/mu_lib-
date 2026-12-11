/* mu/dof.slang — high-performance, artifact-free Depth of Field helpers.
 * ============================================================================
 *  Leaf functions for Circle of Confusion (CoC), Karis-weighted Vogel disk
 *  bokeh gather, near/far field separation, and clean full-res compositing.
 *
 *  Design goals:
 *   - Zero control-flow branches: every tap uses select()/lerp()/saturate().
 *   - Golden-angle Vogel disk (16 taps) + IGN per-pixel rotation: smooth,
 *     circular bokeh without banding or rectangular grid artifacts.
 *   - Karis luminance weighting: prevents bright HDR speculars/bloom from
 *     exploding into noisy firefly squares.
 *   - Foreground bleeding protection: background taps with smaller CoC are
 *     attenuated when behind a sharp foreground edge.
 * ==========================================================================*/
#ifndef MU_DOF_SLANG
#define MU_DOF_SLANG

#include "common.slang"

/* Golden angle in radians: pi * (3 - sqrt(5)) */
static const float MU_DOF_GOLDEN_ANGLE = 2.39996323;

/* Artist-friendly signed CoC in [-1, 1]:
 *   < 0 : near field (closer than focus_dist - dead_zone)
 *   = 0 : razor-sharp focus band
 *   > 0 : far field (farther than focus_dist + dead_zone)
 * `transition` controls how many world units it takes to reach full blur. */
float mu_dof_coc_band(float linear_depth, float focus_dist,
                      float dead_zone, float transition)
{
    float d      = linear_depth - focus_dist;
    float abs_d  = max(abs(d) - dead_zone, 0.0);
    float mag    = mu_saturate(abs_d * mu_rcp(max(transition, MU_EPS)));
    /* Smooth quadratic ramp near the focus plane prevents harsh blur edges. */
    mag          = mag * (2.0 - mag);
    return select(d < 0.0, -mag, mag);
}

/* Thin-lens physical signed CoC in [-1, 1].
 * `aperture_scale` = focal_length^2 / (f_stop * sensor_scale * max_coc_px). */
float mu_dof_coc_physical(float linear_depth, float focus_dist,
                          float aperture_scale)
{
    float d   = max(linear_depth, MU_EPS);
    float coc = (d - focus_dist) * mu_rcp(d) * aperture_scale;
    return clamp(coc, -1.0, 1.0);
}

/* Karis-style inverse-luminance weight to suppress HDR fireflies in bokeh. */
float mu_dof_karis_weight(float3 color)
{
    return mu_rcp(1.0 + mu_luma709(max(color, float3(0.0))));
}

/* Vogel disk sample offset in [-1, 1]^2 for sample index `i` of `N`.
 * `inv_n` = 1.0 / float(N) (hoisted by caller). `angle_offset` is typically
 * mu_ign(pixel_pos) * MU_TAU for noise-free jittered bokeh. */
float2 mu_dof_vogel_offset(uint i, float inv_n, float angle_offset)
{
    float r     = sqrt((float(i) + 0.5) * inv_n);
    float theta = float(i) * MU_DOF_GOLDEN_ANGLE + angle_offset;
    float s, c;
    sincos(theta, s, c);
    return float2(c, s) * r;
}

/* Accumulate one bokeh gather tap with foreground-bleed suppression and Karis
 * anti-flicker weighting.
 *   tap_color  : HDR colour at tap
 *   tap_coc    : signed CoC in [-1, 1] at tap
 *   center_coc : signed CoC in [-1, 1] at centre pixel
 *   color_acc  : weighted HDR colour sum (init 0)
 *   weight_acc : scalar weight sum (init 0)
 *   near_acc   : near-field coverage sum (init 0) */
void mu_dof_accumulate_tap(float3 tap_color, float tap_coc, float center_coc,
                           inout float3 color_acc, inout float weight_acc,
                           inout float near_acc)
{
    float tap_abs    = abs(tap_coc);
    float center_abs = abs(center_coc);

    /* Far-field taps behind a sharp foreground must not bleed over the sharp edge:
     * if tap is farther (tap_coc > center_coc), require tap's blur radius to
     * cover the distance, otherwise gate by center_abs. */
    float bg_weight  = select(tap_coc > center_coc,
                              mu_saturate(tap_abs),
                              mu_saturate(max(tap_abs, center_abs)));
    /* Near-field foreground always bleeds softly outward. */
    float fg_weight  = mu_saturate(-tap_coc);
    float w          = max(bg_weight, fg_weight) * mu_dof_karis_weight(tap_color);

    color_acc  += tap_color * w;
    weight_acc += w;
    near_acc   += fg_weight;
}

/* Complete 16-tap Vogel-disk Depth of Field gather over a colour + CoC texture
 * (or a single RGBA16F texture where .rgb = HDR colour and .a = signed CoC).
 * Returns float4(dof_rgb, near_coverage). */
float4 mu_dof_gather16_packed(Texture2D color_coc_tex, SamplerState samp,
                              float2 uv, float2 texel_size,
                              float max_radius_px, float2 pixel_pos)
{
    float4 center     = color_coc_tex.SampleLevel(samp, uv, 0.0);
    float  center_coc = center.a;
    float  radius_px  = max(abs(center_coc) * max_radius_px, 0.5);
    float2 radius_uv  = texel_size * radius_px;
    float  jitter     = mu_ign(pixel_pos) * MU_2PI;

    float3 color_acc  = center.rgb * mu_dof_karis_weight(center.rgb) * 0.25;
    float  weight_acc = mu_dof_karis_weight(center.rgb) * 0.25;
    float  near_acc   = 0.0;

    [ForceUnroll]
    for (uint i = 0u; i < 16u; ++i)
    {
        float2 off    = mu_dof_vogel_offset(i, 1.0 / 16.0, jitter) * radius_uv;
        float4 tap    = color_coc_tex.SampleLevel(samp, uv + off, 0.0);
        mu_dof_accumulate_tap(tap.rgb, tap.a, center_coc,
                              color_acc, weight_acc, near_acc);
    }

    float3 dof_rgb  = color_acc * mu_rcp(max(weight_acc, MU_EPS));
    float  near_cov = mu_saturate(near_acc * (1.0 / 16.0) * 2.0);
    return float4(dof_rgb, near_cov);
}

/* Composite sharp full-res colour with gathered DoF result using signed CoC
 * and near-field coverage. Smoothly transitions out of focus without ringing. */
float3 mu_dof_composite(float3 sharp_rgb, float4 dof_rgba, float center_coc)
{
    float far_blend  = smoothstep(0.02, 0.35, abs(center_coc));
    float blend      = max(far_blend, dof_rgba.a * 0.85);
    return lerp(sharp_rgb, dof_rgba.rgb, mu_saturate(blend));
}

#endif /* MU_DOF_SLANG */
