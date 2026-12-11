/* mu/stylized.slang — reusable creative art-style shaders (leaf functions).
 * ============================================================================
 *  A palette of non-photorealistic and stylized 3D shading models, all written
 *  as branch-free leaf math over normalized N, L, V and linear RGB colours:
 *
 *   - Mobius / Ligne Claire : crisp flat/2-band comic shading + crosshatch
 *   - Soft Stylized 3D      : wrap Lambert + subsurface wrap + warm/cool bounce
 *   - Paper / Gouache       : pigment pooling at terminators + fibre tooth
 *   - Stylized 3D Fantasy   : glossy candy/jelly dual-lobe + saturated bounce
 *   - Atmospheric Minimal   : Rayleigh/Mie sky gradient + sun halo + mist
 *   - Illustrative Nature   : sunlit foliage translucency + coastal water
 *   - Painterly Fantasy     : high-contrast luminous glow + brush mottle
 *   - Geometric Diorama     : 3-plane directional color blocking + cavity AO
 * ==========================================================================*/
#ifndef MU_STYLIZED_SLANG
#define MU_STYLIZED_SLANG

#include "common.slang"
#include "toon.slang"

/* ------------------------------------------------- Mobius / Ligne Claire */
/* Crisp comic-book / Franco-Belgian Ligne Claire shading:
 * clean 2-step or 3-step flat colour blocks, subtle shadow cross-hatching,
 * and warm paper highlight without muddy gradients. */
float3 mu_ligne_claire_shade(float3 albedo, float3 shadow_tint, float3 N,
                             float3 L, float3 V, float3 sun_color,
                             float2 hatch_uv, float hatch_strength)
{
    float NoL      = dot(N, L);
    float band     = smoothstep(0.02, 0.08, NoL);
    float hi       = smoothstep(0.70, 0.76, NoL) * 0.22;
    float rim      = smoothstep(0.55, 0.70, mu_rim4(N, V)) * mu_saturate(NoL * 0.5 + 0.5);
    float hatch    = mu_hatch4(hatch_uv, 0.35, 1.0) * (1.0 - band) * hatch_strength;
    float3 shadow  = albedo * shadow_tint * (1.0 - hatch * 0.25);
    float3 lit     = albedo * sun_color * (1.0 + hi);
    return lerp(shadow, lit, band) + sun_color * (rim * 0.18);
}

/* ----------------------------------------------------- Soft Stylized 3D */
/* Smooth wrap-diffuse + approximated subsurface scattering + warm/cool
 * hemisphere ambient + soft rounded specular. Ideal for rounded characters,
 * clay/vinyl toys, and gentle storybook worlds. */
float3 mu_soft_stylized_shade(float3 albedo, float3 sky_ambient,
                              float3 ground_ambient, float3 sss_color,
                              float3 N, float3 L, float3 V,
                              float3 sun_color, float spec_strength,
                              float wrap)
{
    float  NoL      = dot(N, L);
    float  diff     = mu_wrap_half_lambert(NoL, wrap);
    float  hemi     = N.y * 0.5 + 0.5;
    float3 ambient  = lerp(ground_ambient, sky_ambient, hemi);
    /* Back-lit subsurface wrap: peaks when light is behind the silhouette */
    float  back     = mu_pow3(mu_saturate(dot(V, -L) * 0.5 + 0.5)) * mu_rim2(N, V);
    float3 sss      = sss_color * back * 0.45;
    float  spec     = mu_blinn16(N, L, V) * spec_strength;
    float  rim      = mu_rim4(N, V) * (0.25 + 0.75 * diff);
    return albedo * (ambient + sun_color * diff) + sss + sun_color * (spec + rim * 0.22);
}

/* ------------------------------------------------------- Paper / Gouache */
/* Papercraft & gouache illustration shading: matte diffuse with subtle
 * pigment pooling along the shadow terminator and paper-tooth modulation. */
float3 mu_paper_shade(float3 albedo, float3 shadow_tint, float3 N, float3 L,
                      float3 sun_color, float paper_tooth, float tooth_strength)
{
    float  NoL        = dot(N, L);
    float  diff       = smoothstep(-0.12, 0.28, NoL);
    /* Pigment pools slightly darker right at the terminator edge */
    float  terminator = 1.0 - abs(diff * 2.0 - 1.0);
    float3 dark       = albedo * shadow_tint;
    float3 lit        = albedo * sun_color;
    float3 base       = lerp(dark, lit, diff);
    base             *= 1.0 - terminator * 0.08;
    float  grain      = 1.0 + (paper_tooth - 0.5) * tooth_strength;
    return base * grain;
}

/* ------------------------------------------- Stylized 3D Fantasy (Slime) */
/* Bouncy, saturated candy/jelly shading: dual-lobe glossy specular,
 * inner subsurface glow, and saturated warm-cool bounce (never grey). */
