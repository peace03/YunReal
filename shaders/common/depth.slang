#pragma once

// Scene depth convention (D32_FLOAT, RH_ZO). The host compiles depth-reading shaders with
// YR_REVERSED_Z when the renderer runs Reversed-Z (near = 1, far/clear = 0, GreaterOrEqual);
// otherwise standard Z (near = 0, far/clear = 1, LessOrEqual). Shadow maps always stay standard Z.
#ifdef YR_REVERSED_Z
static const float kFarDepth = 0.0f;
// Clear value is exactly 0 and every rasterized surface up to the far plane stays > 0 in f32,
// so the sky test needs no epsilon (an epsilon would swallow geometry beyond ~1 km).
bool is_far_depth(float d) {
    return d <= 0.0f;
}
// True when depth `a` is closer to the camera than depth `b`.
bool depth_closer(float a, float b) {
    return a > b;
}
#else
static const float kFarDepth = 1.0f;
bool is_far_depth(float d) {
    return d >= 0.9999f;
}
bool depth_closer(float a, float b) {
    return a < b;
}
#endif

// Linear view-space distance from a [0,1] depth sample; `eps` guards the denominator.
float linearize_scene_depth(float d, float n, float f, float eps) {
#ifdef YR_REVERSED_Z
    return n * f / max(n + d * (f - n), eps);
#else
    return n * f / max(f - d * (f - n), eps);
#endif
}
