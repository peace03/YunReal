#include "rt_common.slang"

// One GGX-importance-sampled reflection ray per pixel; the sample rotates every frame.
// Misses return sky radiance so the composite can take the hit-minus-sky delta.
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
    // G-Buffer layout: r = emissive strength, g = roughness, b = metallic.
    float roughness = clamp(g_rm_tex.SampleLevel(g_point_sampler, uv, 0.0f).g, 0.04f, 1.0f);
    float3 N = safe_normalize(nrm.xyz);
    float3 P = reconstruct_world_pos(uv, depth) + N * sun_dir.w;
    float3 V = safe_normalize(P - camera_pos.xyz); // camera -> surface

    uint seed = pcg_hash(tid.x + pcg_hash(tid.y + pcg_hash(frame_seed)));
    float u1 = frac(rand01(seed) + ign(float2(tid.xy), frame_seed));
    float u2 = rand01(seed);
    // GGX NDF sample of the half vector (alpha = roughness^2).
    float a2 = roughness * roughness * roughness * roughness;
    float cos_h = sqrt(saturate((1.0f - u1) / (1.0f + (a2 - 1.0f) * u1)));
    float sin_h = sqrt(saturate(1.0f - cos_h * cos_h));
    float phi = 2.0f * PI * u2;
    float3 T;
    float3 B;
    make_basis(N, T, B);
    float3 H = safe_normalize(T * (sin_h * cos(phi)) + B * (sin_h * sin(phi)) + N * cos_h);
    float3 R = reflect(V, H);
    if (dot(R, N) <= 0.0f) {
        R = reflect(V, N);
    }

    uint inst;
    float t;
    float3 radiance = sky_radiance(R, has_ibl());
    if (trace_closest(P, R, max_dist, inst, t)) {
        radiance = hit_radiance(inst, P, R, t);
    }
    g_out[tid.xy] = float4(sanitize_radiance(radiance), 1.0f);
}
