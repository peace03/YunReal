#include "meshlet_common.slang"
#include "../common/depth.slang"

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

// Conservative Hi-Z test: occluded when the nearest depth of the bounding sphere lies behind
// the farthest depth of every Hi-Z texel in its screen footprint.
bool hiz_occluded(float3 center, float radius) {
    float2 mn = float2(1e9f, 1e9f);
    float2 mx = float2(-1e9f, -1e9f);
    // Nearest corner depth; starts beyond the far end of the active convention.
#ifdef YR_REVERSED_Z
    float near_z = -1e9f;
#else
    float near_z = 1e9f;
#endif
    [unroll]
    for (uint i = 0; i < 8; ++i) {
        float3 o = float3((i & 1u) != 0u ? 1.0f : -1.0f,
                          (i & 2u) != 0u ? 1.0f : -1.0f,
                          (i & 4u) != 0u ? 1.0f : -1.0f);
        float4 clip = mul(g_frame.view_proj, float4(center + o * radius, 1.0f));
        if (clip.w <= 1e-5f) {
            return false; // crosses the near plane
        }
        float3 ndc = clip.xyz / clip.w;
        float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
        mn = min(mn, uv);
        mx = max(mx, uv);
        near_z = depth_closer(ndc.z, near_z) ? ndc.z : near_z;
    }
    mn = saturate(mn);
    mx = saturate(mx);
    float2 size = float2(g_frame.counts.y, g_frame.counts.z);
    float2 extent_px = (mx - mn) * size;
    float ext = max(max(extent_px.x, extent_px.y), 1.0f);
    uint mip = min((uint)ceil(log2(ext)), g_frame.counts.w - 1u);
    int2 dim = int2(max(g_frame.counts.yz >> mip, uint2(1u, 1u)));
    int2 lo = clamp(int2(floor(mn * float2(dim))), int2(0, 0), dim - 1);
    int2 hi = clamp(int2(floor(mx * float2(dim))), int2(0, 0), dim - 1);
    int m = (int)mip;
    float s0 = g_hiz.Load(int3(lo.x, lo.y, m));
    float s1 = g_hiz.Load(int3(hi.x, lo.y, m));
    float s2 = g_hiz.Load(int3(lo.x, hi.y, m));
    float s3 = g_hiz.Load(int3(hi.x, hi.y, m));
#ifdef YR_REVERSED_Z
    float d = min(min(s0, s1), min(s2, s3));
    return near_z < d - g_frame.params.x;
#else
    float d = max(max(s0, s1), max(s2, s3));
    return near_z > d + g_frame.params.x;
#endif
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
