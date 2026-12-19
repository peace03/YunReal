#include "rtl_common.slang"
#include "rtl_direct.slang"
#include "hc_common.slang"
// Hash cache update: one cosine ray per 4x4 pixel block (random pixel each frame). The hit's
// radiance (direct + the cache at the hit for further bounces) is added to the pixel's cell.

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_main(uint3 id : SV_DispatchThreadID) {
    uint2 blocks = (size.xy + 3u) / 4u;
    if (any(id.xy >= blocks)) return;
    uint seed = pcg_hash(id.x + id.y * blocks.x + pcg_hash(size.z * 0x9E3779B9u));
    int2 px = min(int2(id.xy * 4u + uint2(pcg_hash(seed) & 3u, (pcg_hash(seed + 1u) >> 2u) & 3u)), int2(size.xy) - 1);
    seed = pcg_hash(seed + 2u);
    float depth = g_depth.Load(int3(px, 0));
    float4 nrm = g_normal.Load(int3(px, 0));
    if (is_far_depth(depth) || nrm.w < 0.1f) return;
    float3 N = safe_normalize(nrm.xyz);
    float3 P = world_from_depth(pixel_uv(px), depth);
    // Cosine-weighted direction around N.
    float u1 = rand01(seed);
    float u2 = rand01(seed);
    float r = sqrt(u1);
    float phi = 2.0f * PI * u2;
    float3 t = safe_normalize(abs(N.y) < 0.99f ? cross(N, float3(0.0f, 1.0f, 0.0f)) : cross(N, float3(1.0f, 0.0f, 0.0f)));
    float3 b = cross(N, t);
    float3 d = safe_normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + N * sqrt(max(0.0f, 1.0f - u1)));
    float dist = length(P - camera_pos.xyz);
    float3 o = P + N * (0.02f + 0.002f * dist);
    float tmax = probe_params.z;

    uint inst;
    float t_mesh;
    bool front;
    bool hit_mesh = tlas_closest(o, d, tmax, inst, t_mesh, front);
    float t_terrain = terrain_march(o, d, hit_mesh ? t_mesh : tmax, 24u);
    float3 L;
    if (t_terrain >= 0.0f) {
        float3 pos = o + d * t_terrain;
        float3 n = terrain_normal(pos.xz);
        float3 irr = hit_direct_irradiance(pos, n, seed);
        float4 c = hc_lookup(pos, n);
        irr += c.a > 0.0f ? c.rgb : float3(0.0f, 0.0f, 0.0f);
        L = terrain_albedo_at(pos.xz) * misc.w * irr; // ECR-G14 ground bounce (1 = as is)
    } else if (hit_mesh) {
        if (!front) {
            L = float3(0.0f, 0.0f, 0.0f);
        } else {
            RtInstanceGpu ins = g_instances[inst];
            float3 pos = o + d * t_mesh;
            float3 n = -d; // ponytail: no vertex fetch, the hit faces the ray
            float3 irr = hit_direct_irradiance(pos, n, seed);
            float4 c = hc_lookup(pos, n);
            irr += c.a > 0.0f ? c.rgb : float3(0.0f, 0.0f, 0.0f);
            L = saturate(ins.albedo.rgb) * (1.0f - saturate(ins.params.y)) * irr + ins.emissive.rgb;
        }
    } else {
        L = sky_radiance(d);
    }
    L = clamp_radiance(L);
    uint idx = hc_find(hc_key(P, N), true);
    if (idx == 0xFFFFFFFFu) return;
    uint3 q = uint3(min(L * kHcFixed, float3(1.6e7f, 1.6e7f, 1.6e7f)));
    InterlockedAdd(g_hc_data[idx * 2u].x, q.x);
    InterlockedAdd(g_hc_data[idx * 2u].y, q.y);
    InterlockedAdd(g_hc_data[idx * 2u].z, q.z);
    InterlockedAdd(g_hc_data[idx * 2u].w, 1u);
}
