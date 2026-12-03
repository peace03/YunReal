// Foliage surface helpers: alpha test and thin-translucency packing, shared by the mesh and
// impostor G-Buffer shaders.
#pragma once
#include "foliage_common.slang"

// Fixed alpha cutoff (no TAA: hashed alpha would only add noise without temporal accumulation).
bool foliage_alpha_clip(float alpha, float cutoff, float2 pixel) {
    return cutoff > 0.0f && alpha < cutoff;
}

// roughness_metallic.a = 1 - translucency (deferred_lighting decodes; 1 = opaque).
float foliage_translucency_alpha(float translucency, float thickness) {
    return 1.0f - saturate(translucency);
}
