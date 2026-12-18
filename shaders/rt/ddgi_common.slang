// Probe GI (DDGI, Majercik et al. 2019 "Dynamic Diffuse Global Illumination with Ray-Traced
// Irradiance Fields", JCGT 8(2)): camera-centred scrolling probe windows, kProbeCascades cascades.
// Probe storage is toroidal: world probe index w lives at slot (w mod grid), so scrolling the window
// only invalidates the slab that entered it (detected per probe by its world tag).
//
// Atlas layout: tile column = slot.x + grid.x * slot.y, tile row = slot.z + grid.z * cascade.
// Irradiance tiles are 8x8 texels (6x6 octahedral interior + 1 border), distance tiles 16x16 (14x14 + 1).
static const uint kIrrTile = 8u;
static const uint kIrrInterior = 6u;
static const uint kDistTile = 16u;
static const uint kDistInterior = 14u;

uint3 probe_grid_dims() { return probe_grid.xyz; }

int3 imod(int3 a, int3 m) { return ((a % m) + m) % m; }

// World tag of a probe (0 is reserved for "never traced").
uint probe_tag(int3 world, uint cascade) {
    uint3 w = uint3(world & 1023);
    return 1u + (w.x | (w.y << 10u) | ((w.z & 255u) << 20u)) + (cascade << 28u);
}

uint probe_index_of_slot(uint3 slot, uint cascade) {
    uint3 g = probe_grid_dims();
    return cascade * probe_grid.w + slot.x + g.x * (slot.y + g.y * slot.z);
}

uint3 slot_of_index(uint idx, out uint cascade) {
    uint3 g = probe_grid_dims();
    cascade = idx / probe_grid.w;
    uint r = idx - cascade * probe_grid.w;
    uint x = r % g.x;
    uint y = (r / g.x) % g.y;
    uint z = r / (g.x * g.y);
    return uint3(x, y, z);
}

// World probe index stored at `slot` for the current window of `cascade`.
int3 world_of_slot(uint3 slot, uint cascade) {
    int3 g = int3(probe_grid_dims());
    int3 base = cascade_base[cascade].xyz;
    return base + imod(int3(slot) - base, g);
}

// Probes sit at cell centres ((w + 0.5) * spacing) so floors / walls at whole-meter coordinates
// never pass exactly through a probe.
float3 probe_position(int3 world, uint cascade) {
    return (float3(world) + 0.5f) * cascade_origin[cascade].w;
}

// Probe relocation (Majercik et al. 2021, "Scaling Probe-Based Real-Time Dynamic Global
// Illumination for Production", JCGT 10(2)): each probe may move up to kRelocMax * spacing off its
// grid point, out of walls and away from nearby surfaces. The offset lives in probe state y bits
// 1-30 (three 10-bit fields, 511 = no offset); bit 0 is the active flag.
static const float kRelocMax = 0.45f;

float3 probe_offset(uint state_y, float spacing) {
    int3 q = int3(uint3(state_y >> 1u, state_y >> 11u, state_y >> 21u) & 1023u);
    if (all(q == int3(0, 0, 0))) return float3(0.0f, 0.0f, 0.0f); // never relocated
    return float3(q - 511) * (kRelocMax * spacing / 511.0f);
}

uint pack_probe_offset(float3 o, float spacing) {
    int3 q = clamp(int3(round(o / (kRelocMax * spacing) * 511.0f)) + 511, int3(1, 1, 1), int3(1021, 1021, 1021));
    return (uint(q.x) << 1u) | (uint(q.y) << 11u) | (uint(q.z) << 21u);
}

// Relocated probe position (state y as stored by ddgi_update).
float3 probe_position_moved(int3 world, uint cascade, uint state_y) {
    float spacing = cascade_origin[cascade].w;
    return (float3(world) + 0.5f) * spacing + probe_offset(state_y, spacing);
}

uint2 atlas_tile(uint3 slot, uint cascade) {
    uint3 g = probe_grid_dims();
    return uint2(slot.x + g.x * slot.y, slot.z + g.z * cascade);
}

float2 irr_atlas_uv(uint2 tile, float3 dir) {
    float2 oct = (oct_encode(dir) * 0.5f + 0.5f) * float(kIrrInterior);
    float2 texel = float2(tile * kIrrTile) + 1.0f + oct;
    float2 atlas = float2(probe_sched.z * kIrrTile, probe_grid.z * kProbeCascades * kIrrTile);
    return texel / atlas;
}

