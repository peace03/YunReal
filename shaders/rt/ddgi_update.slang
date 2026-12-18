#include "rtl_common.slang"
#include "ddgi_common.slang"
#include "ddgi_rays.slang"
// Probe GI update: one group per probe tile. Blends this frame's rays (g_in_a: x = ray, y = probe)
// into the octahedral texels with hysteresis and writes the mirrored 1-texel border.
//   DDGI_DISTANCE: 16x16 distance-moment tiles (mean, mean^2), cos^50 weights.
//   otherwise:     8x8 irradiance tiles (cosine-weighted mean radiance) + the probe state
//                  (tag, active = not inside geometry / under the terrain).

#ifdef DDGI_DISTANCE
static const uint kTile = kDistTile;
static const float kDistDefault = 1.0f; // a direction no ray has covered yet counts as open
static const uint kInterior = kDistInterior;
[[vk::image_format("rg16f")]]
[[vk::binding(25, 0)]] RWTexture2D<float2> g_atlas;
#else
static const uint kTile = kIrrTile;
static const float kDistDefault = 0.0f;
static const uint kInterior = kIrrInterior;
[[vk::image_format("rgba16f")]]
[[vk::binding(24, 0)]] RWTexture2D<float4> g_atlas;
[[vk::binding(26, 0)]] RWStructuredBuffer<uint2> g_state_rw;
#endif

groupshared float4 s_value[kInterior * kInterior];
groupshared uint s_backfaces;
groupshared float4 s_ray[128];
groupshared float3 s_dir[128];

