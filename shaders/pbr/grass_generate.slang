// Stage 2.5 GPU grass placement: one thread per world-anchored grid cell around the camera places a
// jittered candidate, culls it (distance thinning, terrain extent, altitude, slope, splat-layer and
// patch density, frustum), shapes it from two noise levels (patch, Voronoi clump) and appends it to
// the near (LOD0) or far (LOD1) blade list with the terrain albedo/normal at its root. cs_reset /
// cs_finalize clear the counters and write the two DrawIndexedIndirect argument sets.
#include "grass_common.slang"

[[vk::binding(0, 0)]] ConstantBuffer<GrassConstants> g;
[[vk::binding(1, 0)]] Texture2D<float> g_heights;
[[vk::binding(2, 0)]] Texture2D<float4> g_splat0;
[[vk::binding(3, 0)]] Texture2D<float4> g_splat1;
[[vk::binding(4, 0)]] Texture2D<float4> g_macro;
[[vk::binding(5, 0)]] Texture2DArray<float4> g_layers;
[[vk::binding(6, 0)]] SamplerState g_clamp;
[[vk::binding(7, 0)]] RWStructuredBuffer<GrassBlade> g_blades;
[[vk::binding(8, 0)]] RWStructuredBuffer<uint> g_counters; // 0 near, 1 far, 2 dropped
[[vk::binding(9, 0)]] RWStructuredBuffer<uint> g_args;     // 2 x DrawIndexedIndirect

static const uint kNearIndices = 39u; // 3 * (2 * (7 - 1) + 1)
static const uint kFarIndices = 15u;  // 3 * (2 * (3 - 1) + 1)

[shader("compute")][numthreads(1, 1, 1)]
void cs_reset(uint3 tid : SV_DispatchThreadID) {
    g_counters[0] = 0u;
    g_counters[1] = 0u;
    g_counters[2] = 0u;
    g_counters[3] = 0u;
}

[shader("compute")][numthreads(1, 1, 1)]
void cs_finalize(uint3 tid : SV_DispatchThreadID) {
    uint n = g_counters[0];
    uint f = g_counters[1];
    g_args[0] = kNearIndices;
    g_args[1] = min(n, g.caps.x);
    g_args[2] = 0u;
    g_args[3] = 0u;
    g_args[4] = 0u;
    g_args[5] = kFarIndices;
    g_args[6] = min(f, g.caps.y);
    g_args[7] = kNearIndices;
    g_args[8] = 0u;
    g_args[9] = 0u;
    g_counters[2] = (n - min(n, g.caps.x)) + (f - min(f, g.caps.y));
}

float height_texel(int2 t) {
    int2 max_t = int2(g.terrain_extent.zw) - 1;
    return g_heights.Load(int3(clamp(t, int2(0, 0), max_t), 0));
}

float height_bilinear(float2 uv) {
    int2 i = int2(floor(uv));
    float2 f = uv - float2(i);
    return lerp(lerp(height_texel(i), height_texel(i + int2(1, 0)), f.x),
                lerp(height_texel(i + int2(0, 1)), height_texel(i + int2(1, 1)), f.x), f.y);
}

// Same triangle split as terrain_common.slang's terrain_height (roots sit on the drawn surface).
float terrain_height(float2 local_xz) {
    float2 uv = clamp(local_xz / g.terrain_origin.w, float2(0.0f, 0.0f), g.terrain_extent.zw - 1.0f);
    int2 i = min(int2(uv), int2(g.terrain_extent.zw) - 2);
    float2 f = uv - float2(i);
    float h00 = height_texel(i);
    float h11 = height_texel(i + int2(1, 1));
    if (f.y >= f.x) {
        float h01 = height_texel(i + int2(0, 1));
        return h00 + f.y * (h01 - h00) + f.x * (h11 - h01);
    }
    float h10 = height_texel(i + int2(1, 0));
    return h00 + f.x * (h10 - h00) + f.y * (h11 - h10);
}

