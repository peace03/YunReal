#define RT_OUT_FORMAT "r16f"
#include "rt_common.slang"

// One shadow ray per pixel toward a point on the sun disk: the cone (half-angle
// sun_angular_radius) is sampled with per-frame IGN, so penumbrae widen physically with the
// occluder distance and converge under temporal accumulation.
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= width || tid.y >= height) {
        return;
    }
    float2 uv;
    int2 g = gbuffer_sample(tid.xy, uv);
    float depth = g_depth_tex.Load(int3(g, 0));
    float4 nrm = g_normal_tex.Load(int3(g, 0));
    if (is_far_depth(depth) || nrm.w < 0.5f) {
        g_out[tid.xy] = float4(1, 1, 1, 1);
        return;
    }
    float3 N = safe_normalize(nrm.xyz);
    float3 P = reconstruct_world_pos(uv, depth) + N * sun_dir.w;

    float3 L = -safe_normalize(sun_dir.xyz);
    float3 T;
    float3 B;
    make_basis(L, T, B);
    float u1 = ign(float2(tid.xy), frame_seed);
    float u2 = ign(float2(tid.yx) + float2(17.0f, 59.0f), frame_seed);
    float cos_max = cos(sun_angular_radius);
    float cos_t = lerp(1.0f, cos_max, u1);
    float sin_t = sqrt(saturate(1.0f - cos_t * cos_t));
    float phi = 2.0f * PI * u2;
    L = safe_normalize(T * (sin_t * cos(phi)) + B * (sin_t * sin(phi)) + L * cos_t);

    float vis = trace_any(P, L, max_dist) ? 0.0f : 1.0f;
    g_out[tid.xy] = float4(vis, vis, vis, 1.0f);
}
