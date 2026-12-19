/* mu/optics.slang — thin-film iridescence, Fresnel, dispersion & CRT optics.
 * ============================================================================
 *  Leaf-only, descriptor-free optical and display math:
 *    - Airy / thin-film soap-bubble interference spectrum
 *    - Fresnel variants (Schlick scalar, artistic rim, roughness-attenuated)
 *    - Schlick chromatic dispersion UV triplet
 *    - barrel/pincushion CRT UV warp, scanlines & RGB aperture grille
 *
 *  Rules: leaf-only, branch-free, select() instead of ?:,
 *  mad() for FMA, explicit quarter-rate-op comments.
 * ==========================================================================*/
#ifndef MU_OPTICS_SLANG
#define MU_OPTICS_SLANG

#include "common.slang"

struct MuDispersionUV { float2 r; float2 g; float2 b; };

/* Thin-film interference RGB reflectance (Airy two-beam approximation).
 * `cos_theta`: view cosine N·V clamped to [0,1].
 * `thickness_nm`: film thickness in nanometers (e.g. 120..900 nm).
 * `ior_film`: refractive index of film (soap ~1.33, oil ~1.50, opal ~1.45).
 * 3 quarter-rate cos + 1 sqrt. */
float3 mu_thin_film_airy(float cos_theta, float thickness_nm, float ior_film)
{
    float ct = mu_saturate(cos_theta);
    float sin2_i = 1.0 - ct * ct;
    float inv_n  = mu_safe_rcp(max(ior_film, 1.0));
    float cos_t  = sqrt(max(1.0 - sin2_i * inv_n * inv_n, 0.0)); /* 1 quarter-rate sqrt */
    /* Optical path difference delta = 2 * n * d * cos(theta_t) */
    float opd = 2.0 * ior_film * thickness_nm * cos_t;
    /* Reference RGB wavelengths in nm: 650 (R), 532 (G), 460 (B) */
    float3 inv_lambda = float3(1.0 / 650.0, 1.0 / 532.0, 1.0 / 460.0);
    /* Half-wave phase shift on air->film reflection gives constructive fringes */
    float3 phase = MU_2PI * opd * inv_lambda + MU_PI;
    return 0.5 - 0.5 * cos(phase);                               /* 3 quarter-rate cos */
}

/* Soap-bubble / opal iridescent color weighted by grazing Fresnel boost. */
float3 mu_thin_film_soap(float NoV, float thickness_nm, float ior_film, float rim_boost)
{
    float ct = mu_saturate(NoV);
    float3 irid = mu_thin_film_airy(ct, thickness_nm, ior_film);
    float  f = mu_pow5(1.0 - ct);
    float  w = mu_saturate(lerp(0.25, 1.0, f * (1.0 + rim_boost)));
    return irid * w;
}

/* Scalar Schlick Fresnel reflectance. */
float mu_fresnel_schlick_scalar(float NoV, float f0)
{
    return mu_mad(1.0 - f0, mu_pow5(1.0 - mu_saturate(NoV)), f0);
}

/* Artistic Fresnel rim using exact power (1 quarter-rate exp2+log2 when non-const). */
float mu_fresnel_rim_power(float NoV, float power_val)
{
    return mu_pow(1.0 - mu_saturate(NoV), power_val);
}

/* Roughness-attenuated Schlick Fresnel (Lagarde 2011) for IBL / ambient. */
float3 mu_fresnel_roughness(float NoV, float3 f0, float roughness)
{
    float3 f90 = max(float3(1.0 - roughness), f0);
    return mu_mad(f90 - f0, float3(mu_pow5(1.0 - mu_saturate(NoV))), f0);
}

/* Radial chromatic dispersion offsets modeled after refractive edge spread. */
MuDispersionUV mu_schlick_dispersion_uv(float2 uv, float2 center,
                                        float amount, float ior_spread)
{
    float2 d  = uv - center;
    float  r2 = dot(d, d);
    float2 shift = d * (amount * (0.25 + r2));
    MuDispersionUV o;
    o.r = uv + shift * (1.0 + ior_spread);
    o.g = uv;
    o.b = uv - shift * (1.0 + ior_spread * 0.85);
    return o;
}

/* Barrel (>0) or pincushion (<0) CRT UV distortion centered at (0.5, 0.5). */
float2 mu_crt_barrel_uv(float2 uv, float curvature)
{
    float2 p = uv * 2.0 - 1.0;
    float  r2 = dot(p, p);
    p *= mu_mad(r2, curvature, 1.0);
    return p * 0.5 + 0.5;
}

/* Branch-free 0/1 bounds mask for distorted UVs inside [0,1]^2. */
float mu_crt_mask_bounds(float2 uv)
{
    float2 in0 = step(float2(0.0), uv);
    float2 in1 = step(uv, float2(1.0));
    return in0.x * in0.y * in1.x * in1.y;
}

/* Horizontal CRT scanline luminance modulation.
 * `strength`: 0..1 darkening depth. `softness`: higher = rounder scanline. */
float mu_crt_scanline(float2 uv, float res_y, float strength, float softness)
{
    float wave = 0.5 + 0.5 * cos(uv.y * res_y * MU_2PI);    /* 1 quarter-rate cos */
    float beam = mu_pow(mu_saturate(wave), max(softness, 0.25));
    return lerp(1.0 - mu_saturate(strength), 1.0, beam);
}

/* RGB phosphor aperture-grille triad mask (returns RGB multipliers). */
float3 mu_crt_aperture_grille(float2 pixel, float strength)
{
    float lane = frac(pixel.x * (1.0 / 3.0)) * 3.0;
    float3 m = float3(
        smoothstep(0.0, 0.35, 1.0 - abs(lane - 0.5)),
        smoothstep(0.0, 0.35, 1.0 - abs(lane - 1.5)),
        smoothstep(0.0, 0.35, 1.0 - abs(lane - 2.5)));
    return lerp(float3(1.0), m * 1.45, mu_saturate(strength));
}

#endif /* MU_OPTICS_SLANG */
