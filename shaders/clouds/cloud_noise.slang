#include "cloud_common.slang"

// ECR-G07 cloud inputs: tileable 3D noise (generated once), the 2D weather map (when coverage or
// type change) and the per-frame 512^2 cloud shadow map (sun transmittance through the layer).

[[vk::binding(0, 0)]]
cbuffer CloudGenConstants {
    CloudGpu cloud;
    float4 shadow_map; // xy: centre XZ (m), z: extent (m)
    uint4 dims;        // xyz: output size, w: seed
};

[[vk::binding(1, 0)]] Texture3D<float4> g_shape;
[[vk::binding(2, 0)]] Texture3D<float4> g_detail;
[[vk::binding(3, 0)]] Texture2D<float4> g_weather;
[[vk::binding(4, 0)]] SamplerState g_linear_repeat;
[[vk::binding(5, 0)]] [[vk::image_format("rgba8")]] RWTexture3D<float4> g_out_3d;
[[vk::binding(6, 0)]] [[vk::image_format("rgba8")]] RWTexture2D<float4> g_out_weather;
[[vk::binding(7, 0)]] [[vk::image_format("r16f")]] RWTexture2D<float> g_out_shadow;

uint pcg_hash(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float3 hash33(int3 cell, uint seed) {
    uint h = pcg_hash(uint(cell.x) ^ pcg_hash(uint(cell.y) ^ pcg_hash(uint(cell.z) ^ seed)));
    uint h2 = pcg_hash(h);
    uint h3 = pcg_hash(h2);
    return float3(float(h & 0xFFFFu), float(h2 & 0xFFFFu), float(h3 & 0xFFFFu)) / 65535.0f;
}

int3 wrap3(int3 c, int period) {
    return ((c % period) + period) % period;
}

// Tileable Worley (1 - nearest feature distance), `period` cells over the unit cube.
float worley3(float3 uvw, int period, uint seed) {
    float3 p = uvw * float(period);
    int3 cell = int3(floor(p));
    float3 f = p - float3(cell);
    float best = 1e9f;
    for (int z = -1; z <= 1; ++z) {
        for (int y = -1; y <= 1; ++y) {
            for (int x = -1; x <= 1; ++x) {
                int3 o = int3(x, y, z);
                float3 feature = float3(o) + hash33(wrap3(cell + o, period), seed);
                float3 d = feature - f;
                best = min(best, dot(d, d));
            }
        }
    }
    return 1.0f - saturate(sqrt(best));
}

// Tileable gradient (Perlin) noise in [-1, 1].
float perlin3(float3 uvw, int period, uint seed) {
    float3 p = uvw * float(period);
    int3 cell = int3(floor(p));
    float3 f = p - float3(cell);
    float3 u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    float result = 0.0f;
    float v[8];
    for (int i = 0; i < 8; ++i) {
        int3 o = int3(i & 1, (i >> 1) & 1, (i >> 2) & 1);
        float3 g = normalize(hash33(wrap3(cell + o, period), seed ^ 0x9E37u) * 2.0f - 1.0f + 1e-4f);
        v[i] = dot(g, f - float3(o));
    }
    float x00 = lerp(v[0], v[1], u.x);
    float x10 = lerp(v[2], v[3], u.x);
    float x01 = lerp(v[4], v[5], u.x);
    float x11 = lerp(v[6], v[7], u.x);
    result = lerp(lerp(x00, x10, u.y), lerp(x01, x11, u.y), u.z);
    return result;
}

float worley_fbm(float3 uvw, int period, uint seed) {
    return worley3(uvw, period, seed) * 0.625f + worley3(uvw, period * 2, seed + 1u) * 0.25f +
           worley3(uvw, period * 4, seed + 2u) * 0.125f;
}

// 128^3: r = Perlin-Worley, gba = Worley fbm at 4 / 8 / 16 cells.
[shader("compute")]
[numthreads(4, 4, 4)]
void cs_shape_noise(uint3 id : SV_DispatchThreadID) {
    if (any(id >= dims.xyz)) {
        return;
    }
    float3 uvw = (float3(id) + 0.5f) / float3(dims.xyz);
    uint seed = dims.w;
    float perlin = perlin3(uvw, 4, seed) * 0.5f + perlin3(uvw, 8, seed + 7u) * 0.25f + perlin3(uvw, 16, seed + 9u) * 0.125f;
    perlin = saturate(perlin * 0.9f + 0.5f);
    float w0 = worley_fbm(uvw, 4, seed + 11u);
    float perlin_worley = saturate(cloud_remap(perlin, w0 - 1.0f, 1.0f, 0.0f, 1.0f));
    g_out_3d[id] = float4(perlin_worley, w0, worley_fbm(uvw, 8, seed + 21u), worley_fbm(uvw, 16, seed + 31u));
}

// 32^3: rgb = Worley fbm at 2 / 4 / 8 cells.
[shader("compute")]
[numthreads(4, 4, 4)]
void cs_detail_noise(uint3 id : SV_DispatchThreadID) {
    if (any(id >= dims.xyz)) {
        return;
    }
    float3 uvw = (float3(id) + 0.5f) / float3(dims.xyz);
    uint seed = dims.w + 101u;
    g_out_3d[id] = float4(worley_fbm(uvw, 2, seed), worley_fbm(uvw, 4, seed + 5u), worley_fbm(uvw, 8, seed + 9u), 1.0f);
}

// 512^2 weather: r = coverage (exactly 0 / 1 at coverage 0 / 1), g = type around cloud_type.
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_weather(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= dims.xy)) {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5f) / float2(dims.xy);
    uint seed = dims.w + 307u;
    float3 p = float3(uv, 0.5f);
    float n = perlin3(p, 3, seed) * 0.5f + perlin3(p, 6, seed + 1u) * 0.3f + perlin3(p, 12, seed + 2u) * 0.2f;
    n = saturate(n * 0.8f + 0.5f);
    float coverage = cloud.layer.z;
    float r = coverage <= 0.0f ? 0.0f : (coverage >= 1.0f ? 1.0f : saturate(cloud_remap(n, 1.0f - coverage - 0.25f, 1.0f - coverage + 0.25f, 0.0f, 1.0f)));
    float type = saturate(cloud.layer.w + (perlin3(p, 4, seed + 9u)) * 0.3f);
    g_out_weather[id.xy] = float4(r, type, 0.0f, 1.0f);
}

