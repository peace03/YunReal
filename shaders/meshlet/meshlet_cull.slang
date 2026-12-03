#include "meshlet_common.slang"
#include "../common/depth.slang"
#include "../common/hiz_occlusion.slang"

[[vk::binding(0, 0)]] ConstantBuffer<FrameConstants> g_frame;
[[vk::binding(1, 0)]] StructuredBuffer<GpuMeshlet> g_meshlets;
[[vk::binding(2, 0)]] StructuredBuffer<GpuInstance> g_instances;
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> g_out_list;
[[vk::binding(4, 0)]] RWStructuredBuffer<uint> g_counters;
[[vk::binding(5, 0)]] StructuredBuffer<uint> g_in_list;
[[vk::binding(6, 0)]] Texture2D<float> g_hiz;
[[vk::binding(7, 0)]] RWStructuredBuffer<uint> g_args;
[[vk::image_format("r32f")]]
[[vk::binding(8, 0)]] RWTexture2D<float> g_stats;

// Indirect argument layout (u32 index): mesh args A @0, mesh args B @4, indexed draw A @8, B @16.
[shader("compute")][numthreads(1, 1, 1)]
void cs_reset() {
    g_counters[0] = 0u;
    g_counters[1] = 0u;
}

float3 column_of(float4x4 m, uint c) {
    return float3(m[0][c], m[1][c], m[2][c]);
}

bool frustum_visible(float3 center, float radius) {
    [unroll]
    for (uint i = 0; i < 6; ++i) {
        float4 p = g_frame.frustum_planes[i];
        if (dot(p.xyz, center) + p.w < -radius) {
            return false;
        }
    }
    return true;
}

bool cone_backfacing(GpuMeshlet m, float4x4 model) {
    float cutoff = m.cone_axis_cutoff.w;
    if (cutoff > 1.0f) {
        return false;
    }
    float3 axis = mul((float3x3)model, m.cone_axis_cutoff.xyz);
    float3 apex = mul(model, float4(m.cone_apex.xyz, 1.0f)).xyz;
    float3 to_apex = apex - g_frame.camera_pos.xyz;
    float alen = length(axis);
    float dlen = length(to_apex);
    if (alen < 1e-6f || dlen < 1e-6f) {
        return false;
    }
    return dot(to_apex / dlen, axis / alen) >= cutoff;
}

bool hiz_occluded(float3 center, float radius) {
    return hiz_sphere_occluded(g_hiz, g_frame.view_proj, center, radius, g_frame.counts.yz, g_frame.counts.w,
                               g_frame.params.x);
}

bool meshlet_passes_basic(GpuMeshlet m, out float3 center, out float radius) {
    float4x4 model = g_instances[m.instance.x].model;
    center = mul(model, float4(m.sphere.xyz, 1.0f)).xyz;
    float scale = max(length(column_of(model, 0)),
                      max(length(column_of(model, 1)), length(column_of(model, 2))));
    radius = m.sphere.w * scale;
    return frustum_visible(center, radius) && !cone_backfacing(m, model);
}

[shader("compute")][numthreads(64, 1, 1)]
void cs_cull_frustum(uint3 tid : SV_DispatchThreadID) {
    uint i = tid.x;
    if (i >= g_frame.counts.x) {
        return;
    }
    float3 c;
    float r;
    if (meshlet_passes_basic(g_meshlets[i], c, r)) {
        uint slot;
        InterlockedAdd(g_counters[0], 1u, slot);
        g_out_list[slot] = i;
    }
}

[shader("compute")][numthreads(64, 1, 1)]
void cs_cull_occlusion(uint3 tid : SV_DispatchThreadID) {
    uint i = tid.x;
    if (i >= g_counters[0]) {
        return;
    }
    uint meshlet = g_in_list[i];
    float3 c;
    float r;
    if (!meshlet_passes_basic(g_meshlets[meshlet], c, r) || hiz_occluded(c, r)) {
        return;
    }
    uint slot;
    InterlockedAdd(g_counters[1], 1u, slot);
    g_out_list[slot] = meshlet;
}

void write_args(uint counter, uint mesh_base, uint draw_base) {
    uint n = g_counters[counter];
    g_args[mesh_base + 0] = min(n, kMeshletGroupsPerRow);
    g_args[mesh_base + 1] = max((n + kMeshletGroupsPerRow - 1u) / kMeshletGroupsPerRow, 1u);
    g_args[mesh_base + 2] = 1u;
    g_args[draw_base + 0] = 3u * 124u; // fallback: one instance per visible meshlet
    g_args[draw_base + 1] = n;
    g_args[draw_base + 2] = 0u;
    g_args[draw_base + 3] = 0u;
    g_args[draw_base + 4] = 0u;
}

[shader("compute")][numthreads(1, 1, 1)]
void cs_build_args() {
    write_args(0u, 0u, 8u);
    write_args(1u, 4u, 16u);
}

[shader("compute")][numthreads(1, 1, 1)]
void cs_write_stats() {
    g_stats[uint2(0, 0)] = (float)g_counters[0];
    g_stats[uint2(1, 0)] = (float)g_counters[1];
}
