// Composites the RT signals into hdr_lit in place. The deferred pass lit every pixel with an
// unoccluded environment; the composite swaps that environment term for the traced one:
//   reflections: env-BRDF weight * (traced radiance - sky radiance along R)
//   diffuse GI:  albedo * kD * (gathered radiance - unoccluded sky average)
// Misses equal the sky term and change nothing; hits add bounce light and colour bleeding
// (or remove sky light the geometry blocks).
[[vk::binding(0, 0)]]
cbuffer CompositeConstants {
    float4x4 inv_view_proj;
    float4 camera_pos;
    uint width;
    uint height;
    uint flags; // bit0: reflections, bit1: diffuse GI, bit2: IBL cubemaps bound
    uint pad;
};

[[vk::binding(1, 0)]] Texture2D<float> g_depth;
[[vk::binding(2, 0)]] Texture2D<float4> g_normal;
[[vk::binding(3, 0)]] Texture2D<float4> g_rm; // r = emissive strength, g = roughness, b = metallic
[[vk::binding(4, 0)]] Texture2D<float4> g_albedo;
[[vk::binding(5, 0)]] Texture2D<float4> g_reflections;
[[vk::binding(6, 0)]] Texture2D<float4> g_gi;
[[vk::image_format("rgba16f")]]
[[vk::binding(7, 0)]] RWTexture2D<float4> g_hdr;

#include "rt_sky.slang"

// Analytic fit (Karis) of the split-sum environment BRDF.
float3 env_brdf_approx(float3 f0, float roughness, float n_dot_v) {
    const float4 c0 = float4(-1.0f, -0.0275f, -0.572f, 0.022f);
    const float4 c1 = float4(1.0f, 0.0425f, 1.04f, -0.04f);
    float4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28f * n_dot_v)) * r.x + r.y;
    float2 ab = float2(-1.04f, 1.04f) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= width || tid.y >= height) {
        return;
    }
    int2 p = int2(tid.xy);
    float depth = g_depth.Load(int3(p, 0));
    float4 nrm = g_normal.Load(int3(p, 0));
    if (depth >= 0.9999f || nrm.w < 0.5f) {
        return;
    }
    float2 uv = (float2(p) + 0.5f) / float2(width, height);
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 wh = mul(inv_view_proj, float4(ndc, depth, 1.0f));
    float3 P = wh.xyz / max(abs(wh.w), 1e-6f);
    float3 N = normalize(nrm.xyz);
    float3 V = normalize(camera_pos.xyz - P);
    float n_dot_v = saturate(dot(N, V));
    float4 rm = g_rm.Load(int3(p, 0));
    float roughness = clamp(rm.g, 0.04f, 1.0f);
    float metallic = saturate(rm.b);
    float3 albedo = g_albedo.Load(int3(p, 0)).rgb;
    float3 f0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, metallic);
    float3 spec_w = env_brdf_approx(f0, roughness, n_dot_v);

    // Each RT term replaces the unoccluded-environment estimate of the same lobe. That estimate
    // is capped by what hdr_lit still holds, so an environment dimmer than the RT sky model is
    // never over-subtracted.
    bool ibl = (flags & 4u) != 0u;
    float4 hdr = g_hdr[p];
    float3 remaining = max(hdr.rgb, float3(0, 0, 0));
    float3 color = remaining;
    if ((flags & 1u) != 0u) {
        float3 R = reflect(-V, N);
        float3 env_spec = min(spec_w * sky_radiance(R, ibl), remaining);
        remaining -= env_spec;
        color += spec_w * g_reflections.Load(int3(p, 0)).rgb - env_spec;
    }
    if ((flags & 2u) != 0u) {
        float3 kd = (1.0f - spec_w) * (1.0f - metallic);
        float3 env_diffuse = min(albedo * kd * sky_hemisphere_avg(N, ibl), remaining);
        color += albedo * kd * g_gi.Load(int3(p, 0)).rgb - env_diffuse;
    }
    if (any(isnan(color)) || any(isinf(color))) {
        return;
    }
    g_hdr[p] = float4(max(color, float3(0, 0, 0)), hdr.a);
}
