#include "postfx_common.slang"

// Histogram eye adaptation: cs_ae_histogram bins log2 luminance into 64 buckets (bucket 0 = black),
// cs_ae_average (single 64-thread group) averages the histogram between the low/high percentiles
// (partial bins split proportionally), resets it, and exponentially adapts a 1x1 exposure
// multiplier toward 0.18 / average luminance.

static const uint kBinCount = 64u;

[[vk::binding(0, 0)]]
cbuffer AutoExposureConstants {
    uint width;
    uint height;
    float min_log_lum;
    float log_lum_range;
    float delta_seconds;
    float speed_up;
    float speed_down;
    uint has_history;
    float low_fraction;
    float high_fraction;
    float _pad0;
    float _pad1;
};

[[vk::binding(1, 0)]]
Texture2D<float4> src_hdr;

[[vk::binding(2, 0)]]
RWStructuredBuffer<uint> histogram;

[[vk::binding(3, 0)]]
[[vk::image_format("r32f")]]
RWTexture2D<float> exposure_out;

groupshared uint g_bins[kBinCount];

uint luminance_to_bin(float lum) {
    if (lum < 1e-5f) {
        return 0u;
    }
    float t = saturate((log2(lum) - min_log_lum) / max(log_lum_range, 1e-3f));
    return uint(t * 62.0f + 1.0f);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void cs_ae_histogram(uint3 gid : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
    if (gi < kBinCount) {
        g_bins[gi] = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    if (gid.x < width && gid.y < height) {
        float3 rgb = sanitize_hdr(src_hdr.Load(int3(gid.xy, 0)).rgb);
        uint ignored;
        InterlockedAdd(g_bins[luminance_to_bin(luminance_rec709(rgb))], 1u, ignored);
    }
    GroupMemoryBarrierWithGroupSync();

    if (gi < kBinCount && g_bins[gi] != 0u) {
        uint ignored;
        InterlockedAdd(histogram[gi], g_bins[gi], ignored);
    }
}

groupshared float g_counts[kBinCount];

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_ae_average(uint gi : SV_GroupIndex) {
    float count = float(histogram[gi]);
    histogram[gi] = 0u; // Reset for next frame.
    // Bucket 0 holds black pixels; excluding it keeps sky-less/black borders from over-exposing.
    g_counts[gi] = (gi == 0u) ? 0.0f : count;
    GroupMemoryBarrierWithGroupSync();

    if (gi != 0u) {
        return;
    }

    float total = 0.0f;
    for (uint i = 1u; i < kBinCount; ++i) {
        total += g_counts[i];
    }
    float lo = low_fraction * total;
    float hi = high_fraction * total;
    float cum = 0.0f;
    float kept = 0.0f;
    float kept_bins = 0.0f;
    for (uint i = 1u; i < kBinCount; ++i) {
        float inside = max(min(cum + g_counts[i], hi) - max(cum, lo), 0.0f);
        kept += inside;
        kept_bins += inside * float(i);
        cum += g_counts[i];
    }
    float avg_bin = (kept > 0.0f) ? (kept_bins / kept) : 1.0f;
    float avg_log_lum = (avg_bin - 0.5f) / 62.0f * log_lum_range + min_log_lum;
    float target_ev = log2(0.18f) - avg_log_lum;

    float prev = exposure_out[uint2(0, 0)];
    float adapted_ev = target_ev;
    if (has_history != 0u && !isnan(prev) && !isinf(prev) && prev > 0.0f) {
        float prev_ev = log2(prev);
        // Scene brightening lowers exposure (light adaptation is the fast direction).
        float speed = (target_ev < prev_ev) ? speed_up : speed_down;
        float k = 1.0f - exp(-max(delta_seconds, 0.0f) * max(speed, 0.0f));
        adapted_ev = prev_ev + (target_ev - prev_ev) * k;
    }
    exposure_out[uint2(0, 0)] = exp2(clamp(adapted_ev, -32.0f, 32.0f));
}