// Sun transmittance through the layer above each texel of an XZ map centred on the camera
// (16 steps from the cloud base along the sun), blended toward 1 by (1 - strength).
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_cloud_shadow(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= dims.xy)) {
        return;
    }
    float3 L = normalize(cloud.sun.xyz);
    float strength = cloud.sun.w;
    if (L.y <= 0.02f || strength <= 0.0f) {
        g_out_shadow[id.xy] = 1.0f;
        return;
    }
    float2 uv = (float2(id.xy) + 0.5f) / float2(dims.xy);
    float2 xz = shadow_map.xy + (uv - 0.5f) * shadow_map.z;
    float3 p0 = float3(xz.x, cloud.layer.x, xz.y);
    float t_total = cloud.layer.y / max(L.y, 0.1f);
    const uint kSteps = 16u;
    float dt = t_total / float(kSteps);
    float od = 0.0f;
    for (uint i = 0; i < kSteps; ++i) {
        float3 p = p0 + L * ((float(i) + 0.5f) * dt);
        od += cloud_density(cloud, g_shape, g_detail, g_weather, g_linear_repeat, p, p.y, false) * dt;
    }
    float fade = smoothstep(0.02f, 0.1f, L.y);
    g_out_shadow[id.xy] = lerp(1.0f, exp(-od), strength * fade);
}
