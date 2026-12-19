#include "rtl_common.slang"
#include "ddgi_common.slang"
// Probe GI per low-res pixel (lo_to_full): rgb = probe irradiance (E / pi) * intensity,
// a = coverage. rtl_upsample brings it to full resolution for deferred_lighting (flags bit5).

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
    float3 V = safe_normalize(camera_pos.xyz - P);
    float4 irr = ddgi_irradiance(P, N, V);
    // ECR-G14: tint and IBL mix (coverage is the deferred blend weight); 1 / 0 = as is.
    g_out[int2(id.xy)] = float4(irr.rgb * probe_params.w * probe_tint.rgb, irr.a * (1.0f - misc.y));
}