float3 terrain_normal(float2 local_xz) {
    float2 uv = local_xz / g.terrain_origin.w;
    float hl = height_bilinear(uv - float2(1.0f, 0.0f));
    float hr = height_bilinear(uv + float2(1.0f, 0.0f));
    float hd = height_bilinear(uv - float2(0.0f, 1.0f));
    float hu = height_bilinear(uv + float2(0.0f, 1.0f));
    float inv = 1.0f / (2.0f * g.terrain_origin.w);
    return normalize(float3((hl - hr) * inv, 1.0f, (hd - hu) * inv));
}

float patch_density(float2 p) {
    float cov = saturate(g.clump.w);
    if (cov >= 1.0f) return 1.0f;
    if (cov <= 0.0f) return 0.0f;
    float size = max(g.clump.z, 0.01f);
    float n = 0.65f * grass_value_noise(p / size, g.info.x * 7u + 11u) +
              0.35f * grass_value_noise(p / (size * 0.37f), g.info.x * 7u + 23u);
    float edge = 1.0f - cov;
    return grass_smoothstep(edge - 0.12f, edge + 0.12f, n);
}

// Nearest Voronoi clump center (mirror: grass::nearest_clump); w = clump id.
float3 nearest_clump(float2 p) {
    float cs = max(g.clump.x, 0.01f);
    int2 gc = int2(floor(p / cs));
    float3 best = float3(p, 0.0f);
    float best_d2 = 1e30f;
    for (int dz = -1; dz <= 1; ++dz) {
        for (int dx = -1; dx <= 1; ++dx) {
            int2 c = gc + int2(dx, dz);
            float2 center = (float2(c) + float2(0.15f + 0.7f * grass_cell_random(c, g.info.x, 7u),
                                                0.15f + 0.7f * grass_cell_random(c, g.info.x, 8u))) * cs;
            float2 dv = p - center;
            float d2 = dot(dv, dv);
            if (d2 < best_d2) {
                best_d2 = d2;
                best = float3(center, grass_cell_random(c, g.info.x, 9u));
            }
        }
    }
    return best;
}

bool in_frustum(float3 c, float r) {
    for (uint i = 0u; i < 6u; ++i) {
        if (dot(g.planes[i].xyz, c) + g.planes[i].w < -r) {
            return false;
        }
    }
    return true;
}

// Splat-weighted layer density and low-frequency ground albedo (the terrain's near-field colour
// averaged over a tile: each layer's last mip, tinted toward the macro like terrain_material).
void splat_sample(float2 uv, out float density, out float3 ground) {
    float4 w0 = g.info.z > 0u ? g_splat0.SampleLevel(g_clamp, uv, 0.0f) : float4(1.0f, 0.0f, 0.0f, 0.0f);
    float4 w1 = g.info.z > 1u ? g_splat1.SampleLevel(g_clamp, uv, 0.0f) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    float sum = dot(w0, float4(1.0f, 1.0f, 1.0f, 1.0f)) + dot(w1, float4(1.0f, 1.0f, 1.0f, 1.0f));
    float inv = 1.0f / max(sum, 1e-3f);
    density = (dot(w0, g.layer_density[0]) + dot(w1, g.layer_density[1])) * inv;
    float3 avg = float3(0.0f, 0.0f, 0.0f);
    uint layers = min(g.info.y, 8u);
    for (uint i = 0u; i < layers; ++i) {
        float w = i < 4u ? w0[i] : w1[i - 4u];
        if (w > 0.0f) {
            avg += w * g_layers.SampleLevel(g_clamp, float3(0.5f, 0.5f, float(i)), 16.0f).rgb;
        }
    }
    avg *= inv;
    bool macro = (g.info.w & 1u) != 0u;
    float3 m = macro ? g_macro.SampleLevel(g_clamp, uv, 0.0f).rgb : avg;
    ground = layers == 0u ? (macro ? m : g.base_color.rgb) : lerp(avg, m, macro ? saturate(g.terrain_misc.x) : 0.0f);
}

