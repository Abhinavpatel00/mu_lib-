/* mu/nilo_toon.slang — production NiloCat-inspired stylized / cel-shading math.
 * ============================================================================
 *  Leaf-only, descriptor-free port and expansion of:
 *    ColinLeung-NiloCat/UnityURPToonLitShaderExample
 *      - SimpleURPToonLitOutlineExample_LightingEquation.hlsl
 *      - NiloOutlineUtil.hlsl  (FOV & distance-invariant outline width)
 *      - NiloZOffset.hlsl      (depth-only view-space push, reverse-Z aware)
 *      - Face SDF shadows      (rotation-invariant anime face lighting)
 *
 *  Extended with:
 *    - 3-band ramp (shadow -> midtone -> lit) + dual-edge softness
 *    - Warm terminator subsurface scatter fringe (skin / cloth / foliage)
 *    - Dual-band anisotropic hair angel-ring highlight
 *    - Matcap view-space UV helper + stylized metallic Fresnel sheen
 *    - Directional/shadow-gated Fresnel rim + screen-space depth-rim helper
 *    - Quantized additional point/spot lights with energy clamp
 *    - Shadow cross-hatch & AM halftone modulation hooks
 *
 *  Rules: leaf-only, zero bindings, branch-free (select/smoothstep/step),
 *  mad() for FMA, explicit quarter-rate-op comments.
 * ==========================================================================*/
#ifndef MU_NILO_TOON_SLANG
#define MU_NILO_TOON_SLANG

#include "common.slang"
#include "toon.slang"

/* Material flags (bitmask stored in MuToonMat.flags) */
static const uint MU_TOON_FLAG_IS_FACE        = 1u << 0;
static const uint MU_TOON_FLAG_HAIR_SPEC      = 1u << 1;
static const uint MU_TOON_FLAG_METAL          = 1u << 2;
static const uint MU_TOON_FLAG_FOLIAGE_SSS    = 1u << 3;
static const uint MU_TOON_FLAG_SHADOW_HATCH   = 1u << 4;
static const uint MU_TOON_FLAG_HALFTONE       = 1u << 5;
static const uint MU_TOON_FLAG_MATCAP         = 1u << 6;
static const uint MU_TOON_FLAG_UNLIT          = 1u << 7;

/* Complete stylized material parameter bundle (value-only, no descriptors). */
struct MuToonMat
{
    float3 base_color;         /* linear albedo                               */
    float3 shadow_tint;        /* multiplicative shadow colour (e.g. cool)    */
    float3 midtone_tint;       /* optional 3rd-band tint between shadow & lit */
    float3 spec_color;         /* specular highlight colour                   */
    float3 rim_color;          /* silhouette rim light colour                 */
    float3 sss_color;          /* terminator subsurface scatter colour        */
    float3 emission;           /* self-illuminated radiance                   */

    float  cel_midpoint;       /* N·L shadow threshold [-1..1], e.g. -0.1..0.2 */
    float  cel_softness;       /* smoothstep half-width [0.005..0.5]          */
    float  midtone_width;      /* 0 = classic 2-band, >0 enables 3-band ramp  */
    float  receive_shadow;     /* 0..1 how strongly cast shadows darken       */
    float  shadow_desat;       /* 0..1 desaturates dark shadows slightly      */
    float  occlusion;          /* baked/vertex AO [0..1]                      */

    float  spec_strength;      /* 0..2 specular intensity                     */
    float  spec_threshold;     /* 0.5..0.99 cel cutoff for crisp highlights   */
    float  spec_softness;      /* highlight edge softness [0.005..0.2]        */
    float  spec_shift;         /* hair angel-ring tangent shift [-0.5..0.5]   */

    float  rim_strength;       /* 0..2 rim intensity                          */
    float  rim_threshold;      /* 0..1 Fresnel cutoff (higher = thinner rim)  */
    float  rim_softness;       /* rim smoothstep width                        */
    float  rim_lit_gate;       /* 0 = all-around rim, 1 = key-light side only */

    float  sss_strength;       /* terminator / backlight scatter strength     */
    float  hatch_strength;     /* shadow hatch / halftone overlay strength    */
    float  indirect_min;       /* floor on indirect GI so shadows stay clean  */
    float  indirect_max;       /* ceiling on indirect GI (NiloCat clamp)      */
    float  light_clamp;        /* max radiance multiplier (prevents blowout)  */
    uint   flags;
};

