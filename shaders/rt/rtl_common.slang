#include "../common/depth.slang"
#include "../common/pbr.slang"
#include "../pbr/thin_translucency.slang"
// 2026 lighting (RtLightingPipeline): bindings and helpers shared by the probe GI (ddgi_*) and
// ReSTIR DI (restir_*) passes. Every pass binds the same layout (C++: rt_lighting_pipeline.cpp);
// pass-specific outputs live at bindings 24-27 and are declared by each pass.
static const float3 kLum = float3(0.2126f, 0.7152f, 0.0722f);
static const uint kProbeCascades = 3u;

struct RtInstanceGpu {
    float4 albedo;   // rgb: base color
    float4 emissive; // rgb: emissive radiance
    float4 params;   // x: roughness, y: metallic
};

struct LightGpu {
    float4 position_range; // xyz: world position, w: range (m)
    float4 radiance;       // rgb: color * intensity (deferred point-light scale), w: source radius (m)
};

[[vk::binding(0, 0)]]
cbuffer RtLightingConstants {
    float4x4 inv_view_proj;  // jittered current camera
    float4x4 view_proj;      // jittered current camera
    float4x4 prev_view_proj; // previous camera (unjittered)
    float4 camera_pos;       // xyz, w: near plane
    float4 prev_camera_pos;  // xyz
    float4 sun_dir;          // xyz: unit vector toward the sun, w: ray normal bias (m)
    float4 sun_radiance;     // rgb: deferred sun radiance, w: 1 = sun casts shadows
    float4 sky;              // x: IBL intensity, y: 1 = IBL cubes bound, z: env cube mip for ray misses, w: radiance clamp
    uint4 size;              // x, y: render size, z: frame index, w: flags (bit0 TLAS valid, bit1 terrain)
    float4 cascade_origin[3]; // xyz: world position of probe (0,0,0) of the window, w: spacing (m)
    int4 cascade_base[3];     // xyz: world probe index of window probe (0,0,0)
    uint4 probe_grid;         // xyz: probes per axis, w: probes per cascade
    float4 probe_params;      // x: rays per probe, y: hysteresis, z: max ray distance, w: intensity
    uint4 probe_sched;        // x: update period, y: frame phase, z: atlas tile columns, w: probe count
    float4 terrain_origin;    // xyz: world position of sample (0,0), w: spacing (m)
    float4 terrain_size;      // xy: samples, z: layer count, w: material flags (bit0 splat, bit1 layers, bit2 macro)
    float4 terrain_albedo;    // rgb: fallback albedo
    uint4 light_params;       // x: lights, y: RIS candidates, z: spatial samples, w: flags (bit0 temporal, bit1 shadows, bit2 history valid)
    uint4 tiles;              // x, y: light tiles, z: max lights per tile, w: a-trous step
    float4 misc;              // x: frame random rotation, y: probe GI IBL mix, z: upsample outputs (bit0 probe GI, bit1 many lights), w: terrain bounce scale
    uint4 lowres;             // xy: size of the low-res lighting buffers, z: scale (full px = low px * z)
    float4 probe_tint;        // rgb: probe irradiance tint (ECR-G14)
};

[[vk::binding(1, 0)]] Texture2D<float> g_depth;
[[vk::binding(2, 0)]] Texture2D<float4> g_normal;
[[vk::binding(3, 0)]] Texture2D<float4> g_rm;       // r: emissive, g: roughness, b: metallic, a: 1 - translucency
[[vk::binding(4, 0)]] Texture2D<float4> g_albedo;
[[vk::binding(5, 0)]] Texture2D<float2> g_velocity; // cur_uv - prev_uv
[[vk::binding(6, 0)]] SamplerState g_point;
[[vk::binding(7, 0)]] SamplerState g_linear;
#ifndef YR_SW_TRACE
[[vk::binding(8, 0)]] RaytracingAccelerationStructure g_tlas;
#endif
[[vk::binding(9, 0)]] StructuredBuffer<RtInstanceGpu> g_instances;
[[vk::binding(10, 0)]] TextureCube<float4> g_env_cube;
[[vk::binding(11, 0)]] TextureCube<float4> g_irr_cube;
[[vk::binding(12, 0)]] Texture2D<float> g_terrain_heights;
[[vk::binding(13, 0)]] Texture2D<float4> g_terrain_splat;
[[vk::binding(14, 0)]] Texture2DArray<float4> g_terrain_layers;
[[vk::binding(15, 0)]] Texture2D<float4> g_terrain_macro;
[[vk::binding(16, 0)]] Texture2D<float4> g_probe_irr;   // irradiance atlas (8x8 texel tiles)
[[vk::binding(17, 0)]] Texture2D<float2> g_probe_dist;  // distance moments atlas (16x16 texel tiles)
[[vk::binding(18, 0)]] StructuredBuffer<uint2> g_probe_state; // x: world tag (0 = never traced), y: bit0 active
[[vk::binding(19, 0)]] StructuredBuffer<LightGpu> g_lights;
[[vk::binding(20, 0)]] StructuredBuffer<uint> g_tile_lights;  // per tile: count, then indices
[[vk::binding(21, 0)]] Texture2D<float4> g_in_a;
[[vk::binding(22, 0)]] Texture2D<float4> g_in_b;
[[vk::binding(23, 0)]] StructuredBuffer<uint2> g_reservoirs_in;

