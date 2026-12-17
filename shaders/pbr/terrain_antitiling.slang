#pragma once

// Terrain layer anti-tiling lattice (Terrain.anti_tiling): shared by terrain_material.slang and the
// mesh terrain blend (gbuffer_surface.slang), so a rock's ground band picks the same UV offsets as
// the terrain under it.

// Anti-tiling (detail0.x): integer lattice hash -> [0, 1).
float anti_tiling_hash(int2 p) {
    uint h = uint(p.x) * 0x8da6b343u ^ uint(p.y) * 0xd8163841u;
    h = (h ^ (h >> 16u)) * 0x7feb352du;
    h = (h ^ (h >> 15u)) * 0x846ca68bu;
    return float(h ^ (h >> 16u)) * (1.0f / 4294967296.0f);
}

// Smooth value noise with one cell per kAntiTilingCellTiles tiles.
static const float kAntiTilingCellTiles = 2.0f;
static const float kAntiTilingLevels = 8.0f;

float anti_tiling_noise(float2 uv) {
    float2 p = uv / kAntiTilingCellTiles;
    float2 i = floor(p);
    float2 f = p - i;
    f = f * f * (3.0f - 2.0f * f);
    int2 c = int2(i);
    return lerp(lerp(anti_tiling_hash(c), anti_tiling_hash(c + int2(1, 0)), f.x),
                lerp(anti_tiling_hash(c + int2(0, 1)), anti_tiling_hash(c + int2(1, 1)), f.x), f.y);
}

// The UV offset sample_layer (terrain_material.slang) gives most of a level's pixels: one fetch, no
// transition blend (callers that only need to match the terrain closely, not bit for bit).
float2 anti_tiling_offset(float2 uv, uint layer) {
    float k = anti_tiling_noise(uv + float(layer) * 17.0f) * kAntiTilingLevels;
    int ia = int(floor(k));
    int lv = (k - float(ia)) < 0.5f ? ia : ia + 1;
    return float2(anti_tiling_hash(int2(lv, int(layer))), anti_tiling_hash(int2(int(layer), lv + 64)));
}