struct MuToonLight
{
    float3 dir;                /* normalized direction TO light               */
    float3 color;              /* linear light radiance                       */
    float  attenuation;        /* distance * shadow factor [0..1]             */
};

/* =========================================================================
 *  1. NiloCat Z-Offset (NiloZOffset.hlsl port, reverse-Z & standard-Z)
 * =========================================================================
 *  Pushes depth toward/away from camera in view space without shifting the
 *  projected screen XY coordinate or modifying mesh geometry. Essential for
 *  preventing outline clipping on faces/eyes and layering brows over hair. */
float4 mu_nilo_z_offset_clip(float4 clip_pos, float view_pos_z,
                             float z_offset, float near_p, float far_p,
                             bool reverse_z)
{
    float abs_z = max(abs(view_pos_z), near_p + 1e-4);
    float pushed_z = max(abs_z - z_offset, near_p + 1e-4);
    float n = near_p;
    float f = far_p;
    /* Standard Vulkan [0..1] depth vs reverse-Z [1..0] depth */
    float inv_span = mu_rcp(max(f - n, 1e-4));
    float d_std = (f * (pushed_z - n)) * mu_rcp(pushed_z) * inv_span;
    float d_rev = (n * (f - pushed_z)) * mu_rcp(pushed_z) * inv_span;
    float new_ndc_z = select(reverse_z, d_rev, d_std);
    clip_pos.z = mu_saturate(new_ndc_z) * clip_pos.w;
    return clip_pos;
}

/* =========================================================================
 *  2. NiloCat Outline Width Multiplier (NiloOutlineUtil.hlsl port)
 * =========================================================================
 *  Keeps inverted-hull outlines visually uniform across camera distance
 *  and field-of-view changes, matching UnityURPToonLitShaderExample. */
float mu_nilo_outline_fov_dist_fix(float view_pos_z, float fov_deg,
                                   float min_dist, float max_dist,
                                   float smooth_dist_scale)
{
    /* Reference baseline: ~45-60 deg FOV at standard character distance */
    float abs_z = max(abs(view_pos_z), 0.05);
    float clamped_z = clamp(abs_z, min_dist, max_dist);
    /* Smoothly compress outline growth past max_dist and near min_dist */
    float dist_fix = lerp(clamped_z, abs_z, smooth_dist_scale);
    float fov_scale = clamp(fov_deg * (1.0 / 60.0), 0.25, 2.5);
    return dist_fix * fov_scale;
}

/* Screen-space-clamped clip-space normal extrusion for inverted-hull outlines.
 * `normal_vs`: smooth (position-averaged) view-space normal.
 * `width`: artistic outline width (e.g. 0.002..0.025).
 * `inv_aspect`: height / width so X/Y thickness stays circular on screen. */
float4 mu_nilo_outline_extrude_clip(float4 clip_pos, float3 normal_clip,
                                    float width, float view_pos_z,
                                    float fov_deg, float inv_aspect,
                                    float min_dist, float max_dist)
{
    float fix = mu_nilo_outline_fov_dist_fix(view_pos_z, fov_deg, min_dist, max_dist, 0.2);
    float2 dir = mu_safe_normalize(normal_clip.xy);
    /* Scale slightly by inverse aspect ratio so vertical/horizontal lines match */
    float2 off = dir * float2(inv_aspect, 1.0) * (width * fix);
    clip_pos.xy += off;
    return clip_pos;
}

/* Smart NiloCat outline tinting: preserves hue harmony by mixing darkened
 * surface albedo with a designer-selected ink colour. */
float3 mu_nilo_outline_color(float3 base_albedo, float3 ink_color,
                             float albedo_mix, float darken)
{
    float3 tinted = base_albedo * base_albedo * darken;
    return lerp(ink_color, tinted * lerp(float3(1.0), ink_color, 0.35), mu_saturate(albedo_mix));
}

/* =========================================================================
 *  3. Anime Face SDF Shadow (rotation-invariant horizontal light map)
 * =========================================================================
 *  Evaluates clean anime face shadows from a left/right mirrored SDF map
 *  sample pair, avoiding broken nose/cheek triangle-normal shadows. */
