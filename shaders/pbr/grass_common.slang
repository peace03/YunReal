// Stage 2.5 GPU grass: constants shared by the placement compute, the interaction RT update and the
// blade G-Buffer pass (CPU layout: engine/render/pbr/src/grass_internal.hpp), plus the hashes,
// noises and blade curve (CPU mirror: engine/render/pbr/src/grass_math.cpp).
#pragma once
#ifndef FOLIAGE_NO_RASTER_BINDINGS
#define FOLIAGE_NO_RASTER_BINDINGS // grass owns set 0; only FoliageWind is shared
#endif
#include "foliage_common.slang"

struct GrassBlade {
    float3 root;       // world-space root on the terrain
    float height;      // m (distance fade applied)
    float width;       // m at the root (distance widening applied)
    uint yaw_lean;     // lo16: yaw (0..2pi), bits 16-23: lean (0..1), 24-31: phase
    uint ground;       // rgb: sqrt(linear terrain albedo), a: distance ground mix
    uint normal_tint;  // lo16: terrain normal xz (snorm8 x2), bits 16-23: value, 24-31: hue
};

struct GrassConstants {
    float4x4 view_proj;       // jittered camera
    float4x4 prev_view_proj;
    float4 planes[6];         // camera frustum (world space, inward)
    float4 jitter_inv_res;    // xy: TAA jitter (pixels), zw: 1 / resolution
    float4 camera_pos;        // xyz: camera, w: frame index
    int4 grid;                // xy: first placement cell, z: cells per side, w: unused
    float4 grid_params;       // x: spacing (m), y: radius, z: fade, w: LOD distance
    float4 blade0;            // x: min height, y: max height, z: root width, w: bend
    float4 blade1;            // x: far keep, y: ground blend, z: root AO, w: roughness
    float4 base_color;        // rgb, w: colour variation
    float4 tip_color;         // rgb, w: translucency
    float4 clump;             // x: clump size, y: clump strength, z: patch size, w: patch coverage
    float4 rules;             // x: min normal y, y: min altitude, z: max altitude, w: wind response
    float4 layer_density[2];  // per splat layer 0-7
    uint4 info;               // x: seed, y: layer count, z: splat map count, w: flags (1 macro)
    uint4 caps;               // x: near list capacity, y: far list capacity (after the near list), z: prev RT valid
    float4 terrain_origin;    // xyz: world position of sample (0, 0), w: sample spacing
    float4 terrain_extent;    // xy: local extent (m), zw: samples (x, z)
    float4 terrain_misc;      // x: macro tint strength
    FoliageWind wind;
    FoliageWind prev_wind;
    float4 interact;          // x: dt, y: recover time, z: strength, w: interactor count
    int4 rt_window;           // xy: current window first cell, zw: previous window first cell
    float4 interactors[8];    // xyz: position, w: radius
    // Phase H-b biome look (defaults reproduce the earlier shading bit for bit)
    float4 shape;             // x: tip taper, y: rest lean, z: clump tightness, w: macro patch size
    float4 root_color;        // rgb, w: terrain albedo share at the root
    float4 macro_color;       // rgb, w: strength
    float4 backlight;         // rgb: transmitted colour, w: strength
    float4 to_sun;            // xyz
};

static const uint kGrassRtRes = 256u;
static const float kGrassRtTexel = 0.125f;
static const float kGrassTwoPi = 6.28318530718f;

uint grass_pcg(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float grass_cell_random(int2 c, uint seed, uint salt) {
    uint h = grass_pcg(uint(c.x) + grass_pcg(uint(c.y) + grass_pcg(seed + salt * 0x9E3779B9u)));
    return float(h >> 8u) * (1.0f / 16777216.0f);
}

float grass_lattice(int2 p, uint seed) {
    return float(grass_pcg(uint(p.x) + grass_pcg(uint(p.y) + seed)) >> 8u) * (1.0f / 16777216.0f);
}

float grass_value_noise(float2 x, uint seed) {
    float2 i = floor(x);
    float2 f = x - i;
    float2 u = f * f * (3.0f - 2.0f * f);
    int2 c = int2(i);
    float a = grass_lattice(c, seed);
    float b = grass_lattice(c + int2(1, 0), seed);
    float d = grass_lattice(c + int2(0, 1), seed);
    float e = grass_lattice(c + int2(1, 1), seed);
    return lerp(lerp(a, b, u.x), lerp(d, e, u.x), u.y);
}

float grass_smoothstep(float a, float b, float x) {
    if (b > a) {
        float t = saturate((x - a) / (b - a));
        return t * t * (3.0f - 2.0f * t);
    }
    return x >= b ? 1.0f : 0.0f;
}

// Cubic Bezier control points of a blade (mirror: grass::blade_curve).
void grass_blade_curve(float3 root, float h, float2 facing, float lean, float bend, float2 push,
                       out float3 p0, out float3 p1, out float3 p2, out float3 p3) {
    float3 up = float3(0.0f, 1.0f, 0.0f);
    float2 tilt = facing * lean + push;
    float amount = length(tilt);
    float phi = min(amount, 1.45f);
    float2 dir = amount > 1e-6f ? tilt / amount : float2(0.0f, 0.0f);
    float3 nd = up * cos(phi) + float3(dir.x, 0.0f, dir.y) * sin(phi);
    float b = saturate(bend);
    p0 = root;
    p1 = root + normalize(lerp(nd, up, b)) * (h * 0.36f);
    p2 = root + normalize(lerp(nd, up, 0.5f * b)) * (h * 0.7f);
    p3 = root + nd * h;
    float poly = length(p1 - p0) + length(p2 - p1) + length(p3 - p2);
    float est = 0.5f * (poly + length(p3 - p0));
    float s = est > 1e-6f ? h / est : 1.0f;
    p1 = root + (p1 - root) * s;
    p2 = root + (p2 - root) * s;
    p3 = root + (p3 - root) * s;
}

float3 grass_bezier(float3 p0, float3 p1, float3 p2, float3 p3, float t) {
    float u = 1.0f - t;
    return p0 * (u * u * u) + p1 * (3.0f * u * u * t) + p2 * (3.0f * u * t * t) + p3 * (t * t * t);
}

float3 grass_bezier_tangent(float3 p0, float3 p1, float3 p2, float3 p3, float t) {
    float u = 1.0f - t;
    return (p1 - p0) * (3.0f * u * u) + (p2 - p1) * (6.0f * u * t) + (p3 - p2) * (3.0f * t * t);
}

// Interaction RT texel of a world cell (toroidal; mirror: grass::interaction_texel).
uint2 grass_rt_texel(int2 cell) {
    int r = int(kGrassRtRes);
    return uint2(((cell % r) + r) % r);
}

uint grass_pack_unorm4(float4 v) {
    uint4 q = uint4(round(saturate(v) * 255.0f));
    return q.x | (q.y << 8u) | (q.z << 16u) | (q.w << 24u);
}

float4 grass_unpack_unorm4(uint p) {
    return float4(float(p & 255u), float((p >> 8u) & 255u), float((p >> 16u) & 255u), float(p >> 24u)) / 255.0f;
}
