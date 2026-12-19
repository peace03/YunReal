#include "rtl_common.slang"
#include "ddgi_common.slang"
#include "ddgi_rays.slang"
#include "rtl_direct.slang"
// Probe GI trace: one thread per (scheduled probe, ray). Writes rgb = radiance toward the probe,
// a = hit distance (negative = back face, a probe inside geometry; 1e4 = miss).

[[vk::image_format("rgba16f")]]
[[vk::binding(24, 0)]] RWTexture2D<float4> g_rays_out; // x: ray, y: probe

// Outgoing radiance of a diffuse hit: direct (rtl_direct.slang) + last frame's probes for the
// further bounces.
float3 shade_diffuse_hit(float3 pos, float3 n, float3 d, float3 albedo, inout uint seed) {
    float3 irr = hit_direct_irradiance(pos, n, seed);
    float4 bounce = ddgi_irradiance(pos, n, -d);
    irr += bounce.rgb * bounce.a;
    return albedo * irr;
}

[shader("compute")]
[numthreads(32, 1, 1)]
void cs_main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID) {
    uint probe = gid.y;
    uint ray = gid.x * 32u + tid.x;
    uint rays = uint(probe_params.x);
    if (probe >= probe_sched.w || ray >= rays) return;
    uint c;
    uint3 slot = slot_of_index(probe, c);
    if (cascade_base[c].w == 0) return;
    int3 world = world_of_slot(slot, c);
    uint2 st = g_probe_state[probe];
    bool fresh = st.x != probe_tag(world, c);
    if (!fresh && (probe % probe_sched.x) != probe_sched.y) return;

    float3 o = fresh ? probe_position(world, c) : probe_position_moved(world, c, st.y);
    float3 d = probe_ray_dir(ray, rays);
    uint seed = pcg_hash(probe * 131u + ray + pcg_hash(size.z));
    float tmax = probe_params.z;

    uint inst;
    float t_mesh;
    bool front;
    bool hit_mesh = tlas_closest(o, d, tmax, inst, t_mesh, front);
    float t_terrain = terrain_march(o, d, hit_mesh ? t_mesh : tmax, 24u);
    float4 result;
    if (t_terrain >= 0.0f) {
        float3 pos = o + d * t_terrain;
        float3 n = terrain_normal(pos.xz);
        float3 albedo = terrain_albedo_at(pos.xz) * misc.w; // ECR-G14 ground bounce (1 = as is)
        result = float4(clamp_radiance(shade_diffuse_hit(pos, n, d, albedo, seed)), t_terrain);
    } else if (hit_mesh) {
        if (!front) {
            // Back face: the probe sees the inside of a closed mesh.
            result = float4(0.0f, 0.0f, 0.0f, -t_mesh * 0.2f);
        } else {
            RtInstanceGpu ins = g_instances[inst];
            float3 pos = o + d * t_mesh;
            float3 n = -d; // ponytail: no vertex fetch, the hit faces the ray
            float3 albedo = saturate(ins.albedo.rgb) * (1.0f - saturate(ins.params.y));
            float3 rad = shade_diffuse_hit(pos, n, d, albedo, seed) + ins.emissive.rgb;
            result = float4(clamp_radiance(rad), t_mesh);
        }
    } else {
        result = float4(clamp_radiance(sky_radiance(d)), 1e4f);
    }
    g_rays_out[int2(ray, probe)] = result;
}
