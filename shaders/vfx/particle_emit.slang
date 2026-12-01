#include "particle_common.slang"

[[vk::binding(0, 0)]]
cbuffer EmitConstants {
    uint spawn_total;
    uint cursor;
    uint max_particles;
    uint emitter_count;
    uint seed_lo;
    uint seed_hi;
    uint frame_index;
    uint pad0;
};

// Emitter = 80 bytes: pos.xyz+lifetime, color, gravity.xyz+speed, size, uint4 (first, count)
[[vk::binding(1, 0)]]
ByteAddressBuffer g_emitters;

[[vk::binding(2, 0)]]
RWByteAddressBuffer g_particles;

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_main(uint3 tid : SV_DispatchThreadID) {
    uint id = tid.x;
    if (id >= spawn_total) {
        return;
    }

    // Find the emitter that owns this spawn index.
    uint e = 0;
    for (uint i = 0; i < emitter_count; ++i) {
        uint2 range = g_emitters.Load2(i * 80 + 64);
        if (id >= range.x && id < range.x + range.y) {
            e = i;
            break;
        }
    }
    uint eb = e * 80;
    float4 pos_life = asfloat(g_emitters.Load4(eb));
    float4 color = asfloat(g_emitters.Load4(eb + 16));
    float4 grav_speed = asfloat(g_emitters.Load4(eb + 32));
    float4 size = asfloat(g_emitters.Load4(eb + 48));

    // Deterministic per-particle stream: seed + frame + spawn index.
    uint h = pcg_hash(seed_lo ^ pcg_hash(frame_index * 0x9E3779B9u + id) ^ pcg_hash(seed_hi + 0x85EBCA6Bu));
    float u0 = rand01(h);
    h = pcg_hash(h);
    float u1 = rand01(h);
    h = pcg_hash(h);
    float u2 = rand01(h);

    // Uniform direction on the unit sphere.
    float z = u0 * 2.0f - 1.0f;
    float phi = u1 * 6.28318530718f;
    float r = sqrt(max(1.0f - z * z, 0.0f));
    float3 dir = float3(r * cos(phi), r * sin(phi), z);

    Particle p;
    p.position = pos_life.xyz;
    p.life = pos_life.w;
    p.velocity = dir * grav_speed.w * (0.5f + 0.5f * u2);
    p.max_life = pos_life.w;
    p.color = color;
    p.size = size.x;
    p.gravity = grav_speed.xyz;
    store_particle(g_particles, (cursor + id) % max_particles, p);
}
