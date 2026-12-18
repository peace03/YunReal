#include "rtl_common.slang"
#include "hc_common.slang"
// Hash cache resolve, one thread per cell: blends the frame's sums into the running mean (sample
// count capped at kHcMaxSamples), clears the sums, evicts cells unseen for 120 frames.

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    uint i = id.x;
    if (i >= hc_capacity() || g_hc_keys[i] == 0u) return;
    uint4 acc = g_hc_data[i * 2u];
    uint4 res = g_hc_data[i * 2u + 1u];
    float samples = float(res.w & 0xFFFFu);
    uint age = res.w >> 16u;
    float3 mean = asfloat(res.xyz);
    if (acc.w > 0u) {
        float n = float(acc.w);
        float3 fresh = float3(acc.xyz) / (kHcFixed * n);
        float total = min(samples + n, kHcMaxSamples);
        mean = lerp(mean, fresh, n / total);
        samples = total;
        age = 0u;
    } else if (++age > 120u) {
        g_hc_keys[i] = 0u;
        g_hc_data[i * 2u + 1u] = uint4(0u, 0u, 0u, 0u);
        return;
    }
    g_hc_data[i * 2u] = uint4(0u, 0u, 0u, 0u);
    g_hc_data[i * 2u + 1u] = uint4(asuint(mean), uint(samples) | (min(age, 0xFFFFu) << 16u));
}
