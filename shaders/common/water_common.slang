#pragma once

// ECR-G05/G06 shared ocean math (CPU mirror: engine/render/pbr/src/water_waves.cpp).
// Gerstner waves, the shore swell phase shared by shoreline foam and wet sand, and the terrain
// wetness mask. Pure functions: callers own their constant buffers.

static const float kWaterTwoPi = 6.28318530718f;

struct WaveSample {
    float3 displacement; // added to (x, sea_level, z)
    float3 normal;
    float jacobian;      // < 0: the surface folds over
    float slope_div;     // d2h/dx2 + d2h/dz2 (caustic focus)
};

// waves[2i] = (dir.x, dir.z, k, amplitude), waves[2i + 1] = (omega, phase, steepness Q, 0).
// Waves shorter than 4 x fade_cell fade out (0 = no fade).
WaveSample gerstner_sample(float4 waves[16], float2 xz, float t, float fade_cell) {
    float3 d = float3(0.0f, 0.0f, 0.0f);
    float dxdx = 1.0f, dzdz = 1.0f, dxdz = 0.0f, dydx = 0.0f, dydz = 0.0f, lap = 0.0f;
    [unroll]
    for (uint i = 0; i < 8; ++i) {
        float4 a0 = waves[2 * i];
        float4 a1 = waves[2 * i + 1];
        float fade = fade_cell > 0.0f ? saturate(kWaterTwoPi / max(a0.z, 1e-6f) / (4.0f * fade_cell) - 1.0f) : 1.0f;
        float a = a0.w * fade;
        if (a > 0.0f) {
            float theta = a0.z * dot(a0.xy, xz) - a1.x * t + a1.y;
            float s = sin(theta);
            float c = cos(theta);
            float qa = a1.z * a;
            d += float3(qa * a0.x * c, a * s, qa * a0.y * c);
            float qak = qa * a0.z * s;
            dxdx -= qak * a0.x * a0.x;
            dzdz -= qak * a0.y * a0.y;
            dxdz -= qak * a0.x * a0.y;
            dydx += a * a0.z * a0.x * c;
            dydz += a * a0.z * a0.y * c;
            lap -= a * a0.z * a0.z * s;
        }
    }
    WaveSample ws;
    ws.displacement = d;
    ws.normal = normalize(cross(float3(dxdz, dydz, dzdz), float3(dxdx, dydx, dxdz)));
    ws.jacobian = dxdx * dzdz - dxdz * dxdz;
    ws.slope_div = lap;
    return ws;
}

// Shore swell phase in [0, 1): `k_vec` wave vector, `omega_t` = fmod(omega * t, 2 pi) from the CPU.
float shore_phase(float2 xz, float2 k_vec, float omega_t) {
    return frac((dot(k_vec, xz) - omega_t) / kWaterTwoPi);
}

// Run-up profile: fast rise over the first 30% of the period, slow retreat.
float shore_runup(float phase) {
    return phase < 0.3f ? smoothstep(0.0f, 0.3f, phase) : 1.0f - smoothstep(0.3f, 1.0f, phase);
}

// wet0 = (sea level, wet band, run-up, darken), wet1 = (shore wave vector xz, omega * t, roughness
// drop). All zero (no water) leaves albedo and roughness untouched, bit for bit.
void apply_shore_wetness(float3 world_pos, float3 N, inout float3 albedo, inout float roughness, float4 wet0,
                         float4 wet1) {
    // No water, or terrain above the highest run-up: nothing to do.
    if ((wet0.w <= 0.0f && wet1.w <= 0.0f) || world_pos.y > wet0.x + wet0.y + wet0.z + 1e-3f) {
        return;
    }
    float top = wet0.x + wet0.y + wet0.z * shore_runup(shore_phase(world_pos.xz, wet1.xy, wet1.z)) + 1e-3f;
    float w = 1.0f - smoothstep(wet0.x, top, world_pos.y);
    // Steep faces above the waterline shed water faster.
    w *= world_pos.y < wet0.x ? 1.0f : lerp(0.35f, 1.0f, saturate(N.y));
    albedo *= lerp(1.0f, 1.0f - wet0.w, w);
    roughness = lerp(roughness, 0.06f, w * wet1.w);
}

// ECR-G06 underwater caustics. Two Voronoi edge networks scrolled along the wind (rotated domain,
// whole cells per 240 s wave clock so the pattern wraps seamlessly), sharpened into bright lines.
float2 water_hash2(float2 p) {
    float3 q = frac(float3(p.x, p.y, p.x) * float3(0.1031f, 0.1030f, 0.0973f));
    q += dot(q, q.yzx + 33.33f);
    return frac((q.xx + q.yz) * q.zy);
}

// F2 - F1: distance to the nearest cell edge (0 on an edge).
float water_cell_edge(float2 p) {
    float2 i = floor(p);
    float2 f = p - i;
    float f1 = 8.0f;
    float f2 = 8.0f;
    [unroll]
    for (int y = -1; y <= 1; ++y) {
        [unroll]
        for (int x = -1; x <= 1; ++x) {
            float2 g = float2(float(x), float(y));
            float d = length(g + water_hash2(i + g) - f);
            f2 = d < f1 ? f1 : min(f2, d);
            f1 = min(f1, d);
        }
    }
    return f2 - f1;
}

// Cell pattern in [0, 1] at surface point `xz`: `wind` unit XZ, `inv_scale` cells per meter.
float caustic_pattern(float2 xz, float t, float2 wind, float inv_scale) {
    float2 p = float2(dot(xz, wind), dot(xz, float2(-wind.y, wind.x))) * inv_scale;
    float a = water_cell_edge(p + float2(0.1f * t, 0.0f));                     // 24 cells / 240 s
    float b = water_cell_edge(p * 1.37f + float2(17.3f, -0.075f * t + 5.1f)); // 18 cells / 240 s
    float e = saturate(1.0f - 2.5f * min(a, b));
    return e * e * e * e;
}

// Light focusing under a curved surface: the refracted sun rays spread by 1 + d (1 - 1/n) lap(h)
// at depth d (n = 1.333). Linearized, so it averages to 1 over the surface (energy conserving).
float caustic_focus(float slope_div, float depth) {
    return clamp(1.0f - 0.25f * depth * slope_div, 0.0f, 4.0f);
}

// Water body region (rect: world XZ min xy / max zw, unbounded unless max > min on both axes;
// disc: center xy, radius z (0 = none), edge softness w in meters). 1 inside, fading to 0 over the
// last `softness` meters before the edge (rect and disc intersect).
float water_region_weight(float2 xz, float4 rect, float4 disc) {
    float d = 1e30f;
    if (rect.z > rect.x && rect.w > rect.y) {
        d = min(min(xz.x - rect.x, rect.z - xz.x), min(xz.y - rect.y, rect.w - xz.y));
    }
    if (disc.z > 0.0f) {
        d = min(d, disc.z - length(xz - disc.xy));
    }
    return d >= 1e29f ? 1.0f : saturate(d / max(disc.w, 1e-4f));
}

// Clamps a world XZ point into the region: the clipmap grid then maps exactly onto it.
float2 water_region_clamp(float2 xz, float4 rect, float4 disc) {
    if (rect.z > rect.x && rect.w > rect.y) {
        xz = clamp(xz, rect.xy, rect.zw);
    }
    if (disc.z > 0.0f) {
        float2 d = xz - disc.xy;
        float len = length(d);
        if (len > disc.z) xz = disc.xy + d * (disc.z / len);
    }
    return xz;
}
