#include "rtl_common.slang"
#include "restir_common.slang"
// ReSTIR DI shading: the final reservoir's light, a point on its sphere (soft shadows), one shadow
// ray (TLAS + terrain). Output: rgb = radiance / reflectance (demodulated for the denoiser),
// a = camera distance (0 = no surface).

[[vk::image_format("rgba16f")]]
[[vk::binding(24, 0)]] RWTexture2D<float4> g_out;

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= lowres.xy)) return;
    int2 lp = int2(id.xy);
    int2 px = lo_to_full(lp);
    uint pix = lo_index(lp);
    Surface s = load_surface(px);
    if (!s.valid) {
        g_out[lp] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    Reservoir r = unpack_reservoir(g_reservoirs_in[pix]);
    float3 c = float3(0.0f, 0.0f, 0.0f);
    if (r.light != kNoLight && r.light < light_params.x && r.W > 0.0f) {
        uint seed = pcg_hash(pix * 7u + 3u) ^ pcg_hash(size.z * 31u + 5u);
        LightGpu l = g_lights[r.light];
        float3 lpos = light_sample_pos(l, s.P, seed);
        float3 L;
        float d;
        float3 f = light_contribution(s, l, lpos, L, d);
        if (dot(f, kLum) > 0.0f && light_visible(s, lpos)) {
            c = clamp_radiance(f * r.W);
        }
    }
    g_out[lp] = float4(c / surface_reflectance(s), s.dist);
}
