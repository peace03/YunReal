#include "rtl_common.slang"
#include "restir_common.slang"
// ReSTIR DI candidate lists: one 16x16 pixel tile per group. The tile's world AABB (corners at its
// nearest and farthest depth) is tested against every light's range sphere; up to tiles.z indices
// are kept (count first). RIS then draws its candidates from the pixel's tile list.

[[vk::binding(27, 0)]] RWStructuredBuffer<uint> g_tiles_out;

static const uint kMaxTileLights = 64u;
groupshared uint s_dmin;
groupshared uint s_dmax;
groupshared uint s_count;
groupshared uint s_list[kMaxTileLights];

[shader("compute")]
[numthreads(16, 16, 1)]
void cs_main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID, uint gi : SV_GroupIndex) {
    if (gi == 0u) {
        s_dmin = 0x7F7FFFFFu;
        s_dmax = 0u;
        s_count = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    int2 px = int2(gid.xy * kTileSize + tid.xy);
    if (all(uint2(px) < size.xy)) {
        float d = g_depth.Load(int3(px, 0));
        if (!is_far_depth(d)) {
            InterlockedMin(s_dmin, asuint(d));
            InterlockedMax(s_dmax, asuint(d));
        }
    }
    GroupMemoryBarrierWithGroupSync();
    bool any_surface = s_dmax >= s_dmin;
    if (any_surface) {
        float2 uv0 = float2(gid.xy * kTileSize) / float2(size.xy);
        float2 uv1 = min(float2((gid.xy + 1u) * kTileSize) / float2(size.xy), float2(1.0f, 1.0f));
        float d0 = asfloat(s_dmin);
        float d1 = asfloat(s_dmax);
        float3 bmin = float3(1e30f, 1e30f, 1e30f);
        float3 bmax = -bmin;
        [unroll] for (uint k = 0u; k < 8u; ++k) {
            float2 uv = float2((k & 1u) != 0u ? uv1.x : uv0.x, (k & 2u) != 0u ? uv1.y : uv0.y);
            float3 p = world_from_depth(uv, (k & 4u) != 0u ? d1 : d0);
            bmin = min(bmin, p);
            bmax = max(bmax, p);
        }
        for (uint i = gi; i < light_params.x; i += 256u) {
            LightGpu l = g_lights[i];
            float3 c = clamp(l.position_range.xyz, bmin, bmax);
            float3 dd = c - l.position_range.xyz;
            float r = l.position_range.w;
            if (dot(dd, dd) < r * r) {
                uint slot;
                InterlockedAdd(s_count, 1u, slot);
                if (slot < kMaxTileLights) s_list[slot] = i;
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    uint tile = gid.x + gid.y * tiles.x;
    uint base = tile * (kMaxTileLights + 1u);
    uint count = any_surface ? min(s_count, kMaxTileLights) : 0u;
    if (gi == 0u) g_tiles_out[base] = count;
    if (gi < count) g_tiles_out[base + 1u + gi] = s_list[gi];
}
