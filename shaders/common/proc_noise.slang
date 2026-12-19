#pragma once

// Item 176 procedural noise shared by the surface finish (pbr/surface_detail.slang) and the
// procedural decals (pbr/decal.slang). World-space, texture-free, deterministic.

uint pn_hash(uint3 p, uint seed) {
    uint h = p.x * 0x8da6b343u ^ p.y * 0xd8163841u ^ p.z * 0xcb1ab31fu ^ seed * 0x9e3779b9u;
    h ^= h >> 16u;
    h *= 0x7feb352du;
    h ^= h >> 15u;
    h *= 0x846ca68bu;
    h ^= h >> 16u;
    return h;
}

float pn_hash01(int3 p, uint seed) {
    return float(pn_hash(uint3(p), seed)) * (1.0f / 4294967296.0f);
}

// Value noise in [0, 1] with its gradient (quintic fade): xyz = d/dp, w = value.
float4 pn_value3_grad(float3 p, uint seed) {
    float3 c = floor(p);
    float3 f = p - c;
    float3 u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f);
    float3 du = 30.0f * f * f * (f * (f - 2.0f) + 1.0f);
    int3 i = int3(c);
    float a = pn_hash01(i, seed);
    float b = pn_hash01(i + int3(1, 0, 0), seed);
    float cc = pn_hash01(i + int3(0, 1, 0), seed);
    float d = pn_hash01(i + int3(1, 1, 0), seed);
    float e = pn_hash01(i + int3(0, 0, 1), seed);
    float g = pn_hash01(i + int3(1, 0, 1), seed);
    float h = pn_hash01(i + int3(0, 1, 1), seed);
    float k = pn_hash01(i + int3(1, 1, 1), seed);
    float k1 = b - a;
    float k2 = cc - a;
    float k3 = e - a;
    float k4 = a - b - cc + d;
    float k5 = a - cc - e + h;
    float k6 = a - b - e + g;
    float k7 = -a + b + cc - d + e - g - h + k;
    float v = a + k1 * u.x + k2 * u.y + k3 * u.z + k4 * u.x * u.y + k5 * u.y * u.z + k6 * u.z * u.x +
              k7 * u.x * u.y * u.z;
    float3 grad = du * float3(k1 + k4 * u.y + k6 * u.z + k7 * u.y * u.z,
                              k2 + k5 * u.z + k4 * u.x + k7 * u.z * u.x,
                              k3 + k6 * u.x + k5 * u.y + k7 * u.x * u.y);
    return float4(grad, v);
}

float pn_value3(float3 p, uint seed) {
    return pn_value3_grad(p, seed).w;
}

// Two-octave value noise in [0, 1].
float pn_fbm2(float3 p, uint seed) {
    return pn_value3(p, seed) * 0.65f + pn_value3(p * 2.13f + 17.3f, seed + 1u) * 0.35f;
}

float pn_value2(float2 p, uint seed) {
    float2 c = floor(p);
    float2 f = p - c;
    float2 u = f * f * (3.0f - 2.0f * f);
    int3 i = int3(int2(c), 0);
    float a = pn_hash01(i, seed);
    float b = pn_hash01(i + int3(1, 0, 0), seed);
    float cc = pn_hash01(i + int3(0, 1, 0), seed);
    float d = pn_hash01(i + int3(1, 1, 0), seed);
    return lerp(lerp(a, b, u.x), lerp(cc, d, u.x), u.y);
}

// Distance to the nearest Voronoi cell border (F2 - F1 style, in cell units) of a jittered 2D grid,
// x = border distance, y = id hash of the nearest cell in [0, 1).
float2 pn_voronoi_edge(float2 p, uint seed) {
    float2 c = floor(p);
    float2 f = p - c;
    float2 nearest = float2(0.0f, 0.0f);
    float2 nearest_cell = float2(0.0f, 0.0f);
    float d1 = 1e9f;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            int3 cell = int3(int2(c) + int2(x, y), 0);
            float2 o = float2(pn_hash01(cell, seed), pn_hash01(cell, seed + 7u)) * 0.8f + 0.1f;
            float2 r = float2(float(x), float(y)) + o - f;
            float d = dot(r, r);
            if (d < d1) {
                d1 = d;
                nearest = r;
                nearest_cell = float2(float(x), float(y));
            }
        }
    }
    float edge = 1e9f;
    for (int y2 = -1; y2 <= 1; ++y2) {
        for (int x2 = -1; x2 <= 1; ++x2) {
            float2 g = float2(float(x2), float(y2));
            if (all(g == nearest_cell)) {
                continue;
            }
            int3 cell = int3(int2(c) + int2(x2, y2), 0);
            float2 o = float2(pn_hash01(cell, seed), pn_hash01(cell, seed + 7u)) * 0.8f + 0.1f;
            float2 r = g + o - f;
            float2 mid = 0.5f * (nearest + r);
            float2 dir = r - nearest;
            float len = length(dir);
            if (len > 1e-5f) {
                edge = min(edge, dot(mid, dir / len));
            }
        }
    }
    return float2(edge, pn_hash01(int3(int2(c + nearest_cell), 0), seed + 13u));
}
