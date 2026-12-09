#pragma once

#include "mu_common.h"

#include <math.h>
#include <string.h>

MU_BEGIN_EXTERN_C

MU_INLINE float mu_linear_to_srgb_f(float c)
{
    c = c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

MU_INLINE float mu_srgb_to_linear_f(float c)
{
    c = c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

MU_INLINE void mu_linear_to_srgb3(const float in[3], float out[3])
{
    out[0] = mu_linear_to_srgb_f(in[0]);
    out[1] = mu_linear_to_srgb_f(in[1]);
    out[2] = mu_linear_to_srgb_f(in[2]);
}

MU_INLINE void mu_srgb_to_linear3(const float in[3], float out[3])
{
    out[0] = mu_srgb_to_linear_f(in[0]);
    out[1] = mu_srgb_to_linear_f(in[1]);
    out[2] = mu_srgb_to_linear_f(in[2]);
}

MU_INLINE void mu_hex_to_lin(const char *hex, float out[3])
{
    unsigned int r = 0, g = 0, b = 0;
    if (hex && hex[0] == '#') hex++;
    if (hex && strlen(hex) >= 6) {
        for (int i = 0; i < 6; i++) {
            char c = hex[i];
            unsigned v = (c >= '0' && c <= '9') ? (unsigned)(c - '0') :
                         (c >= 'a' && c <= 'f') ? (unsigned)(c - 'a' + 10) :
                         (c >= 'A' && c <= 'F') ? (unsigned)(c - 'A' + 10) : 0u;
            if (i < 2) r = (r << 4) | v;
            else if (i < 4) g = (g << 4) | v;
            else b = (b << 4) | v;
        }
    }
    out[0] = mu_srgb_to_linear_f((float)r / 255.0f);
    out[1] = mu_srgb_to_linear_f((float)g / 255.0f);
    out[2] = mu_srgb_to_linear_f((float)b / 255.0f);
}

MU_INLINE void mu_rgba8_to_lin(uint8_t r, uint8_t g, uint8_t b, uint8_t a, float out[4])
{
    out[0] = mu_srgb_to_linear_f((float)r / 255.0f);
    out[1] = mu_srgb_to_linear_f((float)g / 255.0f);
    out[2] = mu_srgb_to_linear_f((float)b / 255.0f);
    out[3] = (float)a / 255.0f;
}

MU_INLINE void mu_lin_to_rgba8(const float in[4], uint8_t out[4])
{
    for (int i = 0; i < 3; i++) {
        float s = mu_linear_to_srgb_f(in[i]) * 255.0f + 0.5f;
        out[i] = (uint8_t)(s < 0.0f ? 0.0f : (s > 255.0f ? 255.0f : s));
    }
    float a = in[3] * 255.0f + 0.5f;
    out[3] = (uint8_t)(a < 0.0f ? 0.0f : (a > 255.0f ? 255.0f : a));
}

MU_INLINE float mu_luminance_lin(const float rgb[3])
{
    return 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
}

MU_INLINE void mu_color_lerp3(const float a[3], const float b[3], float t, float out[3])
{
    out[0] = a[0] + (b[0] - a[0]) * t;
    out[1] = a[1] + (b[1] - a[1]) * t;
    out[2] = a[2] + (b[2] - a[2]) * t;
}

MU_INLINE void mu_color_lerp4(const float a[4], const float b[4], float t, float out[4])
{
    out[0] = a[0] + (b[0] - a[0]) * t;
    out[1] = a[1] + (b[1] - a[1]) * t;
    out[2] = a[2] + (b[2] - a[2]) * t;
    out[3] = a[3] + (b[3] - a[3]) * t;
}

MU_INLINE void mu_hsv_to_srgb(float h, float s, float v, float out[3])
{
    h = h - floorf(h);
    float f = h * 6.0f;
    int   i = (int)f;
    float q = v * (1.0f - s * (f - (float)i));
    float p = v * (1.0f - s);
    float t = v * (1.0f - s * (1.0f - (f - (float)i)));
    switch (i % 6) {
        case 0: out[0] = v; out[1] = t; out[2] = p; break;
        case 1: out[0] = q; out[1] = v; out[2] = p; break;
        case 2: out[0] = p; out[1] = v; out[2] = t; break;
        case 3: out[0] = p; out[1] = q; out[2] = v; break;
        case 4: out[0] = t; out[1] = p; out[2] = v; break;
        default: out[0] = v; out[1] = p; out[2] = q; break;
    }
}

MU_INLINE void mu_hsv_to_lin(float h, float s, float v, float out[3])
{
    float srgb[3];
    mu_hsv_to_srgb(h, s, v, srgb);
    mu_srgb_to_linear3(srgb, out);
}

MU_INLINE void mu_lin_to_oklab(const float rgb[3], float out[3])
{
    float l = 0.4122214708f * rgb[0] + 0.5363325363f * rgb[1] + 0.0514459929f * rgb[2];
    float m = 0.2119034982f * rgb[0] + 0.6806995451f * rgb[1] + 0.1073969566f * rgb[2];
    float s = 0.0883024619f * rgb[0] + 0.2817188376f * rgb[1] + 0.6299787005f * rgb[2];
    float l_ = cbrtf(l);
    float m_ = cbrtf(m);
    float s_ = cbrtf(s);
    out[0] = 0.2104542553f * l_ + 0.7936177850f * m_ - 0.0040720468f * s_;
    out[1] = 1.9779984951f * l_ - 2.4285922050f * m_ + 0.4505937099f * s_;
    out[2] = 0.0259040371f * l_ + 0.7827717662f * m_ - 0.8086757660f * s_;
}

MU_INLINE void mu_oklab_to_lin(float L, float a, float b, float out[3])
{
    float l_ = L + 0.3963377774f * a + 0.2158037573f * b;
    float m_ = L - 0.1055613458f * a - 0.0638541728f * b;
    float s_ = L - 0.0894841775f * a - 1.2914855480f * b;
    float l = l_ * l_ * l_;
    float m = m_ * m_ * m_;
    float s = s_ * s_ * s_;
    out[0] = +4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s;
    out[1] = -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s;
    out[2] = -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s;
}

MU_END_EXTERN_C