float2 dist_atlas_uv(uint2 tile, float3 dir) {
    float2 oct = (oct_encode(dir) * 0.5f + 0.5f) * float(kDistInterior);
    float2 texel = float2(tile * kDistTile) + 1.0f + oct;
    float2 atlas = float2(probe_sched.z * kDistTile, probe_grid.z * kProbeCascades * kDistTile);
    return texel / atlas;
}

// Irradiance (E / pi) at P with normal N seen from `view_dir` (toward the eye / ray origin) from
// one cascade; returns rgb and the weight sum (0 = no valid probe around P).
float4 ddgi_sample_cascade(float3 P, float3 N, float3 view_dir, uint c) {
    float spacing = cascade_origin[c].w;
    int3 g = int3(probe_grid_dims());
    // Surface bias (DDGI): push the lookup point off the surface along the normal and the view.
    float3 Pb = P + (N * 0.2f + view_dir * 0.8f) * (0.3f * spacing);
    float3 rel = Pb / spacing - 0.5f - float3(cascade_base[c].xyz);
    int3 base_local = int3(floor(rel));
    float3 alpha = saturate(rel - float3(base_local));
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float wsum = 0.0f;
    [unroll] for (uint i = 0u; i < 8u; ++i) {
        int3 off = int3(i & 1u, (i >> 1u) & 1u, (i >> 2u) & 1u);
        int3 local = clamp(base_local + off, int3(0, 0, 0), g - 1);
        int3 world = cascade_base[c].xyz + local;
        uint3 slot = uint3(imod(world, g));
        uint idx = probe_index_of_slot(slot, c);
        uint2 st = g_probe_state[idx];
        if (st.x != probe_tag(world, c) || (st.y & 1u) == 0u) continue;
        float3 ppos = probe_position_moved(world, c, st.y);
        float3 tri = lerp(1.0f - alpha, alpha, float3(off));
        float w = tri.x * tri.y * tri.z;
        // Smooth backface: probes behind the surface fade out.
        float3 to_probe = safe_normalize(ppos - P);
        float wrap = (dot(to_probe, N) + 1.0f) * 0.5f;
        w *= wrap * wrap + 0.2f;
        // Chebyshev visibility from the probe's distance moments toward the biased point.
        float3 probe_to_p = Pb - ppos;
        float d = length(probe_to_p);
        uint2 tile = atlas_tile(slot, c);
        float2 m = g_probe_dist.SampleLevel(g_linear, dist_atlas_uv(tile, probe_to_p / max(d, 1e-4f)), 0.0f);
        if (d > m.x) {
            float variance = abs(m.x * m.x - m.y);
            float diff = d - m.x;
            float cheb = variance / max(variance + diff * diff, 1e-6f);
            w *= max(cheb * cheb * cheb, 0.0f);
        }
        w = max(w, 1e-6f);
        const float kCrush = 0.2f;
        if (w < kCrush) w *= w * w / (kCrush * kCrush);
        float3 irr = g_probe_irr.SampleLevel(g_linear, irr_atlas_uv(tile, N), 0.0f).rgb;
        sum += irr * w;
        wsum += w;
    }
    return float4(wsum > 0.0f ? sum / wsum : float3(0.0f, 0.0f, 0.0f), wsum);
}

// Blend weight of cascade c at P: 1 deep inside the window, 0 within a probe of its edge.
float cascade_weight(float3 P, uint c) {
    float spacing = cascade_origin[c].w;
    float3 g = float3(probe_grid_dims());
    float3 rel = P / spacing - 0.5f - float3(cascade_base[c].xyz);
    float3 edge = min(rel, g - 1.0f - rel); // probes to the nearest window face
    float e = min(edge.x, min(edge.y, edge.z));
    return saturate((e - 0.5f) / 1.5f);
}

// Probe irradiance over the cascades (finest first, blended across window edges).
// rgb: E / pi (IBL intensity included, probe intensity not), a: coverage 0..1.
float4 ddgi_irradiance(float3 P, float3 N, float3 view_dir) {
    float3 result = float3(0.0f, 0.0f, 0.0f);
    float remaining = 1.0f;
    for (uint c = 0u; c < kProbeCascades && remaining > 0.001f; ++c) {
        if (cascade_base[c].w == 0) continue;
        float cw = c + 1u < kProbeCascades ? cascade_weight(P, c) : saturate(cascade_weight(P, c) * 4.0f);
        if (cw <= 0.0f) continue;
        float4 s = ddgi_sample_cascade(P, N, view_dir, c);
        if (s.a <= 0.0f) continue;
        float w = cw * remaining;
        result += s.rgb * w;
        remaining -= w;
    }
    float coverage = 1.0f - remaining;
    return float4(coverage > 0.0f ? result / coverage : result, coverage);
}