float mu_nilo_face_sdf_eval(float sdf_right, float sdf_left,
                            float3 head_fwd, float3 head_right,
                            float3 light_dir, float softness)
{
    float2 Lxz = mu_safe_normalize(light_dir.xz);
    float2 Fxz = mu_safe_normalize(head_fwd.xz);
    float2 Rxz = mu_safe_normalize(head_right.xz);
    float  fwd_dot   = dot(Fxz, Lxz);
    float  right_dot = dot(Rxz, Lxz);
    /* Select mirrored SDF sample based on which side the key light hits */
    float  sdf_val = select(right_dot >= 0.0, sdf_right, sdf_left);
    float  thresh  = 0.5 - 0.5 * fwd_dot;
    float  w = max(softness, 0.005);
    return smoothstep(thresh - w, thresh + w, sdf_val);
}

/* Analytic procedural anime face shadow (no texture required).
 * Projects a clean, sculpted teardrop-oval shadow boundary across face UV
 * `uv01` centered at (0.5, 0.5) as the light orbits around the head. */
float mu_nilo_face_sdf_procedural(float2 uv01, float3 head_fwd,
                                  float3 head_right, float3 light_dir,
                                  float softness)
{
    float2 p = (uv01 - 0.5) * 2.0;
    float2 Lxz = mu_safe_normalize(light_dir.xz);
    float2 Fxz = mu_safe_normalize(head_fwd.xz);
    float2 Rxz = mu_safe_normalize(head_right.xz);
    float  fwd_dot   = dot(Fxz, Lxz);
    float  right_dot = dot(Rxz, Lxz);
    /* Flip X so left/right illumination is perfectly symmetric */
    float  sx = p.x * select(right_dot >= 0.0, 1.0, -1.0);
    /* Gentle sculpted cheek/brow curve */
    float  curve = 0.14 * (1.0 - p.y * p.y) - 0.08 * mu_pow2(p.y - 0.25);
    float  field = 0.5 + 0.5 * sx + curve;
    /* Fully lit in front, cleanly shaded from the side/back */
    float  thresh = 0.5 - 0.52 * fwd_dot;
    float  w = max(softness, 0.008);
    return smoothstep(thresh - w, thresh + w, field);
}

/* =========================================================================
 *  4. Indirect / GI Light (NiloCat ShadeGI)
 * ========================================================================= */
float3 mu_nilo_indirect_gi(float3 sky_col, float3 ground_col, float3 N,
                           float occlusion, float gi_min, float gi_max)
{
    float  hemi = mu_mad(N.y, 0.5, 0.5);
    float3 raw  = lerp(ground_col, sky_col, hemi) * lerp(0.55, 1.0, mu_saturate(occlusion));
    return clamp(raw, float3(gi_min), float3(gi_max));
}

/* =========================================================================
 *  5. Core NiloCat Single-Light Cel Equation + Extensions
 * ========================================================================= */
/* Evaluates the smooth cel-shadow mask [0..1] for the key directional light. */
float mu_nilo_cel_mask(float NoL, float cast_shadow, float midpoint,
                       float softness, float receive_shadow, float occlusion)
{
    float w = max(softness, 0.005);
    float n_band = smoothstep(midpoint - w, midpoint + w, NoL);
    float sh = lerp(1.0, mu_saturate(cast_shadow), mu_saturate(receive_shadow));
    float occ = lerp(1.0, mu_saturate(occlusion), 0.35);
    return mu_saturate(n_band * sh * occ);
}

/* Matcap spherical reflection UV in [0..1]^2 from normalized view-space normal. */
float2 mu_nilo_matcap_uv(float3 normal_vs)
{
    return mu_mad(normal_vs.xy, float2(0.5, -0.5), float2(0.5));
}

