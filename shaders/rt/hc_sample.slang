#include "rtl_common.slang"
#include "hc_common.slang"
// Hash cache per low-res pixel: the cell at a jittered point of the surface (the jitter, within a
// cell, dithers the cell borders for TAA). Same output as ddgi_sample (rgb = E / pi * intensity,
// a = coverage).

[[vk::image_format("rgba16f")]]
[[vk::binding(24, 0)]] RWTexture2D<float4> g_out;

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= lowres.xy)) return;
    int2 px = lo_to_full(int2(id.xy));
    float depth = g_depth.Load(int3(px, 0));
    float4 nrm = g_normal.Load(int3(px, 0));
    if (is_far_depth(depth) || nrm.w < 0.1f) {
        g_out[int2(id.xy)] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    float3 N = safe_normalize(nrm.xyz);
    float3 P = world_from_depth(pixel_uv(px), depth);
    uint seed = pcg_hash(id.x + id.y * lowres.x + pcg_hash(size.z + 99u));
    float cs = hc_cell_size(P);
    float3 t = safe_normalize(abs(N.y) < 0.99f ? cross(N, float3(0.0f, 1.0f, 0.0f)) : cross(N, float3(1.0f, 0.0f, 0.0f)));
    float3 b = cross(N, t);
    float3 Pj = P + (t * (rand01(seed) - 0.5f) + b * (rand01(seed) - 0.5f)) * cs;
    float4 c = hc_lookup(Pj, N);
    if (c.a <= 0.0f) c = hc_lookup(P, N);
    g_out[int2(id.xy)] = float4(c.rgb * probe_params.w * probe_tint.rgb, saturate(c.a / 4.0f) * (1.0f - misc.y));
}
