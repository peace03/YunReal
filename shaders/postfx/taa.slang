#include "postfx_common.slang"

[[vk::binding(0, 0)]]
cbuffer TaaConstants {
    uint width;
    uint height;
    float blend_factor;
    uint has_history;
    float jitter_x;
    float jitter_y;
    float _pad0;
    float _pad1;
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

    // Reproject using per-pixel screen-space motion vector.
    float2 uv = (float2(gid.xy) + 0.5f) / float2(float(width), float(height));
    uint vel_w = 1u;
    uint vel_h = 1u;
    velocity_tex.GetDimensions(vel_w, vel_h);
    int2 vel_coord = min(coord, int2(max(int(vel_w) - 1, 0), max(int(vel_h) - 1, 0)));
    float2 velocity = velocity_tex.Load(int3(vel_coord, 0)).xy;
    float2 prev_uv = uv - velocity;

    if (prev_uv.x < 0.0f || prev_uv.x > 1.0f || prev_uv.y < 0.0f || prev_uv.y > 1.0f) {
        out_taa[gid.xy] = float4(current_rgb, current_sample.a);
        return;
    }

    float3 history_rgb = sanitize_hdr(history_hdr.SampleLevel(linear_clamp, prev_uv, 0.0f).rgb);
    float3 history_ycocg = rgb_to_ycocg(history_rgb);
    float3 clamped_ycocg = clamp(history_ycocg, clamp_min, clamp_max);
    float3 clamped_history = ycocg_to_rgb(clamped_ycocg);

    // Reduce history weight slightly under high motion to avoid temporal lag.
    float speed = length(velocity * float2(float(width), float(height)));
    float alpha = clamp(blend_factor * exp(-speed * 0.08f), 0.0f, 0.95f);

    float3 resolved = lerp(current_rgb, clamped_history, alpha);
    out_taa[gid.xy] = float4(sanitize_hdr(resolved), current_sample.a);
}
