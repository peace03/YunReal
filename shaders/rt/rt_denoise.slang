#include "../common/depth.slang"
// Lightweight spatio-temporal denoiser for the RT signals.
//   RT_DENOISE_TEMPORAL: velocity reprojection + exponential history blend, rejecting history
//                        whose stored surface distance disagrees (disocclusion).
//   otherwise:           one edge-aware (depth + normal) 3x3 a-trous iteration at `step`.
// Every texel carries rgb = signal, a = camera distance of its surface (0 = sky).
// The signal may be smaller than the G-Buffer (half-res trace): signal texel p stands for the
// G-Buffer pixel gpix(p), the same strided mapping the trace passes use.
static const float kHistoryAlpha = 0.1f; // weight of the new sample once history is valid

[[vk::binding(0, 0)]]
cbuffer DenoiseConstants {
    float4x4 inv_view_proj;
    float4 camera_pos;
    uint width;  // signal extent
    uint height;
    uint step;   // a-trous tap spacing in signal texels
    uint flags;  // bit0: history valid, bit1: roughness-gated (reflections)
    uint gbuffer_width; // full-res extent of depth/normal/velocity/rm
    uint gbuffer_height;
    uint2 pad;
};

[[vk::binding(1, 0)]] Texture2D<float4> g_in;      // noisy signal / previous a-trous output
[[vk::binding(2, 0)]] Texture2D<float4> g_history; // previous frame's accumulated signal
[[vk::binding(3, 0)]] Texture2D<float> g_depth;
[[vk::binding(4, 0)]] Texture2D<float4> g_normal;
[[vk::binding(5, 0)]] Texture2D<float2> g_velocity; // cur_uv - prev_uv
[[vk::binding(6, 0)]] Texture2D<float4> g_rm;       // g = roughness
#ifndef RT_OUT_FORMAT
#define RT_OUT_FORMAT "rgba16f"
#endif
[[vk::image_format(RT_OUT_FORMAT)]]
[[vk::binding(7, 0)]] RWTexture2D<float4> g_out;

uint2 gbuf_size() {
    return max(uint2(gbuffer_width, gbuffer_height), uint2(1, 1));
}

float2 trace_size() {
    return float2(max(uint2(width, height), uint2(1, 1)));
}

// G-Buffer pixels per signal texel (2 at half res, 1 at full res).
float2 trace_ratio() {
    return float2(gbuf_size()) / trace_size();
}

// rt_common.slang gbuffer_pixel: G-Buffer pixel under the centre of signal texel p.
int2 gpix(int2 p) {
    return min(int2((float2(p) + 0.5f) * trace_ratio()), int2(gbuf_size()) - 1);
}

// `px` is a G-Buffer pixel.
float surface_distance(int2 px, float depth) {
    float2 uv = (float2(px) + 0.5f) / float2(gbuf_size());
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 h = mul(inv_view_proj, float4(ndc, depth, 1.0f));
    return length(h.xyz / max(abs(h.w), 1e-6f) - camera_pos.xyz);
}

float3 finite_or_zero(float3 v) {
    return (any(isnan(v)) || any(isinf(v))) ? float3(0, 0, 0) : v;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= width || tid.y >= height) {
        return;
    }
    int2 p = int2(tid.xy);
    int2 g = gpix(p);
    float depth = g_depth.Load(int3(g, 0));
    if (is_far_depth(depth) || g_normal.Load(int3(g, 0)).w < 0.5f) {
        g_out[p] = float4(g_in.Load(int3(p, 0)).rgb, 0.0f);
        return;
    }
#ifdef RT_DENOISE_TEMPORAL
    float dist = surface_distance(g, depth);
    float3 cur = finite_or_zero(g_in.Load(int3(p, 0)).rgb);
    float alpha = 1.0f;
    float3 hist = cur;
    if ((flags & 1u) != 0u) {
        float2 gsize = float2(gbuf_size());
        float2 uv = (float2(g) + 0.5f) / gsize;
        float2 prev_uv = uv - g_velocity.Load(int3(g, 0));
        // History texel covering prev_uv (signal texels tile the same uv range).
        int2 q = int2(floor(prev_uv * trace_size()));
        if (all(q >= int2(0, 0)) && all(q < int2(width, height))) {
            float4 h = g_history.Load(int3(q, 0));
            if (h.a > 0.0f && abs(h.a - dist) < 0.05f * dist + 0.02f) {
                hist = finite_or_zero(h.rgb);
                alpha = kHistoryAlpha;
            }
        }
    }
    g_out[p] = float4(lerp(hist, cur, alpha), dist);
#else
    float4 c = g_in.Load(int3(p, 0));
    float3 n = normalize(g_normal.Load(int3(g, 0)).xyz);
    float gate = 1.0f;
    if ((flags & 2u) != 0u) {
        // Near-mirror reflections are already noise-free; blurring them would smear detail.
        float r = saturate(g_rm.Load(int3(g, 0)).g * 2.0f);
        gate = r * r;
    }
    const float kernel[2] = {0.5f, 0.25f};
    // One signal texel spans `ratio` G-Buffer pixels; widen the depth tolerance to match.
    float2 ratio = trace_ratio();
    float span = float(step) * max(max(ratio.x, ratio.y), 1.0f);
    float3 sum = c.rgb * 0.25f;
    float wsum = 0.25f;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) {
                continue;
            }
            int2 q = p + int2(x, y) * int(step);
            if (any(q < int2(0, 0)) || any(q >= int2(width, height))) {
                continue;
            }
            float4 s = g_in.Load(int3(q, 0));
            if (s.a <= 0.0f) {
                continue;
            }
            float3 nq = g_normal.Load(int3(gpix(q), 0)).xyz;
            float w_n = pow(saturate(dot(n, normalize(nq))), 32.0f);
            float w_z = saturate(1.0f - abs(s.a - c.a) / (0.03f * c.a * span + 1e-3f));
            float w = kernel[abs(x)] * kernel[abs(y)] * w_n * w_z * gate;
            sum += s.rgb * w;
            wsum += w;
        }
    }
    g_out[p] = float4(finite_or_zero(sum / wsum), c.a);
#endif
}
