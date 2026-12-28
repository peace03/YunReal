// Interactive water ripples: a small camera-following height grid moved by objects and characters that
// touch the surface, added on top of the Gerstner / FFT waves, and the sunlight it focuses on the bed.
//   cs_step     one fixed time step of the damped 2D wave equation (9-point Laplacian) plus contact forces
//   cs_resolve  height + slope field sampled by water_surface.slang
//   cs_light_x, cs_light_z  bed light of the field sampled by deferred_lighting.slang (1 = flat water)
// The grid only moves by whole cells (state is shifted, never resampled), so ripples stay put in the
// world, and it is damped toward its border so nothing pops in or out there.
//
// Adapted from wobble-fx realistic-water (wave-grid.mjs, wave-light.mjs, waves.js),
// https://github.com/dxu/wobble-fx, MIT License, Copyright (c) 2026 dxu (THIRD_PARTY_LICENSES.md).
// The bed light is the two-pass method of C. Yuksel and J. Keyser, "Fast Real-time Caustics from
// Height Fields", The Visual Computer 25 (2009).
#include "../common/water_common.slang"

static const uint kMaxContacts = 32u;
static const int kLightReach = 3; // cells a surface cell's light may move (7 x 7 gather)

[[vk::binding(0, 0)]]
cbuffer RippleConstants {
    int4 shift_count;  // xy: source texel = texel + shift, z: contacts, w: 1 = the source reads as still water
    float4 grid;       // xy: world XZ of the corner of texel (0, 0), z: cell (m), w: texels per side
    float4 sim;        // x: (c / cell)^2 (1/s^2), y: dt (s), z: velocity keep, w: height keep (per step)
    float4 look;       // x: output scale, y: bed light depth (m)
    float4 sun_ray;    // xyz: direction the sunlight travels (unit)
    float4 rect;       // water body region (water_common.slang)
    float4 disc;
    float4 contacts[2u * kMaxContacts]; // (x, z, kernel radius m, impact m/s), (push xz 1/s^2 m, lift m/s^2, 0)
};

[[vk::binding(1, 0)]] Texture2D<float4> g_in0;
[[vk::binding(2, 0)]] Texture2D<float4> g_in1;
[[vk::image_format("rg32f")]] [[vk::binding(3, 0)]] RWTexture2D<float2> g_state_out; // height (m), velocity (m/s)
[[vk::image_format("rgba16f")]] [[vk::binding(4, 0)]] RWTexture2D<float4> g_out0;
[[vk::image_format("rgba16f")]] [[vk::binding(5, 0)]] RWTexture2D<float4> g_out1;

int side() { return int(grid.w); }

bool in_grid(int2 p) { return all(p >= 0) && all(p < side()); }

float2 texel_world(int2 p) { return grid.xy + (float2(p) + 0.5f) * grid.z; }

bool in_region(float2 xz) {
    if (rect.z > rect.x && rect.w > rect.y && (any(xz < rect.xy) || any(xz > rect.zw))) {
        return false;
    }
    return disc.z <= 0.0f || dot(xz - disc.xy, xz - disc.xy) <= disc.z * disc.z;
}

float2 state_at(int2 p) {
    int2 q = p + shift_count.xy;
    return shift_count.w != 0 || !in_grid(q) ? float2(0.0f, 0.0f) : g_in0.Load(int3(q, 0)).xy;
}

