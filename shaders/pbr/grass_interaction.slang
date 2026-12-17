// Stage 2.5 grass interaction render target: a 256 x 256 RGBA16F top-down window (0.125 m texels,
// toroidally addressed by world cell) around the camera. Each frame the previous value of a texel
// (if its world cell was inside the previous window) recovers exponentially, then each interactor
// presses it away from its center; the strongest push wins (mirror: grass::interaction_update).
#include "grass_common.slang"

[[vk::binding(0, 0)]] ConstantBuffer<GrassConstants> g;
[[vk::binding(1, 0)]] Texture2D<float4> g_prev;
[[vk::binding(2, 0)]] RWTexture2D<float4> g_cur;

[shader("compute")][numthreads(8, 8, 1)]
void cs_interaction(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= kGrassRtRes || tid.y >= kGrassRtRes) return;
    int r = int(kGrassRtRes);
    // The world cell of this texel inside the current window [first, first + res).
    int2 first = g.rt_window.xy;
    int2 cell = first + ((int2(tid.xy) - first) % r + r) % r;
    int2 prev_first = g.rt_window.zw;
    bool had = g.caps.z != 0u && all(cell >= prev_first) && all(cell < prev_first + r);
    float2 v = had ? g_prev.Load(int3(tid.xy, 0)).xy : float2(0.0f, 0.0f);
    v *= exp(-max(g.interact.x, 0.0f) / max(g.interact.y, 1e-3f));
    float2 center = (float2(cell) + 0.5f) * kGrassRtTexel;
    uint count = min(uint(g.interact.w), 8u);
    for (uint i = 0u; i < count; ++i) {
        float4 it = g.interactors[i];
        float2 delta = center - it.xz;
        float d = length(delta);
        if (!(it.w > 0.0f) || d >= it.w) continue;
        float amount = min(max(g.interact.z, 0.0f) * grass_smoothstep(0.0f, 1.0f, 1.25f * (1.0f - d / it.w)), 1.0f);
        float2 dir = d > 1e-4f ? delta / d : float2(1.0f, 0.0f);
        float2 cand = dir * amount;
        if (dot(cand, cand) > dot(v, v)) v = cand;
    }
    g_cur[tid.xy] = float4(v, 0.0f, 1.0f);
}
