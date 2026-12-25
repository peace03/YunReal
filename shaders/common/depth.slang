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
// YR_ORTHOGRAPHIC: variant the RHI binds while an orthographic camera renders (rhi::ShaderDesc::
// orthographic). `n` is then the signed near plane (-near) and depth is linear. A compile-time variant,
// because even a never-taken branch here moved single pixels of perspective images by 1/255.
#ifdef YR_ORTHOGRAPHIC
#define YR_NEAR(n) abs(n)
#define YR_CLIP_VIEW_DEPTH(clip, n, f) linearize_scene_depth((clip).z, n, f, 1e-6f)
#else
#define YR_NEAR(n) (n)
#define YR_CLIP_VIEW_DEPTH(clip, n, f) ((clip).w)
#endif
float linearize_scene_depth(float d, float n, float f, float eps) {
#if defined(YR_ORTHOGRAPHIC) && defined(YR_REVERSED_Z)
    return f - d * (f + n);
#elif defined(YR_ORTHOGRAPHIC)
    return d * (f + n) - n;
#elif defined(YR_REVERSED_Z)
    return n * f / max(n + d * (f - n), eps);
#else
    return n * f / max(f - d * (f - n), eps);
#endif
}
