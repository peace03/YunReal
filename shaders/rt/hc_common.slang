// Surface hash radiance cache (comparison path for the probe GI, "on-surface cache"): a world-space
// hash grid of surface cells (cell size grows with camera distance; the lookup point is pushed
// half a cell off the surface so the two sides of a thin wall land in different cells). Each cell
// keeps the running mean of the incoming radiance of cosine rays shot from its surface, i.e. its
// irradiance / pi. Principle: world-space spatial hashing of path-traced radiance
// (Binder et al. 2019 "Massively Parallel Path Space Filtering"; Gautron 2020 "Real-Time
// Ray-Traced Ambient Occlusion of Complex Scenes using Spatial Hashing").
//   keys: binding 26 (uint, 0 = empty), data: binding 27 (2 uint4 per cell:
//   [0] = this frame's sums (rgb fixed point, count), [1] = resolved (asuint rgb, samples | age << 16)).
static const uint kHcProbes = 8u;      // linear probing length
static const float kHcFixed = 256.0f;  // fixed-point scale of the sums
static const float kHcMaxSamples = 96.0f;

[[vk::binding(26, 0)]] RWStructuredBuffer<uint> g_hc_keys;
[[vk::binding(27, 0)]] RWStructuredBuffer<uint4> g_hc_data;

uint hc_capacity() { return lowres.w; }

float hc_cell_size(float3 P) {
    float base = cascade_origin[0].w * 0.125f;
    float d = length(P - camera_pos.xyz);
    float level = clamp(ceil(log2(max(d * 0.015f / base, 1.0f))), 0.0f, 12.0f);
    return base * exp2(level);
}

// Fingerprint (never 0) of the cell holding P pushed along `side` (unit, toward the visible side).
uint hc_key(float3 P, float3 side) {
    float cs = hc_cell_size(P);
    int3 q = int3(floor((P + side * (0.5f * cs)) / cs));
    uint level = uint(round(log2(cs / (cascade_origin[0].w * 0.125f))));
    uint h = pcg_hash(uint(q.x) ^ pcg_hash(uint(q.y) ^ pcg_hash(uint(q.z) ^ pcg_hash(level + 17u))));
    return max(h, 1u);
}

uint hc_slot(uint key) { return pcg_hash(key ^ 0x6A09E667u) & (hc_capacity() - 1u); }

// Slot of `key`, inserting it when `insert`; 0xFFFFFFFF when absent / full.
uint hc_find(uint key, bool insert) {
    uint s = hc_slot(key);
    for (uint i = 0u; i < kHcProbes; ++i) {
        uint idx = (s + i) & (hc_capacity() - 1u);
        uint k = g_hc_keys[idx];
        if (k == key) return idx;
        if (k == 0u) {
            if (!insert) return 0xFFFFFFFFu;
            uint prev;
            InterlockedCompareExchange(g_hc_keys[idx], 0u, key, prev);
            if (prev == 0u || prev == key) return idx;
        }
    }
    return 0xFFFFFFFFu;
}

// Resolved irradiance / pi of a cell (a = sample count, 0 = unknown).
float4 hc_lookup(float3 P, float3 side) {
    uint idx = hc_find(hc_key(P, side), false);
    if (idx == 0xFFFFFFFFu) return float4(0.0f, 0.0f, 0.0f, 0.0f);
    uint4 r = g_hc_data[idx * 2u + 1u];
    return float4(asfloat(r.xyz), float(r.w & 0xFFFFu));
}
