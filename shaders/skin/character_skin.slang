// Item 202 GPU skinning for the main render graph: linear blend skinning of a character's deform
// layer (animation joints + twist joints, at most 4 influences) straight into an asset::Vertex
// vertex buffer (48 B: position 3, normal 3, tangent 4, uv 2) that the G-Buffer, the CSM cascades
// and the ray tracing BLAS read. Before overwriting a vertex the kernel copies its old position to
// the previous-position buffer (deformation motion vector, gbuffer_deform.slang).
// Matrices are column-major (glm layout).

struct Constants {
    uint4 counts; // x vertex count, y joint count, z 1 = no history (prev = current), w unused
};

struct RestVertex {
    float4 position;
    float4 normal;
    float4 tangent; // w: bitangent sign
    uint4 joints;
    float4 weights;
};

[[vk::binding(0, 0)]] ConstantBuffer<Constants> g_c;
[[vk::binding(1, 0)]] StructuredBuffer<RestVertex> g_rest;
[[vk::binding(2, 0)]] StructuredBuffer<float4x4> g_palette;
[[vk::binding(3, 0)]] RWStructuredBuffer<float> g_vertices; // 12 floats per vertex
[[vk::binding(4, 0)]] RWStructuredBuffer<float4> g_prev;

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_skin(uint3 id : SV_DispatchThreadID) {
    const uint v = id.x;
    if (v >= g_c.counts.x) {
        return;
    }
    const RestVertex rv = g_rest[v];
    float4x4 m = float4x4(0.0f);
    [unroll]
    for (uint k = 0; k < 4; ++k) {
        const float w = rv.weights[k];
        if (w != 0.0f) {
            m += g_palette[min(rv.joints[k], g_c.counts.y - 1u)] * w;
        }
    }
    const float3 p = mul(m, float4(rv.position.xyz, 1.0f)).xyz;
    float3 n = mul(m, float4(rv.normal.xyz, 0.0f)).xyz;
    float3 t = mul(m, float4(rv.tangent.xyz, 0.0f)).xyz;
    const float nl = length(n);
    n = nl > 1e-12f ? n / nl : float3(0.0f, 1.0f, 0.0f);
    t = t - n * dot(n, t);
    const float tl = length(t);
    t = tl > 1e-12f ? t / tl : float3(1.0f, 0.0f, 0.0f);

    const uint base = v * 12u;
    const float3 old = float3(g_vertices[base], g_vertices[base + 1u], g_vertices[base + 2u]);
    g_prev[v] = float4(g_c.counts.z != 0u ? p : old, 1.0f);
    g_vertices[base] = p.x;
    g_vertices[base + 1u] = p.y;
    g_vertices[base + 2u] = p.z;
    g_vertices[base + 3u] = n.x;
    g_vertices[base + 4u] = n.y;
    g_vertices[base + 5u] = n.z;
    g_vertices[base + 6u] = t.x;
    g_vertices[base + 7u] = t.y;
    g_vertices[base + 8u] = t.z;
    // base + 9 (tangent w) and the uv (10, 11) never change: uploaded once with the rest mesh.
}
