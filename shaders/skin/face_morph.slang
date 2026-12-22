// Item 225 facial morph of a GPU-skinned character, dispatched between cs_skin and the soft tissue
// embedding (morph -> skinning -> soft delta). The CPU evaluates the 52 weights and hands over
// skinned (model space) offsets and normals of the face vertices; adding the LBS-rotated delta after
// skinning equals morphing before it. With shading on, the vertex normal is replaced by the morphed
// one, the tangent is re-orthogonalised against it, and the per-vertex shading record of
// gbuffer_face.slang / shadow_face.slang is written (indexed by mesh vertex).

struct Constants {
    uint4 counts; // x face vertex count, y 1 = shading
};

struct FaceVertex {
    uint vertex;
    float lid_u; // along the eye
    float lid_v; // height from the lid margin / eye opening
    float pad;
};

struct FaceFrame {
    float4 offset; // xyz model-space morph offset, w ambient occlusion
    float4 normal; // xyz model-space morphed normal, w roughness increase
    float4 shadow; // xyz shadow caster offset, w lid crease mask
};

[[vk::binding(0, 0)]] ConstantBuffer<Constants> g_c;
[[vk::binding(1, 0)]] StructuredBuffer<FaceVertex> g_face;
[[vk::binding(2, 0)]] StructuredBuffer<FaceFrame> g_frame;
[[vk::binding(3, 0)]] RWStructuredBuffer<float> g_vertices; // 12 floats per vertex (asset::Vertex)
[[vk::binding(4, 0)]] RWStructuredBuffer<float4> g_shade;   // 2 per mesh vertex

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_face_morph(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_c.counts.x) {
        return;
    }
    const FaceVertex fv = g_face[id.x];
    const FaceFrame f = g_frame[id.x];
    const uint base = fv.vertex * 12u;
    g_vertices[base] += f.offset.x;
    g_vertices[base + 1u] += f.offset.y;
    g_vertices[base + 2u] += f.offset.z;
    if (g_c.counts.y == 0u) {
        return;
    }
    const float3 n = f.normal.xyz;
    float3 t = float3(g_vertices[base + 6u], g_vertices[base + 7u], g_vertices[base + 8u]);
    t -= n * dot(n, t);
    const float tl = length(t);
    if (tl > 1e-6f) {
        t /= tl;
    } else { // the normal turned onto the tangent: any perpendicular
        t = normalize(abs(n.y) < 0.9f ? cross(n, float3(0.0f, 1.0f, 0.0f)) : cross(n, float3(1.0f, 0.0f, 0.0f)));
    }
    g_vertices[base + 3u] = n.x;
    g_vertices[base + 4u] = n.y;
    g_vertices[base + 5u] = n.z;
    g_vertices[base + 6u] = t.x;
    g_vertices[base + 7u] = t.y;
    g_vertices[base + 8u] = t.z;
    g_shade[fv.vertex * 2u] = float4(f.offset.w, f.normal.w, f.shadow.w, fv.lid_u);
    g_shade[fv.vertex * 2u + 1u] = float4(f.shadow.xyz, fv.lid_v);
}
