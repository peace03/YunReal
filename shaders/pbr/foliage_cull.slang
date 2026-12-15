// ECR-G03 GPU foliage culling: distance + frustum + 2-phase Hi-Z per instance, LOD bucketing into
// per-(phase, LOD, species) visible lists, CSM caster lists and fixed-count indirect arguments.
// Layout constants mirror engine/render/pbr/src/foliage_internal.hpp.
#include "../common/depth.slang"
#include "../common/hiz_occlusion.slang"
#define FOLIAGE_NO_RASTER_BINDINGS
#include "foliage_common.slang"

struct FoliageSpeciesGpu {
    float4 lod_ends;  // x: LOD0 end, y: LOD1 end, z: impostor end (= cull), w: fade width
    float4 bounds;    // xyz: sphere center (scale 1), w: radius (scale 1, wind sway included)
    uint4 info;       // x: first instance, y: instance count, z: flags (1 impostor, 2 casts shadows)
    float4 margin;    // x: absolute radius margin (interactor push), y: margin per unit scale (sway)
};

struct FoliageCullConstants {
    float4x4 frustum_view_proj; // unused by the shader; keeps the CPU layout self-describing
    float4x4 hiz_view_proj;     // projection the bound Hi-Z was rendered with
    float4 planes[6];           // camera frustum (world space, inward)
    float4 shadow_planes[16];   // 4 side planes per cascade
    float4 camera;              // xyz: LOD camera position
    uint4 counts;               // x: total instances, yz: Hi-Z size, w: Hi-Z mips
    uint4 params;               // x: phase (shadow cull: mesh caster cascades), y: Hi-Z test on, z: cascade count, w: reset/draw start
    uint4 params2;              // x: reset/draw count, y: species count (cull passes)
};

static const uint kListsPerPhase = 3u;
static const uint kCounterRejected = 96u;
static const uint kCounterVisible = 97u; // + phase
static const uint kCounterShadow = 128u; // + cascade * 16 + species
static const uint kCounterShadowImpostor = 192u; // + cascade * 16 + species
static const uint kRegionRejected = 6u;
static const uint kRegionShadow = 7u;    // + cascade
static const uint kRegionShadowImpostor = 11u; // + cascade

[[vk::binding(0, 0)]] ConstantBuffer<FoliageCullConstants> g_cull;
[[vk::binding(1, 0)]] StructuredBuffer<FoliageInstance> g_cull_instances;
[[vk::binding(2, 0)]] StructuredBuffer<FoliageSpeciesGpu> g_species;
[[vk::binding(3, 0)]] RWStructuredBuffer<uint> g_lists;
[[vk::binding(4, 0)]] RWStructuredBuffer<uint> g_counters;
[[vk::binding(5, 0)]] Texture2D<float> g_hiz;
[[vk::binding(6, 0)]] RWStructuredBuffer<uint> g_args;
[[vk::binding(7, 0)]] StructuredBuffer<uint4> g_draws; // x: counter, y: index count, z: first index, w: cap

[shader("compute")][numthreads(64, 1, 1)]
void cs_reset(uint3 tid : SV_DispatchThreadID) {
    if (tid.x < g_cull.params2.x) {
        g_counters[g_cull.params.w + tid.x] = 0u;
    }
}

void instance_sphere(FoliageInstance inst, FoliageSpeciesGpu sp, out float3 center, out float radius) {
    center = inst.position + foliage_rotate_yaw(sp.bounds.xyz * inst.scale, inst.yaw);
    radius = (sp.bounds.w + sp.margin.y) * inst.scale + sp.margin.x;
}

bool in_planes(float3 c, float r, uint first, uint count) {
    for (uint i = 0; i < count; ++i) {
        float4 p = first == 0u ? g_cull.planes[i] : g_cull.shadow_planes[first - 1u + i];
        if (dot(p.xyz, c) + p.w < -r) {
            return false;
        }
    }
    return true;
}

// LOD l is drawn while its dithered fade is open: end[l - 1] - width < d < end[l].
bool lod_active(FoliageSpeciesGpu sp, uint lod, float d) {
    float lo = lod == 0u ? -1e30f : sp.lod_ends[lod - 1u] - max(sp.lod_ends.w, 1e-3f);
    return (lod != 2u || (sp.info.z & 1u) != 0u) && d > lo && d < sp.lod_ends[lod];
}

void append_lods(uint index, FoliageInstance inst, FoliageSpeciesGpu sp, uint phase) {
    float d = distance(g_cull.camera.xyz, inst.position);
    uint total = g_cull.counts.x;
    for (uint lod = 0u; lod < kListsPerPhase; ++lod) {
        if (lod_active(sp, lod, d)) {
            uint bucket = phase * kListsPerPhase + lod;
            uint slot;
            InterlockedAdd(g_counters[bucket * 16u + inst.species], 1u, slot);
            // Species ranges inconsistent with the instance ids: drop, never write past the region.
            if (slot < sp.info.y && sp.info.x + slot < total) {
                g_lists[bucket * total + sp.info.x + slot] = index;
            }
        }
    }
}

bool any_lod(FoliageSpeciesGpu sp, float d) {
    return lod_active(sp, 0u, d) || lod_active(sp, 1u, d) || lod_active(sp, 2u, d);
}