// ---------------------------------------------------------------------------------------------
// Utilities

float3 safe_normalize(float3 v) {
    float l2 = dot(v, v);
    return l2 > 1e-12f ? v * rsqrt(l2) : float3(0.0f, 1.0f, 0.0f);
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

bool has_tlas() { return (size.w & 1u) != 0u; }
bool has_terrain() { return (size.w & 2u) != 0u; }

float3 clamp_radiance(float3 c) {
    if (any(isnan(c)) || any(isinf(c))) return float3(0.0f, 0.0f, 0.0f);
    c = max(c, float3(0.0f, 0.0f, 0.0f));
    float l = dot(c, kLum);
    return l > sky.w ? c * (sky.w / l) : c;
}

float3 world_from_depth(float2 uv, float depth) {
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 h = mul(inv_view_proj, float4(ndc, depth, 1.0f));
    return h.xyz / max(abs(h.w), 1e-6f);
}

float2 pixel_uv(int2 px) {
    return (float2(px) + 0.5f) / float2(max(size.xy, uint2(1, 1)));
}

// Full-resolution pixel shaded by low-res pixel `lp` (the top-left pixel of its block).
int2 lo_to_full(int2 lp) {
    return min(lp * int(max(lowres.z, 1u)), int2(size.xy) - 1);
}

// Octahedral mapping (unit vector <-> [-1, 1]^2).
float2 sign_not_zero(float2 v) { return float2(v.x >= 0.0f ? 1.0f : -1.0f, v.y >= 0.0f ? 1.0f : -1.0f); }

float2 oct_encode(float3 v) {
    float l1 = abs(v.x) + abs(v.y) + abs(v.z);
    float2 r = v.xz / max(l1, 1e-6f);
    if (v.y < 0.0f) r = (1.0f - abs(r.yx)) * sign_not_zero(r);
    return r;
}

float3 oct_decode(float2 e) {
    float3 v = float3(e.x, 1.0f - abs(e.x) - abs(e.y), e.y);
    if (v.y < 0.0f) v.xz = (1.0f - abs(v.zx)) * sign_not_zero(v.xz);
    return normalize(v);
}

// ---------------------------------------------------------------------------------------------
// Sky seen by traced rays: the IBL environment at the deferred pass's IBL intensity.

float3 sky_radiance(float3 dir) {
    if (sky.y > 0.5f) {
        return g_env_cube.SampleLevel(g_linear, dir, sky.z).rgb * sky.x;
    }
    float t = saturate(dir.y * 0.5f + 0.5f);
    return lerp(float3(0.04f, 0.04f, 0.05f), float3(0.18f, 0.24f, 0.32f), t);
}

// ---------------------------------------------------------------------------------------------
// RT scene: TLAS meshes + terrain heightfield.

#ifdef YR_SW_TRACE // G4-c: no ray query, traced through a compute BVH
#include "soft_trace.slang"
#else
bool tlas_closest(float3 o, float3 d, float tmax, out uint inst, out float t, out bool front) {
    inst = 0u;
    t = tmax;
    front = true;
    if (!has_tlas()) return false;
    RayDesc ray;
    ray.Origin = o;
    ray.TMin = 0.0f;
    ray.Direction = d;
    ray.TMax = tmax;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_FORCE_OPAQUE, 0xFFu, ray);
    q.Proceed();
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) return false;
    inst = q.CommittedInstanceID();
    t = q.CommittedRayT();
    front = q.CommittedTriangleFrontFace();
    return true;
}

