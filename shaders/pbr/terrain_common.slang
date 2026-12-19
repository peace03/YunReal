// ECR-G01 geometry clipmap terrain: shared constants, heightfield sampling and the clipmap
// vertex transform (CPU mirror: engine/render/pbr/src/terrain_clipmap.cpp).

[[vk::binding(0, 0)]]
cbuffer TerrainConstants {
    float4x4 view_proj;       // G-Buffer: jittered camera; CSM: cascade light view-proj
    float4x4 prev_view_proj;
    float4 jitter_inv_res;    // xy: TAA jitter (pixels), zw: 1 / resolution
    float4 camera_pos;        // xyz: world-space camera position
    float4 lod_camera;        // xy: terrain-local LOD camera XZ, z: morph start, w: morph end (cells)
    float4 origin_spacing;    // xyz: world position of sample (0, 0), w: sample spacing (m)
    float4 extent_samples;    // xy: local extent (m), zw: sample count (x, z)
    float4 material0;         // x: layer count, y: cliff layer, z: cliff |N.y| threshold, w: blend depth
    float4 material1;         // x: detail fade start (m), y: fade end (m), z: has macro, w: splat map count
    float4 layer_tiling[2];   // tiling (m) of layers 0-7
    float4 vt_params;         // x: SVT macro albedo on, y: pages per side at mip 0, z: mip count
    float4 wet0;              // ECR-G06 shore wetness: sea level, wet band, run-up, darken (0 = no water)
    float4 wet1;              // xy: shore wave vector, z: omega * t, w: roughness drop
    float4 layer0;            // ECR-G09 layering (material_layering.slang); all amounts 0 = off
    float4 layer1;
    float4 layer2;
    float4 layer3;
    float4 tint_holes;        // x: near-field macro tint (0 = off), y: tint macro texel floor (m), z: hole count,
                              // w: SVT mip of that floor (CPU terrain_vt_tint_floor_mip, shared with the feedback)
    float4 holes[8];          // terrain-local XZ rectangles not drawn: xy min, zw max
    float4 detail0;           // x: layer anti-tiling (0 = off), y: macro normal strength (0 = off),
                              // z: steep detail tiling (m, 0 = off), w: steep detail strength
    float4 wet_a;             // 2.5-B2 rain wetness (surface_wetness.slang); wet_c.z = 0: off
    float4 wet_b;
    float4 wet_c;
    float4 detail1;           // item 176 rock detail (surface_detail.slang): x strength (0 = off), y feature scale, z fade distance (m, 0 = none), w patchiness (ECR-G16)
};

// Heights in meters (R32_FLOAT); read with Load() only (R32F linear filtering is optional).
[[vk::binding(1, 0)]]
Texture2D<float> g_terrain_heights;

struct TerrainPatch {
    float4 origin_cell_level; // xy: local min corner (m), z: cell size (m), w: level
    uint4 quads;              // xy: quads in x/z
};

[[vk::binding(2, 0)]]
StructuredBuffer<TerrainPatch> g_terrain_patches;

float terrain_height_texel(int2 t) {
    int2 max_t = int2(extent_samples.zw) - 1;
    return g_terrain_heights.Load(int3(clamp(t, int2(0, 0), max_t), 0));
}

// Triangle-interpolated height with the (x, z) -> (x + 1, z + 1) diagonal used by Jolt.
float terrain_height(float2 local_xz) {
    float2 uv = clamp(local_xz / origin_spacing.w, float2(0.0f, 0.0f), extent_samples.zw - 1.0f);
    int2 i = min(int2(uv), int2(extent_samples.zw) - 2);
    float2 f = uv - float2(i);
    float h00 = terrain_height_texel(i);
    float h11 = terrain_height_texel(i + int2(1, 1));
    if (f.y >= f.x) {
        float h01 = terrain_height_texel(i + int2(0, 1));
        return h00 + f.y * (h01 - h00) + f.x * (h11 - h01);
    }
    float h10 = terrain_height_texel(i + int2(1, 0));
    return h00 + f.x * (h10 - h00) + f.y * (h11 - h10);
}

// Bilinear height (smooth normals, independent of the clipmap level).
float terrain_height_bilinear(float2 uv) {
    int2 i = int2(floor(uv));
    float2 f = uv - float2(i);
    float a = terrain_height_texel(i);
    float b = terrain_height_texel(i + int2(1, 0));
    float c = terrain_height_texel(i + int2(0, 1));
    float d = terrain_height_texel(i + int2(1, 1));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

// Heightmap normal from central differences one sample apart: stable across LOD transitions.
float3 terrain_normal(float2 local_xz) {
    float2 uv = local_xz / origin_spacing.w;
    float hl = terrain_height_bilinear(uv - float2(1.0f, 0.0f));
    float hr = terrain_height_bilinear(uv + float2(1.0f, 0.0f));
    float hd = terrain_height_bilinear(uv - float2(0.0f, 1.0f));
    float hu = terrain_height_bilinear(uv + float2(0.0f, 1.0f));
    float inv = 1.0f / (2.0f * origin_spacing.w);
    return normalize(float3((hl - hr) * inv, 1.0f, (hd - hu) * inv));
}

// Terrain-local XZ of patch vertex `grid` after morphing toward the coarser level.
float2 terrain_vertex_local(float2 grid, uint instance) {
    TerrainPatch patch = g_terrain_patches[instance];
    float cell = patch.origin_cell_level.z;
    // Integer grid index (exact in float below 2^24): parity and positions stay exact for any cell
    // size, and (2G) * cell == G * (2 * cell) bitwise, so fine/coarse seam vertices coincide.
    float2 g = round(patch.origin_cell_level.xy / cell) + min(grid, float2(patch.quads.xy));
    float2 p = g * cell;
    float2 d2 = abs(p - lod_camera.xy);
    float dist = max(d2.x, d2.y);
    float alpha = saturate((dist - lod_camera.z * cell) / ((lod_camera.w - lod_camera.z) * cell));
    float2 odd = g - 2.0f * floor(g * 0.5f);
    p = (g - odd * alpha) * cell;
    return clamp(p, float2(0.0f, 0.0f), extent_samples.xy);
}

// True inside a hole rectangle (hole pipelines discard these fragments; no holes = never called).
bool terrain_in_hole(float2 local_xz) {
    uint count = min(uint(tint_holes.z), 8u);
    for (uint i = 0u; i < count; ++i) {
        float4 r = holes[i];
        if (all(local_xz >= r.xy) && all(local_xz < r.zw)) {
            return true;
        }
    }
    return false;
}

float3 terrain_world_pos(float2 local_xz) {
    return origin_spacing.xyz + float3(local_xz.x, terrain_height(local_xz), local_xz.y);
}
