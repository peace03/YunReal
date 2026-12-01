#define RT_OUT_FORMAT "r16f"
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
        g_out[tid.xy] = float4(1, 1, 1, 1);
        return;
    }
    float3 N = safe_normalize(nrm.xyz);
    float3 L = -safe_normalize(sun_dir.xyz);
    float3 P = reconstruct_world_pos(uv, depth) + N * sun_dir.w;

    RayDesc ray;
    ray.Origin = P;
    ray.TMin = 0.0f;
    ray.Direction = L;
    ray.TMax = max_dist;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFFu, ray);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            q.CommitNonOpaqueTriangleHit();
        }
    }
    float vis = (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) ? 0.0f : 1.0f;
    g_out[tid.xy] = float4(vis, vis, vis, 1.0f);
}