bool tlas_any(float3 o, float3 d, float tmax) {
    if (!has_tlas()) return false;
    RayDesc ray;
    ray.Origin = o;
    ray.TMin = 0.0f;
    ray.Direction = d;
    ray.TMax = tmax;
    RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> q;
    q.TraceRayInline(g_tlas, RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFFu, ray);
    q.Proceed();
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}
#endif

float terrain_texel(int2 t) {
    int2 m = int2(terrain_size.xy) - 1;
    return g_terrain_heights.Load(int3(clamp(t, int2(0, 0), m), 0));
}

// Bilinear terrain height (world y) at world xz; -inf outside the heightfield.
float terrain_height(float2 xz) {
    float2 uv = (xz - terrain_origin.xz) / terrain_origin.w;
    if (any(uv < 0.0f) || any(uv > terrain_size.xy - 1.0f)) return -1e30f;
    int2 i = min(int2(floor(uv)), int2(terrain_size.xy) - 2);
    float2 f = uv - float2(i);
    float a = terrain_texel(i);
    float b = terrain_texel(i + int2(1, 0));
    float c = terrain_texel(i + int2(0, 1));
    float d = terrain_texel(i + int2(1, 1));
    return terrain_origin.y + lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

float3 terrain_normal(float2 xz) {
    float s = terrain_origin.w;
    float hl = terrain_height(xz - float2(s, 0.0f));
    float hr = terrain_height(xz + float2(s, 0.0f));
    float hd = terrain_height(xz - float2(0.0f, s));
    float hu = terrain_height(xz + float2(0.0f, s));
    if (hl < -1e29f || hr < -1e29f || hd < -1e29f || hu < -1e29f) return float3(0.0f, 1.0f, 0.0f);
    return normalize(float3(hl - hr, 2.0f * s, hd - hu));
}

float3 terrain_albedo_at(float2 xz) {
    uint mat = uint(terrain_size.w);
    float2 uv = (xz - terrain_origin.xz) / (terrain_origin.w * max(terrain_size.xy - 1.0f, 1.0f));
    if ((mat & 4u) != 0u) return g_terrain_macro.SampleLevel(g_linear, uv, 6.0f).rgb;
    if ((mat & 2u) == 0u) return terrain_albedo.rgb;
    // Mean color of each layer (last mip) weighted by splat map 0 (layers 0-3).
    float4 w = (mat & 1u) != 0u ? g_terrain_splat.SampleLevel(g_linear, uv, 0.0f) : float4(1.0f, 0.0f, 0.0f, 0.0f);
    uint layers = min(uint(terrain_size.z), 4u);
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float wsum = 0.0f;
    for (uint i = 0u; i < layers; ++i) {
        float wi = w[i];
        sum += wi * g_terrain_layers.SampleLevel(g_linear, float3(0.5f, 0.5f, float(i)), 16.0f).rgb;
        wsum += wi;
    }
    return wsum > 1e-3f ? sum / wsum : terrain_albedo.rgb;
}

// Heightfield march: `steps` growing steps then 5 bisections. Returns hit distance or -1.
float terrain_march(float3 o, float3 d, float tmax, uint steps) {
    if (!has_terrain()) return -1.0f;
    float t_prev = 0.0f;
    float h0 = terrain_height(o.xz);
    if (h0 > -1e29f && o.y < h0) return 0.0f;
    float step0 = tmax / float((steps * (steps + 1u)) / 2u);
    float t = 0.0f;
    for (uint i = 1u; i <= steps; ++i) {
        t += step0 * float(i);
        float3 p = o + d * t;
        float h = terrain_height(p.xz);
        if (h > -1e29f && p.y < h) {
            float lo = t_prev;
            float hi = t;
            [unroll] for (uint k = 0u; k < 5u; ++k) {
                float mid = 0.5f * (lo + hi);
                float3 q = o + d * mid;
                if (q.y < terrain_height(q.xz)) hi = mid; else lo = mid;
            }
            return hi;
        }
        t_prev = t;
    }
    return -1.0f;
}

// True when anything blocks o -> o + d * tmax.
bool occluded(float3 o, float3 d, float tmax, uint terrain_steps) {
    if (tlas_any(o, d, tmax)) return true;
    return terrain_march(o, d, tmax, terrain_steps) >= 0.0f;
}
