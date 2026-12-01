#pragma once

static const float kPi = 3.14159265358979323846f;
static const float kInv4Pi = 0.07957747154594766788f;

float3 safe_normalize(float3 v, float3 fallback) {
    float len_sq = dot(v, v);
    if (len_sq <= 1e-12f) {
        return fallback;
    }
    return v * rsqrt(len_sq);
}

float3 reconstruct_world_ray(float2 uv, float4x4 inv_view_proj, float3 camera_pos) {
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 far_world = mul(inv_view_proj, float4(ndc.x, ndc.y, 1.0f, 1.0f));
    float inv_w = (abs(far_world.w) > 1e-6f) ? (1.0f / far_world.w) : 1.0f;
    float3 world_pt = far_world.xyz * inv_w;
    return safe_normalize(world_pt - camera_pos, float3(0.0f, 0.0f, -1.0f));
}

float linearize_depth_zo(float depth_z, float near_plane, float far_plane) {
    float z = clamp(depth_z, 0.0f, 1.0f);
    float denom = max(far_plane - z * (far_plane - near_plane), 1e-4f);
    return (near_plane * far_plane) / denom;
}

float henyey_greenstein_phase(float cos_theta, float g) {
    float gc = clamp(g, -0.95f, 0.95f);
    float g2 = gc * gc;
    float denom = max(1.0f + g2 - 2.0f * gc * cos_theta, 1e-4f);
    return kInv4Pi * (1.0f - g2) / (denom * sqrt(denom));
}

float rayleigh_phase(float cos_theta) {
    return (3.0f / (16.0f * kPi)) * (1.0f + cos_theta * cos_theta);
}

float3 rgb_to_ycocg(float3 rgb) {
    float y  =  0.25f * rgb.r + 0.50f * rgb.g + 0.25f * rgb.b;
    float co =  0.50f * rgb.r                 - 0.50f * rgb.b;
    float cg = -0.25f * rgb.r + 0.50f * rgb.g - 0.25f * rgb.b;
    return float3(y, co, cg);
}

float3 ycocg_to_rgb(float3 ycocg) {
    float y  = ycocg.x;
    float co = ycocg.y;
    float cg = ycocg.z;
    float r = y + co - cg;
    float g = y + cg;
    float b = y - co - cg;
    return max(float3(r, g, b), 0.0f);
}

float luminance_rec709(float3 rgb) {
    return dot(rgb, float3(0.2126f, 0.7152f, 0.0722f));
}

float3 sanitize_hdr(float3 c) {
    bool bad_r = isnan(c.r) || isinf(c.r);
    bool bad_g = isnan(c.g) || isinf(c.g);
    bool bad_b = isnan(c.b) || isinf(c.b);
    return float3(
        bad_r ? 0.0f : clamp(c.r, 0.0f, 65000.0f),
        bad_g ? 0.0f : clamp(c.g, 0.0f, 65000.0f),
        bad_b ? 0.0f : clamp(c.b, 0.0f, 65000.0f)
    );
}
