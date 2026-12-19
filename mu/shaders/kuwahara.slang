/* mu/kuwahara.slang — Kuwahara accumulators & oil-impasto brush helpers.
 * ============================================================================
 *  Leaf-only, texture-free painterly filter helpers. Callers supply taps from
 *  their own image/loop so mu_lib binds zero descriptors and owns no sampling:
 *    - MuKuwaharaSector weighted mean/variance accumulators
 *    - anisotropic elliptical Gaussian sector weights aligned to tangent
 *    - 4-sector hard-pick & generalized variance-weighted blend
 *    - structure-tensor dominant direction & oil-impasto ridge normal/sheen
 *
 *  Rules: leaf-only, branch-free, select() instead of ?:,
 *  mad() for FMA, explicit quarter-rate-op comments.
 * ==========================================================================*/
#ifndef MU_KUWAHARA_SLANG
#define MU_KUWAHARA_SLANG

#include "common.slang"

struct MuKuwaharaSector
{
    float3 sum;
    float3 sum_sq;
    float  wsum;
};

MuKuwaharaSector mu_kuwahara_sector_init()
{
    MuKuwaharaSector s;
    s.sum    = float3(0.0);
    s.sum_sq = float3(0.0);
    s.wsum   = 0.0;
    return s;
}

/* Accumulate a single weighted RGB tap into one Kuwahara sector. */
MuKuwaharaSector mu_kuwahara_sector_add(MuKuwaharaSector s, float3 col, float w)
{
    s.sum    = mu_mad(col, float3(w), s.sum);
    s.sum_sq = mu_mad(col * col, float3(w), s.sum_sq);
    s.wsum  += w;
    return s;
}

/* Finalize a sector into float4(mean.rgb, total_variance). */
float4 mu_kuwahara_sector_eval(MuKuwaharaSector s)
{
    float  inv_w = mu_safe_rcp(max(s.wsum, MU_EPS));
    float3 mean  = s.sum * inv_w;
    float3 var3  = max(s.sum_sq * inv_w - mean * mean, float3(0.0));
    float  var_s = var3.x + var3.y + var3.z;
    return float4(mean, var_s);
}

/* Anisotropic Gaussian weight for tap `offset` aligned to local tangent.
 * `anisotropy`: 0 = isotropic circle, >0 stretches along tangent.
 * 1 quarter-rate exp2. */
float mu_kuwahara_aniso_weight(float2 offset, float2 tangent,
                               float anisotropy, float sigma)
{
    float2 t = mu_safe_normalize(tangent);
    float2 n = float2(-t.y, t.x);
    float  a = clamp(anisotropy, 0.0, 4.0);
    float  u = dot(offset, t) * mu_rcp(1.0 + a);
    float  v = dot(offset, n) * (1.0 + a);
    float  inv_s2 = mu_rcp(max(sigma * sigma, MU_EPS_SQ));
    return exp2(-0.5 * (u * u + v * v) * inv_s2 * MU_LOG2_E); /* 1 quarter-rate exp2 */
}

/* Classic 4-sector minimum-variance pick (branch-free). */
float3 mu_kuwahara_pick_4(float4 s0, float4 s1, float4 s2, float4 s3)
{
    float4 best = s0;
    best = select(s1.w < best.w, s1, best);
    best = select(s2.w < best.w, s2, best);
    best = select(s3.w < best.w, s3, best);
    return best.xyz;
}

/* Generalized Kuwahara variance-weighted blend over 4 sectors.
 * Higher `sharpness` (e.g. 6..12) yields crisper painterly facets.
 * 4 quarter-rate exp2+log2 via mu_pow. */
float3 mu_kuwahara_blend_4(float4 s0, float4 s1, float4 s2, float4 s3, float sharpness)
{
    float w0 = mu_rcp(1.0 + mu_pow(max(s0.w, 0.0) * 100.0, sharpness * 0.5));
    float w1 = mu_rcp(1.0 + mu_pow(max(s1.w, 0.0) * 100.0, sharpness * 0.5));
    float w2 = mu_rcp(1.0 + mu_pow(max(s2.w, 0.0) * 100.0, sharpness * 0.5));
    float w3 = mu_rcp(1.0 + mu_pow(max(s3.w, 0.0) * 100.0, sharpness * 0.5));
    float inv = mu_safe_rcp(w0 + w1 + w2 + w3);
    return (s0.xyz * w0 + s1.xyz * w1 + s2.xyz * w2 + s3.xyz * w3) * inv;
}

/* Structure-tensor dominant tangent direction from RGB Sobel gradients gx, gy.
 * Returns float3(tangent.x, tangent.y, coherence). */
float3 mu_kuwahara_tensor_dir(float3 gx, float3 gy)
{
    float E = dot(gx, gx);
    float F = dot(gx, gy);
    float G = dot(gy, gy);
    float disc = sqrt(max(mu_pow2(E - G) + 4.0 * F * F, 0.0)); /* 1 quarter-rate sqrt */
    float l1 = 0.5 * (E + G + disc);
    float l2 = 0.5 * (E + G - disc);
    /* Eigenvector for minor axis = tangent parallel to edges */
    float2 t = mu_safe_normalize(float2(F, l2 - E));
    float  coherence = (l1 - l2) * mu_safe_rcp(l1 + l2 + MU_EPS);
    return float3(t, mu_saturate(coherence));
}

/* Oil-impasto brush-ridge normal from directional height samples. */
float3 mu_impasto_brush_normal(float height_c, float height_x, float height_y,
                               float stroke_height, float brush_scale)
{
    float dx = (height_x - height_c) * stroke_height * brush_scale;
    float dy = (height_y - height_c) * stroke_height * brush_scale;
    return mu_safe_normalize(float3(-dx, -dy, 1.0));
}

/* Subtle oil-paint specular sheen over impasto brush ridges. */
float3 mu_impasto_lighting(float3 color, float3 brush_normal,
                           float3 L, float3 V, float spec_strength)
{
    float3 H = mu_safe_normalize(L + V);
    float  diff = mu_saturate(mu_mad(dot(brush_normal, L), 0.5, 0.5));
    float  spec = mu_pow8(mu_saturate(dot(brush_normal, H)));
    return mu_mad(color, float3(lerp(0.86, 1.12, diff)), float3(spec * spec_strength));
}

#endif /* MU_KUWAHARA_SLANG */
