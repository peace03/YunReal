#include "postfx_common.slang"

// Reconstruction motion blur (McGuire et al. 2012): 16px tile max velocity -> 3x3 neighbour max
// -> per-pixel gather along the dominant direction with depth-aware scatter-as-gather weights.
// Sky pixels carry no G-Buffer velocity, so theirs is rebuilt from the camera reprojection.

[[vk::binding(0, 0)]]
cbuffer MotionBlurConstants {
    float4x4 inv_view_proj;
    float4x4 prev_view_proj;
    uint width;
    uint height;
    uint tile_width;
    uint tile_height;
    float shutter_scale; // shutter_angle / 360
    float max_blur_px;
    uint frame_index;
    float near_plane;
    float far_plane;
    float _pad0;
    float _pad1;
    float _pad2;
};

[[vk::binding(1, 0)]]
Texture2D<float4> src_color;

[[vk::binding(2, 0)]]
Texture2D<float2> velocity_tex;

[[vk::binding(3, 0)]]
Texture2D<float> depth_tex;

[[vk::binding(4, 0)]]
Texture2D<float4> tile_in;

[[vk::binding(5, 0)]]
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> out_tile;

[[vk::binding(6, 0)]]
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> out_color;

static const uint kTileSize = 16u;
static const uint kTaps = 15u;

int2 clamp_px(int2 p) {
    return clamp(p, int2(0, 0), int2(int(width) - 1, int(height) - 1));
}

// Blur vector in pixels (current - previous position, scaled by the shutter, length-clamped).
float2 blur_vector_px(int2 p) {
    float2 size = float2(float(width), float(height));
    float d = depth_tex.Load(int3(p, 0));
    float2 v_uv;
    if (is_far_depth(d)) {
        float2 uv = (float2(p) + 0.5f) / size;
        float4 world = mul(inv_view_proj, float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, kFarDepth, 1.0f));
        world.xyz /= (abs(world.w) > 1e-6f) ? world.w : 1.0f;
        float4 prev = mul(prev_view_proj, float4(world.xyz, 1.0f));
        if (prev.w <= 1e-6f) {
            return 0.0f;
        }
        float2 prev_ndc = prev.xy / prev.w;
        v_uv = uv - float2(prev_ndc.x * 0.5f + 0.5f, 0.5f - prev_ndc.y * 0.5f);
    } else {
        v_uv = velocity_tex.Load(int3(p, 0)).xy;
    }
    float2 v = v_uv * size * shutter_scale;
    if (any(isnan(v)) || any(isinf(v))) {
        return 0.0f;
    }
    float len = length(v);
    return len > max_blur_px ? v * (max_blur_px / len) : v;
}

float linear_depth(int2 p) {
    float d = depth_tex.Load(int3(p, 0));
    return is_far_depth(d) ? 1e9f : linearize_scene_depth(d, near_plane, far_plane, 1e-6f);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_mb_tile_max(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= tile_width || gid.y >= tile_height) {
        return;
    }
    float2 best = 0.0f;
    float best_len2 = 0.0f;
    for (uint y = 0u; y < kTileSize; ++y) {
        for (uint x = 0u; x < kTileSize; ++x) {
            float2 v = blur_vector_px(clamp_px(int2(gid.xy * kTileSize + uint2(x, y))));
            float l2 = dot(v, v);
            if (l2 > best_len2) {
                best = v;
                best_len2 = l2;
            }
        }
    }
    out_tile[gid.xy] = float4(best, 0.0f, 0.0f);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_mb_neighbor_max(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= tile_width || gid.y >= tile_height) {
        return;
    }
    float2 best = 0.0f;
    float best_len2 = 0.0f;
    for (int ty = -1; ty <= 1; ++ty) {
        for (int tx = -1; tx <= 1; ++tx) {
            int2 t = clamp(int2(gid.xy) + int2(tx, ty), int2(0, 0), int2(int(tile_width) - 1, int(tile_height) - 1));
            float2 v = tile_in.Load(int3(t, 0)).xy;
            float l2 = dot(v, v);
            if (l2 > best_len2) {
                best = v;
                best_len2 = l2;
            }
        }
    }
    out_tile[gid.xy] = float4(best, 0.0f, 0.0f);
}

float cone(float dist, float len) {
    return saturate(1.0f - dist / max(len, 1e-3f));
}

float cylinder(float dist, float len) {
    return 1.0f - smoothstep(0.95f * len, 1.05f * len + 1e-3f, dist);
}

// 1 when depth `a` is in front of `b` (soft over 5 cm).
float soft_closer(float a, float b) {
    return saturate(1.0f - (a - b) / 0.05f);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_mb_gather(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= width || gid.y >= height) {
        return;
    }
    int2 p = int2(gid.xy);
    float3 c0 = sanitize_hdr(src_color.Load(int3(p, 0)).rgb);
    float2 vn = tile_in.Load(int3(p / int(kTileSize), 0)).xy;
    float len_n = length(vn);
    if (len_n < 0.5f) {
        out_color[gid.xy] = float4(c0, 1.0f); // no motion nearby: exact passthrough
        return;
    }

    float len_c = length(blur_vector_px(p));
    float z_c = linear_depth(p);
    // Interleaved gradient noise hides the tap pattern (shifts taps by < one step).
    float noise = frac(52.9829189f * frac(dot(float2(p) + float(frame_index & 63u) * 5.588238f,
                                              float2(0.06711056f, 0.00583715f)))) - 0.5f;

    float w_sum = 1.0f / max(len_c, 1.0f);
    float3 sum = c0 * w_sum;
    for (uint i = 0u; i < kTaps; ++i) {
        float t = (float(i) + 0.5f + noise) / float(kTaps) - 0.5f; // [-0.5, 0.5] along vn
        int2 s = clamp_px(int2(floor(float2(p) + 0.5f + vn * t)));
        if (all(s == p)) {
            continue;
        }
        float dist = abs(t) * len_n;
        float len_s = length(blur_vector_px(s));
        float z_s = linear_depth(s);
        float fg = soft_closer(z_s, z_c);
        float bg = soft_closer(z_c, z_s);
        float w = fg * cone(dist, len_s) + bg * cone(dist, len_c) +
                  cylinder(dist, len_s) * cylinder(dist, len_c) * 2.0f;
        sum += sanitize_hdr(src_color.Load(int3(s, 0)).rgb) * w;
        w_sum += w;
    }
    out_color[gid.xy] = float4(sanitize_hdr(sum / max(w_sum, 1e-4f)), 1.0f);
}