// Neighbor height; a hard water edge (pool or room wall) mirrors it, so ripples bounce off.
float neighbor(int2 p, float self) {
    return in_region(texel_world(p)) ? state_at(p).x : self;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_step(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (!in_grid(p)) {
        return;
    }
    float2 xz = texel_world(p);
    if (!in_region(xz)) {
        g_state_out[p] = float2(0.0f, 0.0f);
        return;
    }
    float2 s = state_at(p);
    float sides = neighbor(p + int2(-1, 0), s.x) + neighbor(p + int2(1, 0), s.x) + neighbor(p + int2(0, -1), s.x) +
                  neighbor(p + int2(0, 1), s.x);
    float corners = neighbor(p + int2(-1, -1), s.x) + neighbor(p + int2(1, -1), s.x) + neighbor(p + int2(-1, 1), s.x) +
                    neighbor(p + int2(1, 1), s.x);
    float accel = sim.x * (4.0f * sides + corners - 20.0f * s.x) / 6.0f;
    float kick = 0.0f;
    for (int i = 0; i < shift_count.z; ++i) {
        float4 a = contacts[2 * i];
        float4 b = contacts[2 * i + 1];
        float2 d = (xz - a.xy) / a.z;
        float r2 = dot(d, d);
        if (r2 < 9.0f) {
            // Both kernels add no net volume: water piles up ahead of the push and drops behind it;
            // a sinking body opens a hollow with a rim, a rising one the opposite.
            float g = exp(-r2);
            accel += dot(b.xy, d) * g + b.z * (1.0f - r2) * g;
            kick += a.w * (1.0f - r2) * g;
        }
    }
    float2 edge = min(float2(p) + 0.5f, grid.w - 0.5f - float2(p));
    float calm = smoothstep(0.0f, 0.12f * grid.w, min(edge.x, edge.y));
    // A soft rim (edge_softness_m: a shore) swallows ripples.
    float absorb = calm * water_region_weight(xz, rect, disc);
    float v = (s.y + kick + accel * sim.y) * sim.z * lerp(0.90f, 1.0f, absorb);
    g_state_out[p] = float2((s.x + v * sim.y) * sim.w * lerp(0.98f, 1.0f, absorb), v);
}

// High crests are softened for display only, the solver state stays linear.
float shown_height(int2 p, float self) {
    if (!in_grid(p) || !in_region(texel_world(p))) {
        return self;
    }
    float h = g_in0.Load(int3(p, 0)).x;
    return h / (1.0f + 2.8f * abs(h));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_resolve(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (!in_grid(p)) {
        return;
    }
    float h = shown_height(p, 0.0f);
    float2 slope = float2(shown_height(p + int2(1, 0), h) - shown_height(p - int2(1, 0), h),
                          shown_height(p + int2(0, 1), h) - shown_height(p - int2(0, 1), h)) / (2.0f * grid.z);
    float2 edge = min(float2(p) + 0.5f, grid.w - 0.5f - float2(p));
    float scale = look.x * smoothstep(0.0f, 0.10f * grid.w, min(edge.x, edge.y) - 1.0f);
    g_out0[p] = float4(h, slope, 0.0f) * scale;
}

// Cells the light of surface cell `p` moves sideways on its way down, compared with flat water. It is
// clamped to the gather reach, so no light is lost.
float2 light_shift(int2 p, float2 flat_slant) {
    if (!in_grid(p)) {
        return float2(0.0f, 0.0f);
    }
    float4 f = g_in0.Load(int3(p, 0));
    float3 ray = refract(sun_ray.xyz, normalize(float3(-f.y, 1.0f, -f.z)), 1.0f / 1.333f);
    float2 moved = (ray.xz / max(-ray.y, 0.1f) - flat_slant) * max(look.y + f.x, 0.0f) / grid.z;
    return clamp(moved, -float(kLightReach) + 0.01f, float(kLightReach) - 0.01f);
}

// Every bed cell sums the light squares of the 7 x 7 surface cells above it: first along x, keeping one
// sum per row the light can land on (z offsets -3..0 in out0, 1..3 in out1), then along z.
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_light_x(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (!in_grid(p)) {
        return;
    }
    float3 flat_ray = refract(sun_ray.xyz, float3(0.0f, 1.0f, 0.0f), 1.0f / 1.333f);
    float2 flat_slant = flat_ray.xz / max(-flat_ray.y, 0.1f);
    float4 behind = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float4 ahead = float4(0.0f, 0.0f, 0.0f, 0.0f);
    [unroll]
    for (int i = -kLightReach; i <= kLightReach; ++i) {
        float2 moved = light_shift(p + int2(i, 0), flat_slant);
        float overlap = max(0.0f, 1.0f - abs(float(i) + moved.x));
        behind += overlap * max(float4(0.0f, 0.0f, 0.0f, 0.0f), 1.0f - abs(float4(-3.0f, -2.0f, -1.0f, 0.0f) - moved.y));
        ahead.xyz += overlap * max(float3(0.0f, 0.0f, 0.0f), 1.0f - abs(float3(1.0f, 2.0f, 3.0f) - moved.y));
    }
    g_out0[p] = behind;
    g_out1[p] = ahead;
}

float4 light_row(Texture2D<float4> sums, int2 p, float4 still) {
    return in_grid(p) ? sums.Load(int3(p, 0)) : still;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_light_z(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (!in_grid(p)) {
        return;
    }
    float4 flat_behind = float4(0.0f, 0.0f, 0.0f, 1.0f); // rows past the border: flat water
    float4 none = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float light = light_row(g_in0, p + int2(0, 3), flat_behind).x + light_row(g_in0, p + int2(0, 2), flat_behind).y +
                  light_row(g_in0, p + int2(0, 1), flat_behind).z + light_row(g_in0, p, flat_behind).w +
                  light_row(g_in1, p - int2(0, 1), none).x + light_row(g_in1, p - int2(0, 2), none).y +
                  light_row(g_in1, p - int2(0, 3), none).z;
    g_out0[p] = float4(light, 0.0f, 0.0f, 0.0f);
}
