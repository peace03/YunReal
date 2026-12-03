#include "../common/depth.slang"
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
    uint width;             // trace (output) extent; half of the G-Buffer when half-res
    uint height;
    uint gi_rays;
    uint frame_seed;
    float max_dist;
    float sun_angular_radius; // radians (cone half-angle for soft shadows)
    float max_radiance;       // firefly clamp on traced radiance
    uint env_flags;           // bit0: IBL cubemaps bound (bindings 8-10)
    uint gbuffer_width;       // full-res G-Buffer extent the depth/normal/rm inputs have
    uint gbuffer_height;
    uint2 rt_pad;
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

// Full-res G-Buffer pixel under the centre of output texel `tid` (identity at full res; exact for
// odd sizes too, e.g. 1279 -> 640). rt_denoise/rt_composite use the same mapping.
int2 gbuffer_pixel(uint2 tid) {
    float2 gbuf = float2(max(uint2(gbuffer_width, gbuffer_height), uint2(1, 1)));
    float2 trace = float2(max(uint2(width, height), uint2(1, 1)));
    return min(int2((float2(tid) + 0.5f) * gbuf / trace), int2(gbuf) - 1);
}

// G-Buffer pixel + its uv for output texel `tid`.
int2 gbuffer_sample(uint2 tid, out float2 uv) {
    int2 g = gbuffer_pixel(tid);
    uv = (float2(g) + 0.5f) / float2(max(gbuffer_width, 1u), max(gbuffer_height, 1u));
    return g;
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

#include "rt_sky.slang"

bool has_ibl() {
    return (env_flags & 1u) != 0u;
}

// Interleaved gradient noise (Jimenez 2014), decorrelated per frame.
float ign(float2 px, uint frame) {
    px += 5.588238f * float(frame & 63u);
    return frac(52.9829189f * frac(0.06711056f * px.x + 0.00583715f * px.y));
}

// Orthonormal basis around n.
void make_basis(float3 n, out float3 t, out float3 b) {
    float3 up = abs(n.y) < 0.99f ? float3(0, 1, 0) : float3(1, 0, 0);
    t = safe_normalize(cross(up, n));
    b = cross(n, t);
}

// Zeroes NaN/Inf and clamps luminance to max_radiance (firefly suppression).
float3 sanitize_radiance(float3 c) {
    if (any(isnan(c)) || any(isinf(c))) {
        return float3(0, 0, 0);
    }
    c = max(c, float3(0, 0, 0));
    float lum = dot(c, float3(0.2126f, 0.7152f, 0.0722f));
    return lum > max_radiance ? c * (max_radiance / lum) : c;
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

bool trace_any(float3 origin, float3 dir, float tmax) {
    RayDesc ray;
    ray.Origin = origin;
    ray.TMin = 0.0f;
    ray.Direction = dir;
    ray.TMax = tmax;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFFu, ray);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            q.CommitNonOpaqueTriangleHit();
        }
    }
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

// Radiance leaving a hit point toward the ray origin: Lambert sun (shadow-ray tested) +
// sky hemisphere ambient + emissive. Same sun radiance scale as the deferred pass.
// ponytail: the hit normal needs vertex fetch; it is approximated as facing the ray. Upgrade by
// binding per-instance vertex/index SSBOs.
float3 hit_radiance(uint instance_id, float3 origin, float3 ray_dir, float hit_t) {
    RtInstanceGpu inst = g_instances[instance_id];
    float3 n = -ray_dir;
    float3 L = -safe_normalize(sun_dir.xyz);
    float3 albedo = saturate(inst.albedo.rgb);
    float metallic = saturate(inst.params.y);
    float n_dot_l = saturate(dot(n, L));
    float3 direct = float3(0, 0, 0);
    if (n_dot_l > 0.0f) {
        float3 hit_pos = origin + ray_dir * hit_t + n * sun_dir.w;
        if (!trace_any(hit_pos, L, max_dist)) {
            direct = sun_radiance.rgb * (n_dot_l / PI);
        }
    }
    float3 diffuse = albedo * (1.0f - metallic) * (direct + sky_hemisphere_avg(n, has_ibl()));
    float3 specular = albedo * metallic * sky_radiance(reflect(ray_dir, n), has_ibl());
    return sanitize_radiance(inst.emissive.rgb + diffuse + specular);
}