bool occluded(float3 c, float r) {
    return g_cull.params.y != 0u &&
           hiz_sphere_occluded(g_hiz, g_cull.hiz_view_proj, c, r, g_cull.counts.yz, g_cull.counts.w, 1e-5f);
}

// Phase 1: previous-frame Hi-Z. Failures go to the rejected list for the phase-2 re-test.
[shader("compute")][numthreads(64, 1, 1)]
void cs_cull(uint3 tid : SV_DispatchThreadID) {
    uint i = tid.x;
    if (i >= g_cull.counts.x) {
        return;
    }
    FoliageInstance inst = g_cull_instances[i];
    if (inst.species >= g_cull.params2.y) {
        return; // invalid species id (bad set_foliage input): never index species or counters
    }
    FoliageSpeciesGpu sp = g_species[inst.species];
    float3 c;
    float r;
    instance_sphere(inst, sp, c, r);
    if (!any_lod(sp, distance(g_cull.camera.xyz, inst.position)) || !in_planes(c, r, 0u, 6u)) {
        return;
    }
    uint slot;
    if (occluded(c, r)) {
        InterlockedAdd(g_counters[kCounterRejected], 1u, slot);
        g_lists[kRegionRejected * g_cull.counts.x + slot] = i;
        return;
    }
    InterlockedAdd(g_counters[kCounterVisible], 1u, slot);
    append_lods(i, inst, sp, 0u);
}

// Phase 2: re-test phase-1 rejects against the Hi-Z of this frame's phase-1 depth.
[shader("compute")][numthreads(64, 1, 1)]
void cs_cull_late(uint3 tid : SV_DispatchThreadID) {
    uint j = tid.x;
    if (j >= g_counters[kCounterRejected]) {
        return;
    }
    uint i = g_lists[kRegionRejected * g_cull.counts.x + j];
    FoliageInstance inst = g_cull_instances[i];
    if (inst.species >= g_cull.params2.y) {
        return; // invalid species id (bad set_foliage input): never index species or counters
    }
    FoliageSpeciesGpu sp = g_species[inst.species];
    float3 c;
    float r;
    instance_sphere(inst, sp, c, r);
    if (occluded(c, r)) {
        return;
    }
    uint slot;
    InterlockedAdd(g_counters[kCounterVisible + 1u], 1u, slot);
    append_lods(i, inst, sp, 1u);
}

// CSM casters: LOD1 mesh up to the impostor transition, impostors while their LOD is active (the
// two overlap in the dithered fade band), side planes only (no near test: casters behind the
// camera or above the cascade still shade the visible ground). Cascades from params.x on draw
// every caster of a species with an impostor as its impostor (no mesh, no fade band): their
// texels are too coarse for the LOD1 card detail.
void append_shadow(uint counter, uint region, uint index, FoliageSpeciesGpu sp) {
    uint slot;
    InterlockedAdd(g_counters[counter], 1u, slot);
    if (slot < sp.info.y && sp.info.x + slot < g_cull.counts.x) {
        g_lists[region * g_cull.counts.x + sp.info.x + slot] = index;
    }
}

[shader("compute")][numthreads(64, 1, 1)]
void cs_cull_shadow(uint3 tid : SV_DispatchThreadID) {
    uint i = tid.x;
    if (i >= g_cull.counts.x) {
        return;
    }
    FoliageInstance inst = g_cull_instances[i];
    if (inst.species >= g_cull.params2.y) {
        return; // invalid species id (bad set_foliage input): never index species or counters
    }
    FoliageSpeciesGpu sp = g_species[inst.species];
    float d = distance(g_cull.camera.xyz, inst.position);
    bool mesh = d < sp.lod_ends.y;
    bool impostor = lod_active(sp, 2u, d);
    if ((sp.info.z & 2u) == 0u || !(mesh || impostor)) {
        return;
    }
    float3 c;
    float r;
    instance_sphere(inst, sp, c, r);
    bool has_impostor = (sp.info.z & 1u) != 0u;
    for (uint cascade = 0u; cascade < g_cull.params.z; ++cascade) {
        if (in_planes(c, r, 1u + cascade * 4u, 4u)) {
            bool impostor_only = has_impostor && cascade >= g_cull.params.x;
            if (mesh && !impostor_only) {
                append_shadow(kCounterShadow + cascade * 16u + inst.species, kRegionShadow + cascade, i, sp);
            }
            if (impostor || impostor_only) {
                append_shadow(kCounterShadowImpostor + cascade * 16u + inst.species, kRegionShadowImpostor + cascade,
                              i, sp);
            }
        }
    }
}

// One DrawIndexedIndirect (5 x u32, firstInstance = 0) per draw-table entry.
[shader("compute")][numthreads(64, 1, 1)]
void cs_build_args(uint3 tid : SV_DispatchThreadID) {
    if (tid.x >= g_cull.params2.x) {
        return;
    }
    uint k = g_cull.params.w + tid.x;
    uint4 d = g_draws[k];
    g_args[k * 5u + 0u] = d.y;
    g_args[k * 5u + 1u] = min(g_counters[d.x], d.w);
    g_args[k * 5u + 2u] = d.z;
    g_args[k * 5u + 3u] = 0u;
    g_args[k * 5u + 4u] = 0u;
}
