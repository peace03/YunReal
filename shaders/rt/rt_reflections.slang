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
    float roughness = g_rm_tex.SampleLevel(g_point_sampler, uv, 0.0f).r;
    float3 N = safe_normalize(nrm.xyz);
    float3 P = reconstruct_world_pos(uv, depth) + N * sun_dir.w;
    float3 V = safe_normalize(P - camera_pos.xyz);
    float3 R = reflect(V, N);

    uint seed = pcg_hash(tid.x + pcg_hash(tid.y + pcg_hash(frame_seed)));
    float3 jitter = float3(rand01(seed), rand01(seed), rand01(seed)) * 2.0f - 1.0f;
    R = safe_normalize(R + jitter * roughness * roughness);
    if (dot(R, N) < 0.0f) {
        R = reflect(R, N);
    }

    uint inst;
    float t;
    float3 radiance = sky_radiance(R);
    if (trace_closest(P, R, max_dist, inst, t)) {
        radiance = hit_radiance(inst, R);
    }
    g_out[tid.xy] = float4(radiance, 1.0f);
}