/* Dual-band anisotropic hair "angel-ring" highlight (Kajiya-Kay inspired). */
float mu_nilo_hair_angel_ring(float3 N, float3 T, float3 L, float3 V,
                              float shift_primary, float shift_secondary,
                              float threshold, float softness)
{
    float3 H = mu_safe_normalize(L + V);
    float3 t1 = mu_safe_normalize(T + N * shift_primary);
    float3 t2 = mu_safe_normalize(T + N * shift_secondary);
    float  d1 = dot(t1, H);
    float  d2 = dot(t2, H);
    float  s1 = sqrt(max(1.0 - d1 * d1, 0.0));    /* 1 quarter-rate sqrt */
    float  s2 = sqrt(max(1.0 - d2 * d2, 0.0));    /* 1 quarter-rate sqrt */
    float  band1 = smoothstep(threshold - softness, threshold + softness, mu_pow8(s1));
    float  band2 = smoothstep(threshold - 0.14 - softness, threshold - 0.14 + softness, mu_pow4(s2)) * 0.45;
    float  lit_gate = smoothstep(-0.25, 0.25, dot(N, L));
    return mu_saturate((band1 + band2) * lit_gate);
}

/* Screen-space rim supplement (caller supplies neighbor depth sample). */
float mu_nilo_depth_rim(float depth_c, float depth_n, float threshold, float softness)
{
    float diff = (depth_n - depth_c) * mu_safe_rcp(max(abs(depth_c), 0.1));
    return smoothstep(threshold, threshold + max(softness, 0.005), diff);
}

/* Complete NiloCat main-light shading call (returns linear HDR radiance).
 * `cast_shadow`: shadow-map visibility [0..1].
 * `face_sdf`: pre-evaluated face shadow [0..1] (used when FLAG_IS_FACE set).
 * `tangent_ws`: hair strand tangent for FLAG_HAIR_SPEC.
 * `pattern_mask`: optional hatch/halftone ink mask [0..1] in shadow regions.
 * `depth_rim`: optional depth-difference rim factor [0..1]. */
