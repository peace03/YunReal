#pragma once

// 2.5-B2 rain wetness (ecs::SurfaceWetness, CPU packing: pbr_detail::surface_wetness_constants), shared
// by the mesh and terrain G-Buffer passes. After Lagarde, "Water drop 2b/3b" (2013):
//   * porous darkening: a wet porous surface (soil, stone, wood) scatters less light inside, so its
//     albedo darkens and saturates well before a water film forms; the film then drops the roughness
//     toward ~0.1 (wet^2: damp ground stays dull);
//   * puddles: water fills the low points of a fill signal (terrain heightmap hollows + patch noise +
//     the layer micro height, or a material height map). Under water the normal flattens to +Y and
//     the roughness drops to puddle_roughness; reflections come from the deferred IBL + SSR pass;
//   * rain ripples: expanding rings in three offset cell grids with random phases (analytic normal
//     slope, one cell per grid), faded out where a cell gets smaller than a few pixels.
// Constants (zero vectors = off, every function returns before touching its inputs):
//   wet_a: x wetness 0-1, y puddle coverage 0-1, z 1 / puddle patch size (1/m), w rain intensity 0-1
//   wet_b: x 1 / ripple cell size (1/m), y puddle roughness, z puddle min normal.y, w ripple time (s)
//   wet_c: x hollow radius (m), y 1 / hollow depth (1/m), z enabled (0 / 1), w ripple strength

uint wet_hash_u(int2 p, uint seed) {
    uint h = uint(p.x) * 0x8da6b343u ^ uint(p.y) * 0xd8163841u ^ seed * 0xcb1ab31fu;
    h = (h ^ (h >> 16u)) * 0x7feb352du;
    h = (h ^ (h >> 15u)) * 0x846ca68bu;
    return h ^ (h >> 16u);
}

float wet_hash(int2 p, uint seed) {
    return float(wet_hash_u(p, seed)) * (1.0f / 4294967296.0f);
}

// Smooth value noise in [0, 1], one lattice cell per unit of p.
float wet_value_noise(float2 p, uint seed) {
    float2 i = floor(p);
    float2 f = p - i;
    f = f * f * (3.0f - 2.0f * f);
    int2 c = int2(i);
    return lerp(lerp(wet_hash(c, seed), wet_hash(c + int2(1, 0), seed), f.x),
                lerp(wet_hash(c + int2(0, 1), seed), wet_hash(c + int2(1, 1), seed), f.x), f.y);
}

// Two octaves of patch noise for puddle placement, in [0, 1].
float wet_patch_noise(float2 xz, float inv_scale) {
    float2 p = xz * inv_scale;
    return wet_value_noise(p, 11u) * 0.7f + wet_value_noise(p * 2.7f + 5.3f, 23u) * 0.3f;
}

bool wet_enabled(float4 wet_c) {
    return wet_c.z > 0.5f;
}

// Exposure of a surface to rain from its world normal: up-facing fully, walls half, overhangs dry.
float wet_exposure(float3 N) {
    return saturate(0.5f + 0.5f * N.y + 0.25f * saturate(N.y));
}

// Porous darkening + water film (wet in [0, 1]). Rough dielectrics count as porous; metals only
// get the film.
void wet_porous(float wet, float metallic, inout float3 albedo, inout float roughness) {
    if (wet <= 0.0f) {
        return;
    }
    float porosity = saturate((roughness - 0.3f) * 2.0f) * (1.0f - saturate(metallic));
    float dark_t = saturate(wet * 1.5f);
    float lum = dot(albedo, float3(0.2126f, 0.7152f, 0.0722f));
    albedo = max(lerp(float3(lum, lum, lum), albedo, 1.0f + 0.35f * dark_t * porosity), float3(0.0f, 0.0f, 0.0f));
    albedo *= lerp(1.0f, lerp(0.85f, 0.42f, porosity), dark_t);
    roughness = lerp(roughness, min(roughness, 0.12f), wet * wet);
}

