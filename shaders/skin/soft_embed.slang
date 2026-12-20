// Item 204 soft tissue embedding: after cs_skin wrote this frame's skinned vertices, every embedded
// vertex adds the barycentric blend of its tetrahedron's node offsets (model space, XPBD solver on
// the CPU). Only positions change; the previous-position buffer already holds last frame's final
// position (cs_skin copied it), so the deformation motion vector includes the soft motion.

struct Constants {
    uint4 counts; // x entry count, y node count
};

struct Embed {
    uint4 nodes;
    float4 weights;
    uint4 vertex; // x vertex index
};

[[vk::binding(0, 0)]] ConstantBuffer<Constants> g_c;
[[vk::binding(1, 0)]] StructuredBuffer<Embed> g_embed;
[[vk::binding(2, 0)]] StructuredBuffer<float4> g_offsets;
[[vk::binding(3, 0)]] RWStructuredBuffer<float> g_vertices; // 12 floats per vertex (asset::Vertex)

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_soft_embed(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_c.counts.x) {
        return;
    }
    const Embed e = g_embed[id.x];
    const uint last = g_c.counts.y - 1u;
    float3 off = float3(0.0f);
    [unroll]
    for (uint k = 0; k < 4; ++k) {
        off += e.weights[k] * g_offsets[min(e.nodes[k], last)].xyz;
    }
    const uint base = e.vertex.x * 12u;
    g_vertices[base] += off.x;
    g_vertices[base + 1u] += off.y;
    g_vertices[base + 2u] += off.z;
}
