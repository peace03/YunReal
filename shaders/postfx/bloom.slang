#include "postfx_common.slang"

[[vk::binding(0, 0)]]
cbuffer BloomConstants {
    uint dst_width;
    uint dst_height;
    float inv_src_width;
    float inv_src_height;
    float threshold;
    float knee;
    float filter_radius;
    float upsample_blend;
};

[[vk::binding(1, 0)]]
Texture2D<float4> src_tex;

[[vk::binding(2, 0)]]
SamplerState linear_clamp;

[[vk::binding(3, 0)]]
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> dst_tex;

float3 apply_soft_threshold(float3 color, float thresh, float soft_knee) {
    float luma = luminance_rec709(color);
    float rq = clamp(luma - thresh + soft_knee, 0.0f, 2.0f * soft_knee);
    rq = (rq * rq) / max(4.0f * soft_knee, 1e-5f);
    float contrib = max(rq, luma - thresh) / max(luma, 1e-5f);
    return max(color * max(contrib, 0.0f), 0.0f);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_bloom_prefilter(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= dst_width || gid.y >= dst_height) {
        return;
    }

    float2 uv = (float2(gid.xy) + 0.5f) / float2(float(dst_width), float(dst_height));
    float2 texel = float2(inv_src_width, inv_src_height);

    // 4-tap Karis-weighted box filter to suppress bright single-pixel fireflies.
    float3 c0 = sanitize_hdr(src_tex.SampleLevel(linear_clamp, uv + float2(-0.5f, -0.5f) * texel, 0.0f).rgb);
    float3 c1 = sanitize_hdr(src_tex.SampleLevel(linear_clamp, uv + float2( 0.5f, -0.5f) * texel, 0.0f).rgb);
    float3 c2 = sanitize_hdr(src_tex.SampleLevel(linear_clamp, uv + float2(-0.5f,  0.5f) * texel, 0.0f).rgb);
    float3 c3 = sanitize_hdr(src_tex.SampleLevel(linear_clamp, uv + float2( 0.5f,  0.5f) * texel, 0.0f).rgb);

    float w0 = 1.0f / (1.0f + luminance_rec709(c0));
    float w1 = 1.0f / (1.0f + luminance_rec709(c1));
    float w2 = 1.0f / (1.0f + luminance_rec709(c2));
    float w3 = 1.0f / (1.0f + luminance_rec709(c3));

    float3 avg = (c0 * w0 + c1 * w1 + c2 * w2 + c3 * w3) / max(w0 + w1 + w2 + w3, 1e-5f);
    float3 extracted = apply_soft_threshold(avg, max(threshold, 0.0f), max(knee, 1e-4f));
    dst_tex[gid.xy] = float4(sanitize_hdr(extracted), 1.0f);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_bloom_downsample(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= dst_width || gid.y >= dst_height) {
        return;
    }

    float2 uv = (float2(gid.xy) + 0.5f) / float2(float(dst_width), float(dst_height));
    float2 half_pixel = float2(inv_src_width, inv_src_height) * max(filter_radius, 0.5f);

    // Dual-Kawase 5-tap downsample filter.
    float3 sum = src_tex.SampleLevel(linear_clamp, uv, 0.0f).rgb * 4.0f;
    sum += src_tex.SampleLevel(linear_clamp, uv - half_pixel, 0.0f).rgb;
    sum += src_tex.SampleLevel(linear_clamp, uv + half_pixel, 0.0f).rgb;
    sum += src_tex.SampleLevel(linear_clamp, uv + float2(half_pixel.x, -half_pixel.y), 0.0f).rgb;
    sum += src_tex.SampleLevel(linear_clamp, uv - float2(half_pixel.x, -half_pixel.y), 0.0f).rgb;

    dst_tex[gid.xy] = float4(sanitize_hdr(sum * 0.125f), 1.0f);
}

[[vk::binding(4, 0)]]
Texture2D<float4> base_mip_tex;

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_bloom_upsample(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= dst_width || gid.y >= dst_height) {
        return;
    }

    float2 uv = (float2(gid.xy) + 0.5f) / float2(float(dst_width), float(dst_height));
    float2 hp = float2(inv_src_width, inv_src_height) * max(filter_radius, 0.5f);

    // Dual-Kawase 8-tap tent upsample filter.
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    sum += src_tex.SampleLevel(linear_clamp, uv + float2(-hp.x * 2.0f, 0.0f), 0.0f).rgb;
    sum += src_tex.SampleLevel(linear_clamp, uv + float2(-hp.x,  hp.y), 0.0f).rgb * 2.0f;
    sum += src_tex.SampleLevel(linear_clamp, uv + float2(0.0f,  hp.y * 2.0f), 0.0f).rgb;
    sum += src_tex.SampleLevel(linear_clamp, uv + float2( hp.x,  hp.y), 0.0f).rgb * 2.0f;
    sum += src_tex.SampleLevel(linear_clamp, uv + float2( hp.x * 2.0f, 0.0f), 0.0f).rgb;
    sum += src_tex.SampleLevel(linear_clamp, uv + float2( hp.x, -hp.y), 0.0f).rgb * 2.0f;
    sum += src_tex.SampleLevel(linear_clamp, uv + float2(0.0f, -hp.y * 2.0f), 0.0f).rgb;
    sum += src_tex.SampleLevel(linear_clamp, uv + float2(-hp.x, -hp.y), 0.0f).rgb * 2.0f;

    float3 upsampled = sum / 12.0f;
    float3 base_val = sanitize_hdr(base_mip_tex.Load(int3(gid.xy, 0)).rgb);
    // Energy-preserving blend: lerp toward the wider glow instead of additive accumulation.
    dst_tex[gid.xy] = float4(sanitize_hdr(lerp(base_val, upsampled, saturate(upsample_blend))), 1.0f);
}