[shader("compute")]
[numthreads(kTile, kTile, 1)]
void cs_main(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID) {
    uint probe = gid.x;
    if (probe >= probe_sched.w) return;
    uint c;
    uint3 slot = slot_of_index(probe, c);
    if (cascade_base[c].w == 0) return;
    int3 world = world_of_slot(slot, c);
    uint tag = probe_tag(world, c);
#ifdef DDGI_DISTANCE
    uint2 st = g_probe_state[probe];
#else
    uint2 st = g_state_rw[probe];
#endif
    bool fresh = st.x != tag;
    if (!fresh && (probe % probe_sched.x) != probe_sched.y) return;

    uint2 tile_px = atlas_tile(slot, c) * kTile;
    uint rays = uint(probe_params.x);
    bool interior = tid.x >= 1u && tid.y >= 1u && tid.x <= kInterior && tid.y <= kInterior;
    if (tid.x == 0u && tid.y == 0u) s_backfaces = 0u;
    // Stage this probe's rays (radiance / distance + direction) once for the whole tile.
    for (uint r = tid.x + tid.y * kTile; r < rays; r += kTile * kTile) {
        s_ray[r] = g_in_a.Load(int3(r, probe, 0));
        s_dir[r] = probe_ray_dir(r, rays);
    }
    GroupMemoryBarrierWithGroupSync();

    if (interior) {
        uint2 it = tid.xy - 1u;
        float3 texel_dir = oct_decode(((float2(it) + 0.5f) / float(kInterior)) * 2.0f - 1.0f);
        float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
        float spacing = cascade_origin[c].w;
        float max_dist = spacing * 1.5f;
        uint backfaces = 0u;
        for (uint r = 0u; r < rays; ++r) {
            float4 ray = s_ray[r];
            float3 dir = s_dir[r];
            float cosw = dot(texel_dir, dir);
#ifdef DDGI_DISTANCE
            float w = pow(saturate(cosw), 30.0f);
            float dist = min(abs(ray.a), max_dist);
            sum += float4(dist * w, dist * dist * w, 0.0f, w);
#else
            if (ray.a < 0.0f) {
                ++backfaces;
                continue;
            }
            float w = saturate(cosw);
            sum += float4(ray.rgb * w, w);
#endif
        }
#ifndef DDGI_DISTANCE
        if (it.x == 0u && it.y == 0u) InterlockedAdd(s_backfaces, backfaces);
#endif
        float4 value = sum.w > 1e-5f ? float4(sum.xyz / sum.w, 1.0f) : float4(0.0f, 0.0f, 0.0f, 0.0f);
#ifdef DDGI_DISTANCE
        float4 old = float4(g_atlas[tile_px + tid.xy], 0.0f, 1.0f);
#else
        float4 old = g_atlas[tile_px + tid.xy];
#endif
        if (fresh) old = float4(0.0f, 0.0f, 0.0f, 0.0f);
        float h = fresh ? 0.0f : probe_params.y;
        if (sum.w <= 1e-5f) value = fresh ? float4(max_dist, max_dist * max_dist, 0.0f, 0.0f) * kDistDefault : old;
#ifndef DDGI_DISTANCE
        // Faster convergence on large changes (lights switched, doors opened).
        float old_l = dot(old.rgb, kLum);
        float new_l = dot(value.rgb, kLum);
        if (abs(new_l - old_l) > 0.5f * max(old_l, 0.05f)) h = min(h, 0.75f);
#endif
        s_value[it.x + it.y * kInterior] = lerp(value, old, h);
    }
    GroupMemoryBarrierWithGroupSync();

    // Every texel (interior + border) copies its source interior texel (octahedral wrap).
    int N = int(kInterior);
    int2 p = int2(tid.xy);
    int2 src = p;
    bool top = p.y == 0, bottom = p.y == N + 1, left = p.x == 0, right = p.x == N + 1;
    if ((top || bottom) && (left || right)) {
        src = int2(left ? N : 1, top ? N : 1);
    } else if (top) {
        src = int2(N + 1 - p.x, 1);
    } else if (bottom) {
        src = int2(N + 1 - p.x, N);
    } else if (left) {
        src = int2(1, N + 1 - p.y);
    } else if (right) {
        src = int2(N, N + 1 - p.y);
    }
    float4 v = s_value[(src.x - 1) + (src.y - 1) * N];
#ifdef DDGI_DISTANCE
    g_atlas[tile_px + tid.xy] = v.xy;
#else
    g_atlas[tile_px + tid.xy] = v;
    if (tid.x == 0u && tid.y == 0u) {
        float spacing = cascade_origin[c].w;
        float3 offset = fresh ? float3(0.0f, 0.0f, 0.0f) : probe_offset(st.y, spacing);
        // Relocation from this update's rays (traced from the current offset).
        float min_front = 0.25f * spacing;
        float closest_back = 1e30f;
        float3 back_dir = float3(0.0f, 0.0f, 0.0f);
        float closest_front = 1e30f;
        float3 front_dir = float3(0.0f, 0.0f, 0.0f);
        float farthest_front = 0.0f;
        float3 far_dir = float3(0.0f, 0.0f, 0.0f);
        for (uint r = 0u; r < rays; ++r) {
            float a = s_ray[r].a;
            if (a < 0.0f) {
                float t = -a / 0.2f; // ddgi_trace stores back faces as -0.2 t
                if (t < closest_back) { closest_back = t; back_dir = s_dir[r]; }
                continue;
            }
            float t = min(a, probe_params.z);
            if (t < closest_front) { closest_front = t; front_dir = s_dir[r]; }
            if (t > farthest_front) { farthest_front = t; far_dir = s_dir[r]; }
        }
        float3 moved = offset;
        if (float(s_backfaces) > 0.25f * float(rays) && closest_back < 1e29f) {
            moved = offset + back_dir * (closest_back + 0.5f * min_front); // out through the wall
        } else if (closest_front < min_front) {
            if (dot(front_dir, far_dir) <= 0.0f) moved = offset + far_dir * min(farthest_front, 0.5f * spacing);
        } else if (dot(offset, offset) > 1e-8f) {
            float back = min(closest_front - min_front, length(offset)); // drift back to the grid point
            moved = offset - normalize(offset) * back;
        }
        if (all(abs(moved) < kRelocMax * spacing)) offset = moved;
        // Inside geometry: a quarter of the rays saw back faces; under the terrain: always.
        float3 ppos = probe_position(world, c) + offset;
        bool under = has_terrain() && ppos.y < terrain_height(ppos.xz) + 0.05f;
        bool active = !under && float(s_backfaces) < 0.25f * float(rays);
        g_state_rw[probe] = uint2(tag, (active ? 1u : 0u) | pack_probe_offset(offset, spacing));
    }
#endif
}
