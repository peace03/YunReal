// Foliage surface helpers: alpha test and thin-translucency packing, shared by the mesh and
// impostor G-Buffer shaders.
#pragma once
#include "foliage_common.slang"

// Alpha test. With TAA (frame_flags.x) the threshold is hashed per pixel and frame around the
// cutoff, so soft alpha edges resolve to partial coverage instead of a crawling hard edge.
bool foliage_alpha_clip(float alpha, float cutoff, float2 pixel) {
    if (cutoff <= 0.0f) {
        return false;
    }
    float threshold = cutoff;
    if (frame_flags.x != 0.0f) {
        threshold += (foliage_noise(pixel, 31.0f) - 0.5f) * min(cutoff, 1.0f - cutoff);
    }
    return alpha < threshold;
}

// roughness_metallic.a = 1 - translucency * thickness (deferred_lighting decodes; 1 = opaque):
// thin leaves (COLOR_0.a = 1) transmit the full material translucency, thick parts none.
float foliage_translucency_alpha(float translucency, float thickness) {
    return 1.0f - saturate(translucency * saturate(thickness));
}
