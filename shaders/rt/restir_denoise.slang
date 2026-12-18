#include "rtl_common.slang"
#include "restir_common.slang"
// ReSTIR DI denoiser on the low-res demodulated radiance (a = camera distance, 0 = no surface).
//   RESTIR_TEMPORAL: g_in_a = noisy, g_in_b = last frame's accumulation; velocity reprojection,
//                    distance check, history clamped to the 3x3 noisy neighbourhood (mean +- 3 sigma).
//   otherwise:       one 5x5 a-trous iteration (B3 spline, Dammertz et al. 2010) at step tiles.w,
//                    edge-stopping on camera distance, normal (g_in_b = low-res geometry) and luminance.
// rtl_upsample multiplies the reflectance back at full resolution.

[[vk::image_format("rgba16f")]]
[[vk::binding(24, 0)]] RWTexture2D<float4> g_out;

static const float kAlpha = 0.2f;

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= lowres.xy)) return;
    int2 lp = int2(id.xy);
    int2 hi = int2(lowres.xy) - 1;
    float4 cur = g_in_a.Load(int3(lp, 0));
    if (cur.a <= 0.0f) {
        g_out[lp] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
#ifdef RESTIR_TEMPORAL
    float3 m1 = float3(0.0f, 0.0f, 0.0f);
    float3 m2 = float3(0.0f, 0.0f, 0.0f);
    float n = 0.0f;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            int2 q = clamp(lp + int2(x, y), int2(0, 0), hi);
            float4 v = g_in_a.Load(int3(q, 0));
            if (v.a <= 0.0f) continue;
            m1 += v.rgb;
            m2 += v.rgb * v.rgb;
            n += 1.0f;
        }
    }
    m1 /= max(n, 1.0f);
    float3 sigma = sqrt(max(m2 / max(n, 1.0f) - m1 * m1, 0.0f));
    float3 result = cur.rgb;
    if ((light_params.w & 4u) != 0u) {
        int2 px = lo_to_full(lp);
        float2 uv = pixel_uv(px);
        float2 prev_uv = uv - g_velocity.Load(int3(px, 0));
        if (all(prev_uv > 0.0f) && all(prev_uv < 1.0f)) {
            float3 P = world_from_depth(uv, g_depth.Load(int3(px, 0)));
            float expected = length(prev_camera_pos.xyz - P);
            int2 ppx = min(int2(prev_uv * float2(lowres.xy)), hi);
            float4 h = g_in_b.Load(int3(ppx, 0));
            if (h.a > 0.0f && abs(h.a - expected) < 0.08f * expected + 0.05f) {
                float3 hc = clamp(h.rgb, m1 - 3.0f * sigma, m1 + 3.0f * sigma);
                result = lerp(hc, cur.rgb, kAlpha);
            }
        }
    }
    g_out[lp] = float4(result, cur.a);
#else
    int step = int(max(tiles.w, 1u));
    float3 n0 = g_in_b.Load(int3(lp, 0)).xyz; // low-res geometry (restir_initial): normal, distance
    float l0 = dot(cur.rgb, kLum);
    float inv_d = 1.0f / (0.02f * cur.a * float(step) + 0.01f);
    float inv_l = 1.0f / (2.0f * (l0 + 0.05f));
    const float kB3[3] = {3.0f / 8.0f, 1.0f / 4.0f, 1.0f / 16.0f};
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float wsum = 0.0f;
    [unroll] for (int y = -2; y <= 2; ++y) {
        [unroll] for (int x = -2; x <= 2; ++x) {
            int2 q = lp + int2(x, y) * step;
            if (any(q < 0) || any(q > hi)) continue;
            float4 v = g_in_a.Load(int3(q, 0));
            if (v.a <= 0.0f) continue;
            float nd = saturate(dot(g_in_b.Load(int3(q, 0)).xyz, n0));
            nd *= nd;
            nd *= nd;
            nd *= nd;
            nd *= nd; // ^16
            float w = kB3[abs(x)] * kB3[abs(y)] * nd;
            w *= exp(-abs(v.a - cur.a) * inv_d - abs(dot(v.rgb, kLum) - l0) * inv_l);
            sum += v.rgb * w;
            wsum += w;
        }
    }
    g_out[lp] = float4(wsum > 1e-6f ? sum / wsum : cur.rgb, cur.a);
#endif
}
