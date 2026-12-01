#include "meshlet_common.slang"

// Compile with YR_DEPTH_ONLY for the depth prepass variants (no meshlet id varying).

[[vk::binding(0, 0)]] ConstantBuffer<FrameConstants> g_frame;
[[vk::binding(1, 0)]] StructuredBuffer<GpuMeshlet> g_meshlets;
[[vk::binding(2, 0)]] StructuredBuffer<GpuInstance> g_instances;
[[vk::binding(3, 0)]] StructuredBuffer<float4> g_vertices;
[[vk::binding(4, 0)]] StructuredBuffer<uint> g_meshlet_vertices;
[[vk::binding(5, 0)]] StructuredBuffer<uint> g_meshlet_triangles; // one packed triangle (3 x 8 bit) per u32
[[vk::binding(6, 0)]] StructuredBuffer<uint> g_visible;
[[vk::binding(7, 0)]] StructuredBuffer<uint> g_counters;

struct VsOut {
    float4 pos : SV_Position;
#ifndef YR_DEPTH_ONLY
    nointerpolation uint meshlet : TEXCOORD0;
#endif
};

float4 project_vertex(GpuMeshlet m, uint local_vertex) {
    uint v = g_meshlet_vertices[m.ranges.x + local_vertex];
    float3 p = g_vertices[v].xyz;
    float4 world = mul(g_instances[m.instance.x].model, float4(p, 1.0f));
    return mul(g_frame.view_proj, world);
}

[shader("mesh")][numthreads(64, 1, 1)][outputtopology("triangle")]
void ms_main(uint gtid : SV_GroupIndex, uint3 gid : SV_GroupID,
             out vertices VsOut verts[64], out indices uint3 tris[124]) {
    uint vis = gid.y * kMeshletGroupsPerRow + gid.x;
    if (vis >= g_counters[g_frame.raster.z]) {
        SetMeshOutputCounts(0, 0);
        return;
    }
    uint mi = g_visible[vis];
    GpuMeshlet m = g_meshlets[mi];
    SetMeshOutputCounts(m.ranges.z, m.ranges.w);
    if (gtid < m.ranges.z) {
        verts[gtid].pos = project_vertex(m, gtid);
#ifndef YR_DEPTH_ONLY
        verts[gtid].meshlet = mi;
#endif
    }
    for (uint t = gtid; t < m.ranges.w; t += 64) {
        uint packed = g_meshlet_triangles[m.ranges.y + t];
        tris[t] = uint3(packed & 255u, (packed >> 8) & 255u, (packed >> 16) & 255u);
    }
}

// Fallback path: indexed indirect draw with identity indices, one instance per visible meshlet.
[shader("vertex")]
VsOut vs_main(uint vid : SV_VulkanVertexID, uint iid : SV_VulkanInstanceID) {
    VsOut o;
    uint mi = g_visible[iid];
    GpuMeshlet m = g_meshlets[mi];
    uint tri = vid / 3u;
#ifndef YR_DEPTH_ONLY
    o.meshlet = mi;
#endif
    if (tri >= m.ranges.w) {
        o.pos = float4(0.0f, 0.0f, 2.0f, 1.0f); // degenerate triangle
        return o;
    }
    uint packed = g_meshlet_triangles[m.ranges.y + tri];
    uint local = (packed >> (8u * (vid % 3u))) & 255u;
    o.pos = project_vertex(m, local);
    return o;
}

[shader("fragment")]
void fs_depth_only(VsOut input) {}

float3 meshlet_color(uint id) {
    uint h = id * 747796405u + 2891336453u;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    h = (h >> 22u) ^ h;
    return 0.2f + 0.8f * float3(float(h & 255u), float((h >> 8u) & 255u), float((h >> 16u) & 255u)) / 255.0f;
}

struct FsOut {
    float4 id : SV_Target0;
    float4 overdraw : SV_Target1;
};

// Both targets use alpha blending (src.a, 1 - src.a):
//  - id has alpha 1, so the last passing fragment simply overwrites it;
//  - overdraw accumulates a = 1 - 0.75^n for n shaded fragments per pixel (monotone heat value).
[shader("fragment")]
FsOut fs_color(VsOut input) {
    FsOut o;
#ifndef YR_DEPTH_ONLY
    o.id = float4(meshlet_color(input.meshlet), 1.0f);
#else
    o.id = float4(0.0f, 0.0f, 0.0f, 1.0f);
#endif
    o.overdraw = float4(1.0f, 1.0f, 1.0f, 0.25f);
    return o;
}
