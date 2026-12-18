#include "rtl_common.slang"
#include "restir_common.slang"
// ReSTIR DI spatial reuse: light_params.z random neighbours within 12 low-res px whose surface matches
// (distance within 10 %, normals within ~25 deg) are merged (biased, no visibility in the merge).
// The output is the frame's final reservoir and next frame's temporal input.

[[vk::binding(26, 0)]] RWStructuredBuffer<uint2> g_res_out;

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= lowres.xy)) return;
    int2 lp = int2(id.xy);
    int2 px = lo_to_full(lp);
    uint pix = lo_index(lp);
    Reservoir center = unpack_reservoir(g_reservoirs_in[pix]);
    uint taps = light_params.z;
    Surface s = load_surface(px);
    if (!s.valid || taps == 0u) {
        g_res_out[pix] = g_reservoirs_in[pix];
        return;
    }
    uint seed = pcg_hash(pix * 3u + 1u) ^ pcg_hash(size.z + 77u);
    Reservoir r = empty_reservoir();
    float p0 = center.light != kNoLight ? target_pdf(s, center.light) : 0.0f;
    reservoir_update(r, center.light, p0 * center.W * center.M, p0, center.M, seed);
    for (uint i = 0u; i < taps; ++i) {
        float ang = rand01(seed) * 2.0f * PI;
        float rad = 1.5f + rand01(seed) * 10.5f;
        int2 q = lp + int2(round(float2(cos(ang), sin(ang)) * rad));
        if (any(q < 0) || any(q >= int2(lowres.xy))) continue;
        int2 fq = lo_to_full(q);
        float4 nq = g_normal.Load(int3(fq, 0));
        float dq = g_depth.Load(int3(fq, 0));
        if (is_far_depth(dq) || nq.w < 0.1f) continue;
        float3 Pq = world_from_depth(pixel_uv(fq), dq);
        float distq = length(camera_pos.xyz - Pq);
        if (abs(distq - s.dist) > 0.1f * s.dist || dot(safe_normalize(nq.xyz), s.N) < 0.9f) continue;
        Reservoir n = unpack_reservoir(g_reservoirs_in[lo_index(q)]);
        if (n.light == kNoLight) {
            r.M += n.M;
            continue;
        }
        float p = target_pdf(s, n.light);
        reservoir_update(r, n.light, p * n.W * n.M, p, n.M, seed);
    }
    reservoir_finalize(r);
    g_res_out[pix] = pack_reservoir(r);
}
