#include "rt_common.slang"

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= width || tid.y >= height) {
        return;
    }
    float2 uv = (float2(tid.xy) + 0.5f) / float2(width, height);
    float depth = g_depth_tex.SampleLevel(g_point_sampler, uv, 0.0f);
    float4 nrm = g_normal_tex.SampleLevel(g_point_sampler, uv, 0.0f);
    if (depth >= 0.9999f || nrm.w < 0.5f) {
        g_out[tid.xy] = float4(0, 0, 0, 0);
        return;
    }
    float3 N = safe_normalize(nrm.xyz);
    float3 P = reconstruct_world_pos(uv, depth) + N * sun_dir.w;
    float3 up = abs(N.y) < 0.99f ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 T = safe_normalize(cross(up, N));
    float3 B = cross(N, T);

    uint seed = pcg_hash(tid.x + pcg_hash(tid.y + pcg_hash(frame_seed)));
    uint rays = max(gi_rays, 1u);
    float3 sum = float3(0, 0, 0);
    for (uint i = 0u; i < rays; ++i) {
        // Cosine-weighted hemisphere sample.
        float u1 = rand01(seed);
        float u2 = rand01(seed);
        float r = sqrt(u1);
        float phi = 2.0f * PI * u2;
        float3 d = normalize(T * (r * cos(phi)) + B * (r * sin(phi)) + N * sqrt(max(0.0f, 1.0f - u1)));
        uint inst;
        float t;
        if (trace_closest(P, d, max_dist, inst, t)) {
            sum += hit_radiance(inst, d);
        } else {
            sum += sky_radiance(d);
        }
    }
    g_out[tid.xy] = float4(sum / float(rays), 1.0f);
}
