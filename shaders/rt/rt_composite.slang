#include "../common/depth.slang"
// Composites the RT signals into hdr_lit in place. The deferred pass lit every pixel with an
// unoccluded environment; the composite swaps that environment term for the traced one:
//   reflections: env-BRDF weight * (traced radiance - sky radiance along R)
//   diffuse GI:  albedo * kD * (gathered radiance - unoccluded sky average)
// Misses equal the sky term and change nothing; hits add bounce light and colour bleeding
// (or remove sky light the geometry blocks).
// Half-res signals (RtGiPipelineDesc::half_res_trace) are joint-bilaterally upsampled from the
// 2x2 surrounding signal texels, weighted by plane distance and normal similarity to this pixel.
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

float3 world_pos(int2 px, float depth) {
    float2 uv = (float2(px) + 0.5f) / float2(width, height);
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 wh = mul(inv_view_proj, float4(ndc, depth, 1.0f));
    return wh.xyz / max(abs(wh.w), 1e-6f);
}

// Signal value for full-res pixel p (surface P, normal N, camera distance dist). Signal texel i
// was traced at the G-Buffer pixel under its centre (rt_common.slang gbuffer_pixel).
// `neutral` (the unoccluded-sky value, i.e. no change) is returned when every tap is sky.
float3 fetch_signal(Texture2D<float4> tex, int2 p, float3 P, float3 N, float dist,
                    float3 neutral) {
    uint tw;
    uint th;
    tex.GetDimensions(tw, th);
    if (tw >= width && th >= height) {
        return tex.Load(int3(p, 0)).rgb;
    }
    int2 ts = int2(max(uint2(tw, th), uint2(1, 1)));
    int2 gsize = int2(width, height);
    float2 scale = float2(gsize) / float2(ts); // G-Buffer pixels per signal texel
    // Continuous signal coordinate of this pixel's centre; taps are the 2x2 texels around it.
    float2 x0 = (float2(p) + 0.5f) / scale - 0.5f;
    int2 i0 = int2(floor(x0));
    float2 f = x0 - float2(i0);
    float plane_tol = 0.01f * dist + 1e-3f;
    float3 sum = float3(0, 0, 0);
    float wsum = 0.0f;
    float best_err = 3.4e38f;
    float3 best = neutral;
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            int2 i = clamp(i0 + int2(x, y), int2(0, 0), ts - 1);
            int2 g = min(int2((float2(i) + 0.5f) * scale), gsize - 1);
            float dq = g_depth.Load(int3(g, 0));
            float4 nq = g_normal.Load(int3(g, 0));
            if (is_far_depth(dq) || nq.w < 0.5f) {
                continue; // sky texel carries no surface signal
            }
            // Distance of the tap's surface point from this pixel's tangent plane.
            float err = abs(dot(world_pos(g, dq) - P, N)) / plane_tol;
            float3 s = tex.Load(int3(i, 0)).rgb;
            if (any(isnan(s)) || any(isinf(s))) {
                continue;
            }
            if (err < best_err) {
                best_err = err;
                best = s;
            }
            float w_bilinear = (x == 0 ? 1.0f - f.x : f.x) * (y == 0 ? 1.0f - f.y : f.y) + 1e-3f;
            float w_normal = pow(saturate(dot(N, normalize(nq.xyz))), 16.0f);
            float w = w_bilinear * w_normal * exp(-err);
            sum += s * w;
            wsum += w;
        }
    }
    // No similar tap (thin feature / silhouette): the geometrically closest one.
    return wsum > 1e-4f ? sum / wsum : best;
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
    if (is_far_depth(depth) || nrm.w < 0.5f) {
        return;
    }
    float3 P = world_pos(p, depth);
    float3 N = normalize(nrm.xyz);
    float dist = length(camera_pos.xyz - P);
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
        float3 sky = sky_radiance(R, ibl);
        float3 env_spec = min(spec_w * sky, remaining);
        remaining -= env_spec;
        color += spec_w * fetch_signal(g_reflections, p, P, N, dist, sky) - env_spec;
    }
    if ((flags & 2u) != 0u) {
        float3 kd = (1.0f - spec_w) * (1.0f - metallic);
        float3 sky = sky_hemisphere_avg(N, ibl);
        float3 env_diffuse = min(albedo * kd * sky, remaining);
        color += albedo * kd * fetch_signal(g_gi, p, P, N, dist, sky) - env_diffuse;
    }
    if (any(isnan(color)) || any(isinf(color))) {
        return;
    }
    g_hdr[p] = float4(max(color, float3(0, 0, 0)), hdr.a);
}