[shader("compute")][numthreads(8, 8, 1)]
void cs_generate(uint3 tid : SV_DispatchThreadID) {
    uint dim = uint(g.grid.z);
    if (tid.x >= dim || tid.y >= dim) return;
    int2 cell = g.grid.xy + int2(tid.xy);
    uint seed = g.info.x;
    float spacing = g.grid_params.x;
    float radius = g.grid_params.y;
    float2 p = (float2(cell) + float2(grass_cell_random(cell, seed, 1u), grass_cell_random(cell, seed, 2u))) * spacing;
    float3 clump = float3(p, 0.0f);
    if (g.shape.z > 0.0f) { // tussocks: gather the roots toward their clump center (mirror: tighten_to_clump)
        clump = nearest_clump(p);
        p = clump.xy + (p - clump.xy) * (1.0f - 0.8f * g.shape.z);
    }
    float d = distance(p, g.camera_pos.xz);
    if (d >= radius) return;
    float keep = lerp(1.0f, clamp(g.blade1.x, 0.01f, 1.0f), grass_smoothstep(g.grid_params.w, radius, d));
    if (grass_cell_random(cell, seed, 3u) >= keep) return;
    float2 local = p - g.terrain_origin.xz;
    if (any(local < float2(0.0f, 0.0f)) || any(local > g.terrain_extent.xy)) return;
    float y = g.terrain_origin.y + terrain_height(local);
    if (y < g.rules.y || y > g.rules.z) return;
    float3 n = terrain_normal(local);
    if (n.y < g.rules.x) return;
    float density;
    float3 ground;
    splat_sample(local / max(g.terrain_extent.xy, float2(1e-3f, 1e-3f)), density, ground);
    float patch = patch_density(p);
    if (grass_cell_random(cell, seed, 4u) >= saturate(density * patch)) return;

    // Clump: shared height and tint, lean away from the center, facing biased along the lean.
    if (g.shape.z <= 0.0f) clump = nearest_clump(p);
    float cstr = saturate(g.clump.y);
    float2 away = p - clump.xy;
    float alen = length(away);
    float2 lean_dir = alen > 1e-4f ? away / alen : float2(1.0f, 0.0f);
    float own = grass_cell_random(cell, seed, 5u);
    float hrand = lerp(own, clump.z, cstr);
    float h = lerp(g.blade0.x, g.blade0.y, hrand) * (0.65f + 0.35f * patch);
    h *= grass_smoothstep(0.0f, 1.0f, (radius - d) / max(g.grid_params.z, 1e-3f));
    if (h < 0.01f) return;
    float yaw_rand = grass_cell_random(cell, seed, 6u) * kGrassTwoPi;
    float yaw_clump = atan2(lean_dir.y, lean_dir.x);
    float2 yv = lerp(float2(cos(yaw_rand), sin(yaw_rand)), float2(cos(yaw_clump), sin(yaw_clump)), 0.7f * cstr);
    float yaw = atan2(yv.y, yv.x);
    float lean = saturate(cstr * saturate(alen / max(g.clump.x, 0.01f)) + 0.25f * grass_cell_random(cell, seed, 10u) + g.shape.y);

    float3 root = float3(p.x, y, p.y);
    if (!in_frustum(root + float3(0.0f, 0.5f * h, 0.0f), 1.2f * h + 0.05f)) return;

    GrassBlade b;
    b.root = root;
    b.height = h;
    b.width = g.blade0.z * min(1.0f / keep, 4.0f);
    float yaw01 = frac(yaw / kGrassTwoPi + 1.0f);
    b.yaw_lean = uint(yaw01 * 65535.0f) | (uint(lean * 255.0f) << 16u) |
                 (uint(grass_cell_random(cell, seed, 11u) * 255.0f) << 24u);
    float gmix = grass_smoothstep(radius - 2.5f * g.grid_params.z, radius, d);
    b.ground = grass_pack_unorm4(float4(sqrt(saturate(ground)), gmix));
    float2 nxz = n.xz * 0.5f + 0.5f;
    b.normal_tint = uint(round(saturate(nxz.x) * 255.0f)) | (uint(round(saturate(nxz.y) * 255.0f)) << 8u) |
                    (uint(grass_cell_random(int2(clump.xy * 64.0f), seed, 12u) * 255.0f) << 16u) |
                    (uint(lerp(own, clump.z, 0.8f) * 255.0f) << 24u);

    bool near = d < g.grid_params.w;
    uint slot;
    InterlockedAdd(g_counters[near ? 0u : 1u], 1u, slot);
    uint cap = near ? g.caps.x : g.caps.y;
    if (slot < cap) {
        g_blades[(near ? 0u : g.caps.x) + slot] = b;
    }
}
