// Shared bindings and helpers for the hardware ray query passes (VK_KHR_ray_query).
static const float PI = 3.14159265358979323846f;

struct RtInstanceGpu {
    float4 albedo;      // rgb: base color, a: unused
    float4 emissive;    // rgb: emissive radiance
    float4 params;      // x: roughness, y: metallic
};

[[vk::binding(0, 0)]]
cbuffer RtConstants {
    float4x4 inv_view_proj;
    float4 camera_pos;      // xyz: world position
    float4 sun_dir;         // xyz: direction the light travels, w: normal bias
    float4 sun_radiance;    // rgb: linear radiance scale
    uint width;
    uint height;
    uint gi_rays;
    uint frame_seed;
    float max_dist;
    float pad0;
    float pad1;
    float pad2;
};

[[vk::binding(1, 0)]] Texture2D<float> g_depth_tex;
[[vk::binding(2, 0)]] Texture2D<float4> g_normal_tex;
[[vk::binding(3, 0)]] Texture2D<float4> g_rm_tex;
[[vk::binding(4, 0)]] SamplerState g_point_sampler;
[[vk::binding(5, 0)]] RaytracingAccelerationStructure g_tlas;
[[vk::binding(6, 0)]] StructuredBuffer<RtInstanceGpu> g_instances;
// Per-shader output format: rt_shadows defines RT_OUT_FORMAT "r16f" before including this file.
#ifndef RT_OUT_FORMAT
#define RT_OUT_FORMAT "rgba16f"
#endif
[[vk::image_format(RT_OUT_FORMAT)]]
[[vk::binding(7, 0)]] RWTexture2D<float4> g_out;

// normalize() that returns 0 for (near-)zero or non-finite-length input instead of NaN.
float3 safe_normalize(float3 v) {
    float l2 = dot(v, v);
    return l2 > 1e-12f ? v * rsqrt(l2) : float3(0, 0, 0);
}

float3 reconstruct_world_pos(float2 uv, float depth) {
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 world_h = mul(inv_view_proj, float4(ndc, depth, 1.0f));
    return world_h.xyz / max(abs(world_h.w), 1e-6f);
}

uint pcg_hash(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float rand01(inout uint seed) {
    seed = pcg_hash(seed);
    return float(seed & 0x00FFFFFFu) / 16777216.0f;
}

float3 sky_radiance(float3 dir) {
    float t = saturate(dir.y * 0.5f + 0.5f);
    return lerp(float3(0.55f, 0.62f, 0.72f), float3(0.20f, 0.40f, 0.90f), t);
}

// Closest-hit query. Returns true on hit and fills instance id + hit distance.
bool trace_closest(float3 origin, float3 dir, float tmax, out uint instance_id, out float hit_t) {
    RayDesc ray;
    ray.Origin = origin;
    ray.TMin = 0.0f;
    ray.Direction = dir;
    ray.TMax = tmax;
    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_NONE, 0xFFu, ray);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            q.CommitNonOpaqueTriangleHit();
        }
    }
    instance_id = 0u;
    hit_t = tmax;
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        return false;
    }
    instance_id = q.CommittedInstanceID();
    hit_t = q.CommittedRayT();
    return true;
}

// ponytail: geometric hit normal needs vertex fetch; approximate it as facing the ray
// (half-Lambert). Upgrade by binding per-instance vertex/index SSBOs.
float3 hit_radiance(uint instance_id, float3 ray_dir) {
    RtInstanceGpu inst = g_instances[instance_id];
    float3 to_light = -safe_normalize(sun_dir.xyz);
    float facing = 0.5f + 0.5f * dot(-ray_dir, to_light);
    float3 light = sun_radiance.rgb * facing + sky_radiance(float3(0, 1, 0)) * 0.5f;
    return inst.emissive.rgb + inst.albedo.rgb * light;
}
