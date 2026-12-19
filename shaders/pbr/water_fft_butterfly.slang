// ECR-G05 FFT waves, pass 2: unnormalized 256-point inverse DFT (sum_k X[k] e^{+2 pi i k n / N}) of
// every row (axis 0) or column (axis 1) of both spectrum arrays, in place. One thread group per
// line and cascade; radix-2 decimation in time over bit-reversed groupshared copies.

[[vk::binding(0, 0)]]
cbuffer FftConstants {
    float4 lengths_time;
    float4 params; // y: 0 = rows, 1 = columns
    float4 weather;      // x: item 181 amplitude scale of h(k, t)
};

[[vk::image_format("rgba32f")]] [[vk::binding(1, 0)]] RWTexture2DArray<float4> g_spec0;
[[vk::image_format("rgba32f")]] [[vk::binding(2, 0)]] RWTexture2DArray<float4> g_spec1;

static const uint kN = 256u;
static const uint kLogN = 8u;
static const uint kThreads = 128u;

groupshared float4 s_a[kN];
groupshared float4 s_b[kN];

float2 cmul(float2 a, float2 b) {
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

uint3 line_texel(uint i, uint line, uint cascade) {
    return params.y < 0.5f ? uint3(i, line, cascade) : uint3(line, i, cascade);
}

[shader("compute")]
[numthreads(128, 1, 1)]
void cs_main(uint3 group : SV_GroupID, uint gi : SV_GroupIndex) {
    for (uint e = gi; e < kN; e += kThreads) {
        uint r = reversebits(e) >> (32u - kLogN);
        uint3 t = line_texel(e, group.x, group.z);
        s_a[r] = g_spec0[t];
        s_b[r] = g_spec1[t];
    }
    GroupMemoryBarrierWithGroupSync();
    for (uint s = 1u; s <= kLogN; ++s) {
        uint half_m = 1u << (s - 1u);
        uint j = gi & (half_m - 1u);
        uint i0 = ((gi >> (s - 1u)) << s) + j;
        uint i1 = i0 + half_m;
        float angle = 6.28318530718f * float(j) / float(half_m << 1u);
        float2 w = float2(cos(angle), sin(angle));
        float4 a0 = s_a[i0];
        float4 a1 = s_a[i1];
        float4 b0 = s_b[i0];
        float4 b1 = s_b[i1];
        float4 ta = float4(cmul(w, a1.xy), cmul(w, a1.zw));
        float4 tb = float4(cmul(w, b1.xy), cmul(w, b1.zw));
        s_a[i0] = a0 + ta;
        s_a[i1] = a0 - ta;
        s_b[i0] = b0 + tb;
        s_b[i1] = b0 - tb;
        GroupMemoryBarrierWithGroupSync();
    }
    for (uint e = gi; e < kN; e += kThreads) {
        uint3 t = line_texel(e, group.x, group.z);
        g_spec0[t] = s_a[e];
        g_spec1[t] = s_b[e];
    }
}
