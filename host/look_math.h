/* The colors of a look (looks.inl), shared by the engine, which draws the
   little previews in the editor, and the bridge, which bakes them into the
   table the whole picture goes through. */
#pragma once
#include <algorithm>
#include <cmath>

/* What a look does to the picture. All zeros: nothing. */
enum {
    LOOK_EXPOSURE = 0,                      /* EV */
    LOOK_CONTRAST, LOOK_SATURATION,         /* -1..1, 0 = unchanged */
    LOOK_WARMTH, LOOK_TINT,                 /* -1 blue .. 1 orange, -1 green .. 1 pink */
    LOOK_DARK_R, LOOK_DARK_G, LOOK_DARK_B,  /* color pushed into the dark parts */
    LOOK_LIGHT_R, LOOK_LIGHT_G, LOOK_LIGHT_B,
    LOOK_FADE,                              /* 0..1: black turns grey */
    LOOK_VIGNETTE, LOOK_GRAIN, LOOK_GLOW,   /* 0..1 */
    LOOK_COUNT
};

inline float look_luma(const float* c) { return c[0] * 0.2126f + c[1] * 0.7152f + c[2] * 0.0722f; }
inline float look_clamp(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }

/* A hue in degrees as a color that is neither lighter nor darker than grey. */
inline void look_hue(float deg, float amount, float* out) {
    float c[3];
    const float h = std::fmod(std::fmod(deg, 360.f) + 360.f, 360.f) / 60.f;
    c[0] = look_clamp(std::fabs(h - 3.f) - 1.f);
    c[1] = look_clamp(2.f - std::fabs(h - 2.f));
    c[2] = look_clamp(2.f - std::fabs(h - 4.f));
    const float l = look_luma(c);
    for (int i = 0; i < 3; ++i) out[i] = (c[i] - l) * amount;
}

/* Changes a color as it is on the screen (0..1). The exposure is not in here:
   it belongs before the tone mapper. */
inline void look_apply(const float* v, float* c) {
    /* warmth and tint keep the brightness */
    const float l0 = look_luma(c);
    c[0] *= 1.f + 0.28f * v[LOOK_WARMTH] + 0.10f * v[LOOK_TINT];
    c[1] *= 1.f + 0.03f * v[LOOK_WARMTH] - 0.16f * v[LOOK_TINT];
    c[2] *= 1.f - 0.34f * v[LOOK_WARMTH] + 0.10f * v[LOOK_TINT];
    float l = look_luma(c);
    if (l > 1e-5f) for (int i = 0; i < 3; ++i) c[i] *= l0 / l;
    l = l0;
    for (int i = 0; i < 3; ++i) c[i] = l + (c[i] - l) * (1.f + v[LOOK_SATURATION]);
    /* black and white stay clean, what lies between takes the colors */
    const float dark = (1.f - l) * (1.f - l) * std::min(1.f, l * 5.f + 0.12f);
    const float light = l * l * (3.f - 2.f * l) * (1.f - 0.55f * l * l);
    for (int i = 0; i < 3; ++i) c[i] += v[LOOK_DARK_R + i] * dark * 0.55f + v[LOOK_LIGHT_R + i] * light * 0.45f;
    const float k = v[LOOK_CONTRAST];
    for (int i = 0; i < 3; ++i) {
        float x = look_clamp(c[i]);
        if (k > 0.f) x += (x * x * (3.f - 2.f * x) - x) * k * 1.35f;      /* an S, so nothing is cut off */
        else x = 0.45f + (x - 0.45f) * (1.f + k * 0.85f);
        x = v[LOOK_FADE] * 0.24f + x * (1.f - v[LOOK_FADE] * 0.34f);
        c[i] = look_clamp(x);
    }
}
