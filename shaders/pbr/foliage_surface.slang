// Foliage surface helpers: alpha test and thin-translucency packing, shared by the mesh and
// impostor G-Buffer shaders.
#pragma once
#include "foliage_common.slang"

// Alpha test of the mesh materials at texture LOD `mip` (see foliage_coverage_value). With TAA
// (frame_flags.x) against the per-frame noise; a threshold hashed over the whole +-0.25 band
// made thin leaves glassy and far ones vanish. Without TAA: the plain cutoff.
bool foliage_alpha_clip(float alpha, float cutoff, float2 pixel, float mip) {
    if (cutoff <= 0.0f) {
        return false;
    }
    float width = fwidth(alpha);
    if (frame_flags.x == 0.0f) {
        return alpha < cutoff;
    }
    return foliage_coverage_value(alpha, cutoff, width, mip) < foliage_noise(pixel, 31.0f);
}

// Impostor atlas alpha test at atlas LOD `mip` (see foliage_coverage_threshold). Without TAA (CSM
// casters, no-TAA cameras) a fixed per-pixel dither keeps the result stable.
bool foliage_impostor_alpha_clip(float alpha, float2 pixel, float mip) {
    bool taa = frame_flags.x != 0.0f;
    float noise = taa ? foliage_noise(pixel, 31.0f) : foliage_ign(pixel + 173.23f);
    return alpha < foliage_coverage_threshold(mip, noise, taa ? 1.0f : 0.0f);
}

// roughness_metallic.a = 1 - translucency * thickness (deferred_lighting decodes; 1 = opaque):
// thin leaves (COLOR_0.a = 1) transmit the full material translucency, thick parts none.
float foliage_translucency_alpha(float translucency, float thickness) {
    return 1.0f - saturate(translucency * saturate(thickness));
}