// Puddle weight from a fill signal (higher = lower ground / more water) and the coverage level
// (coverage 0 = no water, 1 = every flat fill >= 0 under water).
float wet_puddle_weight(float fill, float coverage) {
    float level = lerp(1.0f, -0.06f, saturate(coverage));
    return smoothstep(level, level + 0.06f, fill);
}

// Rain ripples: slope (d/dx, d/dz) of the water height at world xz. Rings expand from a random
// point per cell and fade with age; `footprint` = world meters per pixel (fades sub-pixel rings).
float2 rain_ripple_slope(float2 xz, float4 wet_a, float4 wet_b, float4 wet_c, float footprint) {
    float rain = saturate(wet_a.w);
    float inv_cell = wet_b.x;
    if (rain <= 0.0f || inv_cell <= 0.0f) {
        return float2(0.0f, 0.0f);
    }
    // A ring band is ~1/12 cell wide; fade once it nears two pixels.
    float fade = 1.0f - smoothstep(0.02f, 0.06f, footprint * inv_cell);
    if (fade <= 0.0f) {
        return float2(0.0f, 0.0f);
    }
    float2 slope = float2(0.0f, 0.0f);
    [unroll]
    for (uint layer = 0u; layer < 3u; ++layer) {
        float2 p = xz * inv_cell + float2(0.37f, 0.71f) * float(layer) * 3.1f;
        int2 cell = int2(floor(p));
        float2 f = p - floor(p);
        uint seed = 101u + layer * 7u;
        // Drop density: a cell rains with probability ~rain.
        if (wet_hash(cell, seed + 3u) > rain) {
            continue;
        }
        float2 c = 0.3f + 0.4f * float2(wet_hash(cell, seed), wet_hash(cell, seed + 1u));
        float age = frac(wet_b.w * 0.9f + wet_hash(cell, seed + 2u));
        float2 d = f - c;
        float r = length(d);
        float x = (r - age * 0.3f) * 14.0f; // ring radius grows to 0.3 cell, band ~1/14 cell
        // d/dr of sin(2 pi x) * exp(-x^2) (one wavelength packet), attenuated with age.
        float env = exp(-x * x);
        float dh = (6.2831853f * cos(6.2831853f * x) - 2.0f * x * sin(6.2831853f * x)) * env;
        float amp = (1.0f - age) * (1.0f - age);
        slope += (d / max(r, 1e-4f)) * dh * amp;
    }
    return slope * (wet_c.w * fade);
}

// Rain wetness over a shaded G-Buffer sample. `fill` = puddle fill signal in [0, 1] (< 0: no puddles
// on this surface), geo_N = geometric normal (exposure, puddle flatness), footprint = meters / pixel.
void apply_surface_wetness(float3 world_pos, float3 geo_N, float fill, float footprint, float4 wet_a, float4 wet_b,
                           float4 wet_c, inout float3 albedo, inout float3 N, inout float roughness,
                           inout float metallic) {
    if (!wet_enabled(wet_c)) {
        return;
    }
    float flat = smoothstep(wet_b.z - 0.04f, wet_b.z, geo_N.y);
    float p = fill >= 0.0f ? wet_puddle_weight(fill, wet_a.y) * flat : 0.0f;
    // Damp rim around puddles: the ground there is soaked even where it is not under water.
    float rim = fill >= 0.0f ? wet_puddle_weight(fill + 0.1f, wet_a.y) * flat : 0.0f;
    float wet = saturate(max(saturate(wet_a.x) * wet_exposure(geo_N), rim));
    wet_porous(wet, metallic, albedo, roughness);
    if (p <= 0.0f) {
        return;
    }
    float2 slope = rain_ripple_slope(world_pos.xz, wet_a, wet_b, wet_c, footprint);
    float3 water_n = normalize(float3(-slope.x, 1.0f, -slope.y));
    N = normalize(lerp(N, water_n, p));
    albedo *= lerp(1.0f, 0.75f, p); // light absorbed on the way through the water layer
    roughness = lerp(roughness, wet_b.y, p);
    metallic = lerp(metallic, 0.0f, p);
}