float3 mu_jelly_shade(float3 albedo, float3 inner_glow, float3 N, float3 L,
                      float3 V, float3 sun_color, float3 sky_color,
                      float gloss)
{
    float  NoL    = dot(N, L);
    float  diff   = mu_wrap_lambert(NoL, 0.45);
    float  fres   = mu_rim2(N, V);
    float  spec_w = mu_blinn8(N, L, V) * 0.25 * gloss;
    float  spec_s = mu_pow8(mu_pow4(mu_saturate(dot(N, mu_safe_normalize(L + V))))) * 0.95 * gloss;
    float3 bounce = lerp(albedo * float3(0.45, 0.35, 0.75), sky_color * albedo * 0.55, N.y * 0.5 + 0.5);
    float3 core   = lerp(albedo * diff * sun_color + bounce, inner_glow, fres * 0.45);
    return core + sun_color * (spec_w + spec_s);
}

/* ----------------------------------------------- Atmospheric Minimalism */
/* Sky-inspired multi-band atmosphere: zenith/horizon gradient + sun halo
 * + warm horizon scatter. `dir` is normalized view ray. */
float3 mu_sky_minimal_gradient(float3 dir, float3 sun_dir, float3 zenith,
                               float3 mid_sky, float3 horizon,
                               float3 sun_color)
{
    float  y       = mu_saturate(dir.y);
    float3 sky     = mu_ramp3(pow(y, 0.65), horizon, mid_sky, zenith);
    float  sun_dot = mu_saturate(dot(dir, sun_dir));
    float  halo    = mu_pow4(sun_dot) * 0.45 + mu_pow8(sun_dot) * 0.65;
    float  disc    = smoothstep(0.9965, 0.9988, sun_dot) * 3.0;
    return sky + sun_color * (halo + disc);
}

/* Height-aware exponential aerial perspective fog for strong silhouettes. */
float3 mu_aerial_perspective(float3 color, float3 fog_color, float dist,
                             float world_y, float density, float height_falloff)
{
    float height_factor = mu_exp_neg(max(world_y, 0.0) * height_falloff);
    float fog           = 1.0 - mu_exp_neg(dist * density * (0.35 + 0.65 * height_factor));
    return lerp(color, fog_color, mu_saturate(fog));
}

/* --------------------------------------------------- Illustrative Nature */
/* Sunlit Mediterranean foliage shading: crisp leaf clusters with warm
 * backlit translucency and sky-tinted shadows. */
float3 mu_nature_foliage_shade(float3 leaf_color, float3 sun_leaf,
                               float3 shadow_tint, float3 N, float3 L,
                               float3 V, float3 sun_color, float clump)
{
    float  NoL   = dot(N, L);
    float  diff  = mu_wrap_lambert(NoL, 0.55);
    float  band  = smoothstep(0.18, 0.42, diff);
    float3 base  = lerp(leaf_color, sun_leaf, clump);
    float  trans = mu_pow3(mu_saturate(dot(V, -L) * 0.5 + 0.5)) * 0.35;
    return lerp(base * shadow_tint, base * sun_color, band) + sun_leaf * (trans * sun_color);
}

/* Clean illustrative coastal water: depth-based turquoise absorption,
 * Fresnel sky reflection, and crisp shore/crest foam. */
float3 mu_coastal_water_shade(float3 shallow_col, float3 deep_col,
                              float3 sky_col, float3 N, float3 L, float3 V,
                              float depth_t, float foam_mask)
{
    float3 water = lerp(shallow_col, deep_col, mu_saturate(depth_t));
    float  fres  = mu_rim4(N, V) * 0.65 + 0.04;
    float  spec  = mu_pow8(mu_pow4(mu_saturate(dot(N, mu_safe_normalize(L + V))))) * 0.85;
    float3 col   = lerp(water, sky_col, fres) + float3(spec);
    return lerp(col, float3(0.97, 0.99, 1.0), mu_saturate(foam_mask));
}

/* ----------------------------------------------------- Painterly Fantasy */
/* Ori-inspired luminous painterly shading: deep indigo-violet shadows,
 * rich midtone saturation, and bioluminescent rim/core accents. */
float3 mu_painterly_shade(float3 albedo, float3 shadow_tint, float3 glow_color,
                          float3 N, float3 L, float3 V, float3 key_color,
                          float brush_mottle, float glow_amount)
{
    float  NoL   = dot(N, L);
    float  lit   = smoothstep(-0.15, 0.45, NoL + (brush_mottle - 0.5) * 0.18);
    float  rim   = mu_rim4(N, V);
    float3 dark  = albedo * shadow_tint;
    float3 bright = albedo * key_color;
    float3 base  = lerp(dark, bright, lit);
    return base + glow_color * (rim * 0.45 + glow_amount);
}

/* ----------------------------------------------------- Geometric Diorama */
/* Monument Valley / architectural diorama shading: clean 3-plane directional
 * color blocking (top, front, side) + soft contact/cavity tinting. */
float3 mu_diorama_shade(float3 top_col, float3 front_col, float3 side_col,
                        float3 N, float3 L, float ao)
{
    float3 w   = abs(N);
    float  sum = max(w.x + w.y + w.z, MU_EPS);
    w         /= sum;
    float3 plane_col = top_col * w.y + front_col * w.z + side_col * w.x;
    float  sun_lift  = 0.82 + 0.28 * mu_saturate(dot(N, L) * 0.5 + 0.5);
    return plane_col * sun_lift * lerp(0.55, 1.0, mu_saturate(ao));
}

#endif /* MU_STYLIZED_SLANG */
