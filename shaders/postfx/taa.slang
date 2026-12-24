#include "postfx_common.slang"

[[vk::binding(0, 0)]]
cbuffer TaaConstants {
    uint width;
    uint height;
    float blend_factor;
    uint has_history;
    float jitter_x;
    float jitter_y;
    float history_width; // differs from width for one frame after a dynamic resolution change
    float history_height;
};

[[vk::binding(1, 0)]]
Texture2D<float4> current_hdr;

[[vk::binding(2, 0)]]
Texture2D<float4> history_hdr;

[[vk::binding(3, 0)]]
Texture2D<float2> velocity_tex;

[[vk::binding(4, 0)]]
SamplerState linear_clamp;

[[vk::binding(5, 0)]]
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> out_taa;

[[vk::binding(6, 0)]]
Texture2D<float> depth_tex;

// 5-tap Catmull-Rom history fetch (bicubic with the 4 corner taps dropped and renormalized).
float3 sample_history_catmull_rom(float2 uv, float2 tex_size) {
    float2 sample_pos = uv * tex_size;
    float2 tex_pos1 = floor(sample_pos - 0.5f) + 0.5f;
    float2 f = sample_pos - tex_pos1;
    float2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f));
    float2 w1 = 1.0f + f * f * (-2.5f + 1.5f * f);
    float2 w2 = f * (0.5f + f * (2.0f - 1.5f * f));
    float2 w3 = f * f * (-0.5f + 0.5f * f);
    float2 w12 = w1 + w2;
    float2 offset12 = w2 / max(w12, 1e-5f);

    float2 inv_size = 1.0f / tex_size;
    float2 uv0 = (tex_pos1 - 1.0f) * inv_size;
    float2 uv3 = (tex_pos1 + 2.0f) * inv_size;
    float2 uv12 = (tex_pos1 + offset12) * inv_size;

    float wt_top = w12.x * w0.y;
    float wt_left = w0.x * w12.y;
    float wt_mid = w12.x * w12.y;
    float wt_right = w3.x * w12.y;
    float wt_bottom = w12.x * w3.y;

    float3 sum = history_hdr.SampleLevel(linear_clamp, float2(uv12.x, uv0.y), 0.0f).rgb * wt_top;
    sum += history_hdr.SampleLevel(linear_clamp, float2(uv0.x, uv12.y), 0.0f).rgb * wt_left;
    sum += history_hdr.SampleLevel(linear_clamp, uv12, 0.0f).rgb * wt_mid;
    sum += history_hdr.SampleLevel(linear_clamp, float2(uv3.x, uv12.y), 0.0f).rgb * wt_right;
    sum += history_hdr.SampleLevel(linear_clamp, float2(uv12.x, uv3.y), 0.0f).rgb * wt_bottom;
    float wsum = wt_top + wt_left + wt_mid + wt_right + wt_bottom;
    return sum / max(wsum, 1e-5f);
}

float load_depth(int2 p) {
    uint w = 1u;
    uint h = 1u;
    depth_tex.GetDimensions(w, h);
    return depth_tex.Load(int3(min(p, int2(max(int(w) - 1, 0), max(int(h) - 1, 0))), 0));
}

float2 load_velocity(int2 p) {
    uint w = 1u;
    uint h = 1u;
    velocity_tex.GetDimensions(w, h);
    float2 v = velocity_tex.Load(int3(min(p, int2(max(int(w) - 1, 0), max(int(h) - 1, 0))), 0)).xy;
    return (isnan(v.x) || isnan(v.y) || isinf(v.x) || isinf(v.y)) ? float2(0.0f, 0.0f) : v;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_taa(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= width || gid.y >= height) {
        return;
    }

    int2 coord = int2(gid.xy);
    int2 max_coord = int2(int(width) - 1, int(height) - 1);

    float4 current_sample = current_hdr.Load(int3(coord, 0));
    float3 current_rgb = sanitize_hdr(current_sample.rgb);

    if (has_history == 0u) {
        out_taa[gid.xy] = float4(current_rgb, current_sample.a);
        return;
    }

    // Gather 3x3 neighborhood in YCoCg space for anti-ghosting AABB + variance clamping.
    float3 min_ycocg = float3(1e9f, 1e9f, 1e9f);
    float3 max_ycocg = float3(-1e9f, -1e9f, -1e9f);
    float3 m1 = float3(0.0f, 0.0f, 0.0f);
    float3 m2 = float3(0.0f, 0.0f, 0.0f);

    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            int2 p = clamp(coord + int2(dx, dy), int2(0, 0), max_coord);
            float3 sample_rgb = sanitize_hdr(current_hdr.Load(int3(p, 0)).rgb);
            float3 ycocg = rgb_to_ycocg(sample_rgb);
            min_ycocg = min(min_ycocg, ycocg);
            max_ycocg = max(max_ycocg, ycocg);
            m1 += ycocg;
            m2 += ycocg * ycocg;
        }
    }

    float3 mean = m1 / 9.0f;
    float3 variance = max(m2 / 9.0f - mean * mean, float3(0.0f, 0.0f, 0.0f));
    float3 stddev = sqrt(variance);
    const float kGamma = 1.25f;
    float3 clamp_min = max(min_ycocg, mean - kGamma * stddev);
    float3 clamp_max = min(max_ycocg, mean + kGamma * stddev);
    clamp_min = min(clamp_min, clamp_max);

    // 3x3 closest-depth velocity dilation: silhouettes reproject with the foreground's motion.
    float center_depth = load_depth(coord);
    float closest_depth = center_depth;
    int2 closest_coord = coord;
    for (int ny = -1; ny <= 1; ++ny) {
        for (int nx = -1; nx <= 1; ++nx) {
            int2 p = clamp(coord + int2(nx, ny), int2(0, 0), max_coord);
            float d = load_depth(p);
            if (depth_closer(d, closest_depth)) {
                closest_depth = d;
                closest_coord = p;
            }
        }
    }
    float2 velocity = load_velocity(closest_coord);

    float2 screen_size = float2(float(width), float(height));
    float2 uv = (float2(gid.xy) + 0.5f) / screen_size;
    float2 prev_uv = uv - velocity;

    if (prev_uv.x < 0.0f || prev_uv.x > 1.0f || prev_uv.y < 0.0f || prev_uv.y > 1.0f) {
        out_taa[gid.xy] = float4(current_rgb, current_sample.a);
        return;
    }

    float3 history_rgb = sanitize_hdr(sample_history_catmull_rom(prev_uv, float2(history_width, history_height)));
    float3 history_ycocg = rgb_to_ycocg(history_rgb);
    float3 clamped_ycocg = clamp(history_ycocg, clamp_min, clamp_max);
    float3 clamped_history = ycocg_to_rgb(clamped_ycocg);

    // Reduce history weight slightly under high motion to avoid temporal lag.
    float speed = length(velocity * screen_size);
    float alpha = blend_factor * exp(-speed * 0.08f);
    // Velocity/depth discontinuities (disocclusion edges) trust the current frame more.
    float vel_edge = length((velocity - load_velocity(coord)) * screen_size);
    // |center - closest| matches across conventions (reversed d = 1 - standard d at equal near/far).
    float depth_edge = saturate(abs(center_depth - closest_depth) * 200.0f);
    alpha *= 1.0f / (1.0f + 0.5f * vel_edge);
    alpha *= 1.0f - 0.25f * depth_edge;
    alpha = clamp(alpha, 0.0f, 0.95f);

    float3 resolved = lerp(current_rgb, clamped_history, alpha);
    out_taa[gid.xy] = float4(sanitize_hdr(resolved), current_sample.a);
}