float3 mu_nilo_shade_main(MuToonMat m, float3 N, float3 V, float3 T,
                          MuToonLight key, float3 sky_gi, float3 ground_gi,
                          float cast_shadow, float face_sdf,
                          float pattern_mask, float depth_rim)
{
    if ((m.flags & MU_TOON_FLAG_UNLIT) != 0u)
        return m.base_color + m.emission;

    float3 L = key.dir;
    float  NoL = dot(N, L);
    float  NoV = mu_saturate(dot(N, V));
    bool   is_face = (m.flags & MU_TOON_FLAG_IS_FACE) != 0u;
    bool   is_hair = (m.flags & MU_TOON_FLAG_HAIR_SPEC) != 0u;
    bool   is_fol  = (m.flags & MU_TOON_FLAG_FOLIAGE_SSS) != 0u;
    bool   is_met  = (m.flags & MU_TOON_FLAG_METAL) != 0u;

    /* 1. Cel shadow mask: normal-based OR rotation-invariant face SDF */
    float n_mask = mu_nilo_cel_mask(NoL, cast_shadow, m.cel_midpoint,
                                    m.cel_softness, m.receive_shadow, m.occlusion);
    float f_mask = mu_saturate(face_sdf * lerp(1.0, cast_shadow, m.receive_shadow * 0.45));
    float lit_mask = select(is_face, f_mask, n_mask);

    /* 2. Indirect GI (clamped NiloCat-style) + shadow tinting */
    float3 gi = mu_nilo_indirect_gi(sky_gi, ground_gi, N, m.occlusion,
                                    m.indirect_min, m.indirect_max);
    float3 shadow_col = m.base_color * m.shadow_tint;
    float  s_luma = mu_luma709(shadow_col);
    shadow_col = lerp(shadow_col, float3(s_luma), mu_saturate(m.shadow_desat));

    /* Apply optional cross-hatch or halftone ink modulation ONLY inside shadow */
    float pat_w = (1.0 - lit_mask) * m.hatch_strength * pattern_mask;
    shadow_col *= 1.0 - mu_saturate(pat_w * 0.65);

    /* Optional 3-band ramp: shadow -> midtone -> lit */
    float3 mid_col = m.base_color * m.midtone_tint;
    float  mid_band = select(m.midtone_width > 0.001,
                             smoothstep(m.cel_midpoint - m.midtone_width,
                                        m.cel_midpoint + m.midtone_width, NoL),
                             lit_mask);
    float3 lit_albedo = lerp(shadow_col, lerp(mid_col, m.base_color, lit_mask),
                             select(m.midtone_width > 0.001 && !is_face, max(mid_band, lit_mask), lit_mask));

    /* 3. Direct + indirect combination with NiloCat energy clamp */
    float3 key_rad = min(key.color * key.attenuation, float3(m.light_clamp));
    float3 diffuse = lit_albedo * lerp(gi, gi + key_rad, lit_mask);
    /* Prevent over-bright washing while preserving chromatic shadow hue */
    diffuse = min(diffuse, m.base_color * m.light_clamp + m.emission);

    /* 4. Warm terminator subsurface scatter fringe (skin, cloth, foliage) */
    float sss_term = exp2(-mu_pow2((NoL - m.cel_midpoint) * 5.2) * MU_LOG2_E); /* 1 exp2 */
    float sss_back = mu_pow3(mu_saturate(dot(V, -L) * 0.5 + 0.5)) * (1.0 - NoV);
    float sss_amt = select(is_fol, sss_back * 1.4 + sss_term * 0.35, sss_term * (1.0 - select(is_face, 0.35, 0.0)));
    float3 sss = m.sss_color * (sss_amt * m.sss_strength) * key_rad;

    /* 5. Specular highlight: crisp cel Blinn OR anisotropic hair angel-ring OR metallic */
    float3 H = mu_safe_normalize(L + V);            /* 1 rsqrt */
    float  NoH = mu_saturate(dot(N, H));
    float  blinn = mu_pow8(mu_pow2(NoH));
    float  std_spec = smoothstep(m.spec_threshold - m.spec_softness,
                                 m.spec_threshold + m.spec_softness, blinn);
    float  met_spec = smoothstep(m.spec_threshold - 0.18, m.spec_threshold + 0.04,
                                 mu_pow4(NoH)) * 0.7 + std_spec * 0.9;
    float  hair_spec = mu_nilo_hair_angel_ring(N, T, L, V,
                                               m.spec_shift, m.spec_shift - 0.18,
                                               m.spec_threshold * 0.65, m.spec_softness);
    float  spec_m = select(is_hair, hair_spec, select(is_met, met_spec, std_spec));
    float  spec_gate = select(is_face, 0.25, lit_mask * 0.9 + 0.1);
    float3 spec = m.spec_color * (spec_m * m.spec_strength * spec_gate) * max(key_rad, float3(0.35));

    /* 6. Stylized Rim Light (Fresnel + optional screen-space depth rim) */
    float  fres = 1.0 - NoV;
    float  f_rim = smoothstep(m.rim_threshold - m.rim_softness,
                              m.rim_threshold + m.rim_softness, fres);
    float  rim_gate = lerp(1.0, mu_saturate(NoL * 0.5 + 0.5) * lerp(0.5, 1.0, lit_mask),
                           mu_saturate(m.rim_lit_gate));
    float  rim_m = max(f_rim * rim_gate, depth_rim * 0.85);
    float3 rim = m.rim_color * (rim_m * m.rim_strength);

    return diffuse + sss + spec + rim + m.emission;
}

/* =========================================================================
 *  6. Additional Point/Spot Lights (NiloCat ShadeAdditionalLight)
 * =========================================================================
 *  Softly quantized additive contribution with saturation protection so
 *  multiple dynamic lights feel painterly rather than muddy or blown out. */
float3 mu_nilo_shade_additional(MuToonMat m, float3 N, float3 V,
                                MuToonLight l, float cel_band_amt)
{
    if ((m.flags & MU_TOON_FLAG_UNLIT) != 0u || l.attenuation <= 1e-4)
        return float3(0.0);
    float NoL = dot(N, l.dir);
    float soft = max(m.cel_softness, 0.04);
    float wrap = mu_saturate(mu_mad(NoL, 0.5, 0.5));
    float band = smoothstep(0.42 - soft, 0.42 + soft, wrap);
    float diff = lerp(wrap, band, mu_saturate(cel_band_amt));
    float att = smoothstep(0.02, 0.35, l.attenuation);
    float3 H = mu_safe_normalize(l.dir + V);
    float sp = smoothstep(0.86, 0.94, mu_pow8(mu_saturate(dot(N, H)))) * m.spec_strength * 0.45;
    float3 contrib = (m.base_color * diff + m.spec_color * sp) * l.color * att;
    return min(contrib, float3(m.light_clamp * 0.65));
}

#endif /* MU_NILO_TOON_SLANG */
