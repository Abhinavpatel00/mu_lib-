/* mu/npr_ink.slang — hatching, stippling, Sobel edges & pigment-pooling math.
 * ============================================================================
 *  Leaf-only, zero-binding NPR ink and printmaking helpers:
 *    - luminance + curvature-weighted multi-layer hatching
 *    - tangent-aligned contour hatching
 *    - procedural stipple density field
 *    - scalar, luma, and depth+normal Sobel edge detectors (taps passed as args)
 *    - woodblock pigment-pooling edge ring & watercolor wet-edge bleed
 *
 *  Rules: leaf-only, branch-free, select() instead of ?:,
 *  mad() for FMA, explicit quarter-rate-op comments.
 * ==========================================================================*/
#ifndef MU_NPR_INK_SLANG
#define MU_NPR_INK_SLANG

#include "common.slang"
#include "toon.slang"

/* Curvature + luminance weighted cross-hatching (extends mu_hatch4).
 * `luma`: [0,1] lit intensity. `curvature`: signed or abs surface curvature.
 * Returns ink coverage [0,1]. */
float mu_hatch_weighted(float2 uv, float luma, float curvature,
                        float scale, float ink_density)
{
    float dark   = mu_saturate(1.0 - luma + abs(curvature) * 0.65);
    float base_h = mu_hatch4(uv, dark, scale);
    float fine_h = mu_hatch_line(uv * scale, float2(0.38, 0.925), 26.0, 0.16);
    float fine_w = smoothstep(0.55, 0.90, dark) * smoothstep(0.08, 0.35, abs(curvature));
    return mu_saturate(max(base_h, fine_h * fine_w) * ink_density);
}

/* Principal-direction / contour-aligned hatching line mask.
 * `tangent`: approximate screen-space contour tangent (need not be unit). */
float mu_hatch_contour(float2 uv, float2 tangent, float luma,
                       float freq, float thickness)
{
    float2 t = mu_safe_normalize(tangent);
    float2 n = float2(-t.y, t.x);
    float  phase = frac(dot(uv, n) * freq);
    float  w = mu_saturate((1.0 - luma) * thickness);
    return 1.0 - smoothstep(w * 0.5, w * 0.5 + 0.04, abs(phase - 0.5));
}

/* Procedural stipple density field (zero textures).
 * `density`: [0,1] darkness / ink target. `dot_size`: [0.1, 0.6].
 * Returns ink coverage [0,1]. */
float mu_stipple_field(float2 pixel, float density, float dot_size, uint seed)
{
    float2 cell = floor(pixel);
    float2 f    = frac(pixel) - 0.5;
    float3 h    = mu_hash03(uint3(uint2(cell + 1024.0), seed));
    float2 jit  = (h.xy - 0.5) * 0.65;
    float  d    = length(f - jit);                          /* 1 quarter-rate sqrt */
    float  keep = smoothstep(h.z - 0.08, h.z + 0.08, mu_saturate(density));
    float  dotm = 1.0 - smoothstep(dot_size * 0.5, dot_size * 0.5 + 0.12, d);
    return keep * dotm;
}

/* Scalar 3x3 Sobel operator from 8 caller-supplied neighbor taps.
 * Returns float3(gx, gy, mag). */
float3 mu_sobel_scalar(float tl, float tc, float tr,
                       float ml,           float mr,
                       float bl, float bc, float br)
{
    float gx = (tr + 2.0 * mr + br) - (tl + 2.0 * ml + bl);
    float gy = (bl + 2.0 * bc + br) - (tl + 2.0 * tc + tr);
    float mag = sqrt(max(mu_mad(gx, gx, gy * gy), 0.0));    /* 1 quarter-rate sqrt */
    return float3(gx, gy, mag);
}

/* Luminance 3x3 Sobel edge magnitude from RGB neighbor taps. */
float mu_sobel_luma(float3 tl, float3 tc, float3 tr,
                    float3 ml,            float3 mr,
                    float3 bl, float3 bc, float3 br)
{
    return mu_sobel_scalar(mu_luma709(tl), mu_luma709(tc), mu_luma709(tr),
                           mu_luma709(ml),                 mu_luma709(mr),
                           mu_luma709(bl), mu_luma709(bc), mu_luma709(br)).z;
}

/* Combined depth + normal Sobel edge detector (zero bindings).
 * Depth gradient is normalized by center depth so far silhouettes stay crisp.
 * Returns edge strength [0,1]. */
float mu_edge_depth_normal_sobel(
    float d_tl, float d_tc, float d_tr,
    float d_ml, float d_c,  float d_mr,
    float d_bl, float d_bc, float d_br,
    float3 n_tl, float3 n_tc, float3 n_tr,
    float3 n_ml,              float3 n_mr,
    float3 n_bl, float3 n_bc, float3 n_br,
    float d_thresh, float n_thresh)
{
    float d_mag = mu_sobel_scalar(d_tl, d_tc, d_tr, d_ml, d_mr, d_bl, d_bc, d_br).z;
    float d_rel = d_mag * mu_safe_rcp(max(abs(d_c), 1e-4));
    float d_edge = smoothstep(d_thresh, d_thresh * 2.0 + MU_EPS, d_rel);

    float3 nx = (n_tr + 2.0 * n_mr + n_br) - (n_tl + 2.0 * n_ml + n_bl);
    float3 ny = (n_bl + 2.0 * n_bc + n_br) - (n_tl + 2.0 * n_tc + n_tr);
    float  n_mag = sqrt(max(dot(nx, nx) + dot(ny, ny), 0.0)); /* 1 quarter-rate sqrt */
    float  n_edge = smoothstep(n_thresh, n_thresh * 2.0 + MU_EPS, n_mag);

    return max(d_edge, n_edge);
}

/* Woodblock / ukiyo-e pigment-pooling edge ring multiplier.
 * Slightly darkens pigment where paint gathers just inside a silhouette edge. */
float mu_woodblock_edge_ring(float edge_mask, float inside_mask, float pigment_amount)
{
    float ring = mu_saturate(edge_mask * inside_mask);
    return 1.0 - ring * pigment_amount;
}

/* Watercolor / wet-edge capillary bleed toward an ink/shape boundary.
 * `edge_dist`: signed or positive distance from boundary in pixels/UV units.
 * `noise01`: caller-supplied paper/wash noise [0,1]. */
float3 mu_wet_edge_bleed(float3 color, float3 ink_color, float edge_dist,
                         float noise01, float bleed_width, float density)
{
    float w = max(bleed_width, MU_EPS);
    float d = max(edge_dist, 0.0);
    float jitter = (noise01 - 0.5) * w * 0.65;
    float band = exp2(-mu_pow2((d + jitter) * mu_rcp(w)) * MU_LOG2_E * 3.0); /* 1 quarter-rate exp2 */
    /* Slightly concentrate pigment right at the drying ring */
    float rim = mu_saturate(band * density);
    return lerp(color, color * ink_color * 0.92, rim);
}

#endif /* MU_NPR_INK_SLANG */
