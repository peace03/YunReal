#include "rtl_common.slang"
#include "restir_common.slang"
// Joint bilateral upsample of the low-res lighting to full resolution: the 2x2 low-res pixels
// around each pixel, bilinear weights times camera-distance and normal similarity of the surfaces
// they shaded. misc.z bit0: g_in_a (probe GI) -> binding 24; bit1: g_in_b (ReSTIR radiance /
// reflectance, a = camera distance) -> binding 25, multiplied by the full-res reflectance.

[[vk::image_format("rgba16f")]]
[[vk::binding(24, 0)]] RWTexture2D<float4> g_probe_out;
[[vk::image_format("rgba16f")]]
[[vk::binding(25, 0)]] RWTexture2D<float4> g_light_out;

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= size.xy)) return;
    int2 px = int2(id.xy);
    uint outputs = uint(misc.z);
    Surface s = load_surface(px);
    if (!s.valid) {
        if ((outputs & 1u) != 0u) g_probe_out[px] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        if ((outputs & 2u) != 0u) g_light_out[px] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    float scale = float(max(lowres.z, 1u));
    float2 f = float2(px) / scale;
    int2 i0 = int2(floor(f));
    float2 fr = f - float2(i0);
    int2 hi = int2(lowres.xy) - 1;
    float4 probe = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float3 light = float3(0.0f, 0.0f, 0.0f);
    float wsum = 0.0f;
    [unroll] for (int k = 0; k < 4; ++k) {
        int2 o = int2(k & 1, k >> 1);
        int2 q = clamp(i0 + o, int2(0, 0), hi);
        float bw = (o.x != 0 ? fr.x : 1.0f - fr.x) * (o.y != 0 ? fr.y : 1.0f - fr.y);
        int2 fq = lo_to_full(q);
        float dq = g_depth.Load(int3(fq, 0));
        float4 nq = g_normal.Load(int3(fq, 0));
        if (is_far_depth(dq) || nq.w < 0.1f) continue;
        float distq = length(camera_pos.xyz - world_from_depth(pixel_uv(fq), dq));
        float w = exp(-abs(distq - s.dist) / (0.02f * s.dist + 0.01f));
        float nd = saturate(dot(safe_normalize(nq.xyz), s.N));
        nd *= nd;
        nd *= nd;
        nd *= nd;
        w = (w * nd + 1e-4f) * (bw + 1e-3f);
        if ((outputs & 1u) != 0u) probe += g_in_a.Load(int3(q, 0)) * w;
        if ((outputs & 2u) != 0u) light += g_in_b.Load(int3(q, 0)).rgb * w;
        wsum += w;
    }
    float inv = wsum > 0.0f ? 1.0f / wsum : 0.0f;
    if ((outputs & 1u) != 0u) g_probe_out[px] = probe * inv;
    if ((outputs & 2u) != 0u) g_light_out[px] = float4(light * inv * surface_reflectance(s), 1.0f);
}
