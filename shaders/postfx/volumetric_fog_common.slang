#pragma once

#include "postfx_common.slang"

[[vk::binding(0, 0)]]
cbuffer FogConstants {
    float4x4 inv_view_proj;
    float3 camera_pos;
    float near_plane;
    float3 sun_direction;
    float far_plane;
    float fog_density;
    float fog_anisotropy;
    float fog_max_distance;
    float sun_intensity;
    uint screen_width;
    uint screen_height;
    uint froxel_width;
    uint froxel_height;
    uint froxel_depth;
    uint has_shadow_cascades;
    float time_seconds;
    uint frame_index;
    float4 csm_split_depths;
    float4x4 csm_light_view_proj[4];
    uint has_csm_matrices;
    float fog_height_falloff;
    float fog_base_height;
    float fog_sky_ambient; // > 0: sky-lit ambient (Sky-SH, volumetric_fog_inject.slang) times this
    float4 sun_tint;     // ECR-G07 rgb: atmosphere sun transmittance (1 = off), w: cloud base (m)
    float4 cloud_shadow; // xy: map centre XZ, z: 1 / extent, w: strength (0 = off)
    float4 fog_params2;  // x: 1 = smooth (cubic B-spline) froxel reconstruction across the screen
};

float slice_to_linear_depth(float slice_f, float near_z, float far_z, uint depth_slices) {
    float t = clamp(slice_f / float(depth_slices), 0.0f, 1.0f);
    float n = max(YR_NEAR(near_z), 0.05f);
    float f = max(far_z, n + 1.0f);
    return n * pow(f / n, t);
}

float linear_depth_to_slice_w(float linear_z, float near_z, float far_z) {
    float n = max(YR_NEAR(near_z), 0.05f);
    float f = max(far_z, n + 1.0f);
    float z = clamp(linear_z, n, f);
    return log(z / n) / max(log(f / n), 1e-5f);
}
