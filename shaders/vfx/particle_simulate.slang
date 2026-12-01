#include "particle_common.slang"

[[vk::binding(0, 0)]]
cbuffer SimConstants {
    float dt;
    uint max_particles;
    uint pad0;
    uint pad1;
};

[[vk::binding(1, 0)]]
RWByteAddressBuffer g_particles;

// Compacted list of alive particle indices.
[[vk::binding(2, 0)]]
RWByteAddressBuffer g_alive;

// DrawIndexedIndirect args: index_count (atomic, +6 per alive particle), instance_count = 1, first_index, vertex_offset, first_instance.
[[vk::binding(3, 0)]]
RWByteAddressBuffer g_indirect;

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_main(uint3 tid : SV_DispatchThreadID) {
    uint id = tid.x;
    if (id >= max_particles) {
        return;
    }
    Particle p = load_particle_rw(g_particles, id);
    if (p.life <= 0.0f) {
        return;
    }
    p.life -= dt;
    if (p.life <= 0.0f) {
        p.life = 0.0f;
        store_particle(g_particles, id, p);
        return;
    }
    p.velocity += p.gravity * dt;
    p.position += p.velocity * dt;
    store_particle(g_particles, id, p);

    uint old_index_count;
    g_indirect.InterlockedAdd(0, 6, old_index_count);
    g_alive.Store((old_index_count / 6u) * 4, id);
}
