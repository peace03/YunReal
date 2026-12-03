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
