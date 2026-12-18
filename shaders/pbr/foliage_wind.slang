// ECR-G04 global wind field: world-space displacement of a foliage vertex in three levels (trunk
// sway, branch flutter, leaf jitter) under a scrolling value-noise gust field, plus the push of
// nearby interactors. Exact CPU mirror: engine/render/pbr/src/foliage_wind_math.cpp.
#pragma once
#include "foliage_common.slang"

struct FoliageWindVertex {
    float3 base;     // instance base (world)
    float3 rel;      // rotated, scaled local position relative to the base
    float3 normal;   // world normal
    float4 color;    // COLOR_0 (r flutter, g jitter, b phase, a thickness)
    bool has_color;
    float scale;
    float yaw;
    uint seed;
    uint vertex_id; // SV_VertexID: pivot element lookup
};

static const float kFoliageTwoPi = 6.28318530718f;

uint foliage_pcg(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

float foliage_lattice(int2 p) {
    return float(foliage_pcg(uint(p.x) + foliage_pcg(uint(p.y))) >> 8u) * (1.0f / 16777216.0f);
}

float foliage_value_noise(float2 x) {
    float2 i = floor(x);
    float2 f = x - i;
    float2 u = f * f * (3.0f - 2.0f * f);
    int2 c = int2(i);
    float a = foliage_lattice(c);
    float b = foliage_lattice(c + int2(1, 0));
    float d = foliage_lattice(c + int2(0, 1));
    float e = foliage_lattice(c + int2(1, 1));
    return lerp(lerp(a, b, u.x), lerp(d, e, u.x), u.y);
}

static const uint kFoliageNoPivot = 0xFFFFFFFFu;
static const uint kFoliagePivotDepth = 4u;
static const float kFoliageBranchBend = 0.08f;
static const float kFoliageLeafBend = 0.2f;
static const float kFoliageLeafTwist = 0.3f;

// Rodrigues rotation of v around the unit axis k.
float3 foliage_rotate_axis(float3 v, float3 k, float a) {
    float c = cos(a);
    float s = sin(a);
    return v * c + cross(k, v) * s + k * (dot(k, v) * (1.0f - c));
}

// One wind state (current or previous frame) at a vertex: gust-scaled strength (0 = still),
// clock, direction and the instance phase.
struct FoliageWindState {
    float s;
    float t;
    float3 dir;
    float phase;
};

FoliageWindState foliage_wind_state(FoliageWind w, FoliageWindVertex v, float lod_fade) {
    FoliageWindState st;
    st.s = 0.0f;
    st.t = w.offset_time.z;
    st.dir = float3(w.dir_strength.x, 0.0f, w.dir_strength.y);
    st.phase = float(v.seed & 0xFFFFu) * (kFoliageTwoPi / 65536.0f);
    float strength = w.dir_strength.z;
    if (strength > 0.0f && lod_fade > 0.0f) {
        float n = foliage_value_noise((v.base.xz - w.offset_time.xy) / w.offset_time.w);
        st.s = strength * max(1.0f + w.dir_strength.w * (2.0f * n - 1.0f), 0.0f) * min(lod_fade, 1.0f);
    }
    return st;
}

// One element's bend (and leaf twist) of the rest-relative point q around its pivot.
float3 foliage_pivot_bend(float3 q, float3 ax, bool leaf, float freq, float ph, FoliageWindState st) {
    float amp = leaf ? species0.w * kFoliageLeafBend : species0.z * kFoliageBranchBend;
    float bend = st.s * amp * (0.3f + 0.7f * sin(freq * st.t + ph));
    float3 k = cross(ax, st.dir);
    if (dot(k, k) < 0.04f) {
        k = cross(float3(0.0f, 1.0f, 0.0f), st.dir);
    }
    k = normalize(k);
    if (leaf) {
        q = foliage_rotate_axis(q, ax, st.s * species0.w * kFoliageLeafTwist * sin(1.7f * freq * st.t + 2.0f * ph));
    }
    return foliage_rotate_axis(q, k, bend);
}

// Pivot Painter element chain of the vertex (child first) for two wind states at once (G-Buffer:
// current and previous frame share the element loads). Each element bends toward the wind around
// its attachment point, leaf elements also twist around their own axis. Branch elements (with
// children) swing slower; longer elements slower still (mirror: foliage_wind_math.cpp).
// g_pivots (uint4): vertex element ids (4 per entry), then 2 entries per element from
// draw_info.w / 4 (pivot.xyz, parent_flags | axis.xyz, extent).
void foliage_pivot_motion2(FoliageWindVertex v, FoliageWindState a, FoliageWindState b, inout float3 pa,
                           inout float3 pb) {
    uint e = g_pivots[v.vertex_id >> 2u][v.vertex_id & 3u];
    for (uint i = 0u; i < kFoliagePivotDepth && e != kFoliageNoPivot; ++i) {
        uint base = (draw_info.w >> 2u) + e * 2u;
        uint4 w0 = g_pivots[base];
        uint4 w1 = g_pivots[base + 1u];
        float3 pv = foliage_rotate_yaw(asfloat(w0.xyz) * v.scale, v.yaw);
        float3 ax = foliage_rotate_yaw(asfloat(w1.xyz), v.yaw);
        float ext = max(asfloat(w1.w) * v.scale, 0.05f);
        uint hsh = foliage_pcg((e * 2654435769u) ^ v.seed);
        float ph = float(hsh & 0xFFFFu) * (kFoliageTwoPi / 65536.0f);
        float jit = float((hsh >> 16u) & 0xFFu) / 255.0f;
        bool leaf = (w0.w & (1u << 20u)) != 0u;
        float freq = (leaf ? 3.2f : 1.4f) * (0.8f + 0.4f * jit) * clamp(sqrt(2.0f / ext), 0.6f, 1.6f);
        pa = pv + foliage_pivot_bend(pa - pv, ax, leaf, freq, ph, a);
        pb = pv + foliage_pivot_bend(pb - pv, ax, leaf, freq, ph, b);
        uint parent = w0.w & 0xFFFFFu;
        e = parent == 0xFFFFFu ? kFoliageNoPivot : parent;
    }
}

// Length-preserving trunk bend after the element chain; returns the displacement from rest.
float3 foliage_pivot_trunk(FoliageWindVertex v, float3 p, FoliageWindState st) {
    float H = max(species0.x * v.scale, 1e-3f);
    float hp = saturate(p.y / H);
    float3 bent = p + st.dir * (st.s * species0.y * 0.04f * H * hp * hp * (0.75f + 0.25f * sin(1.7f * st.t + st.phase)));
    float bl = length(bent);
    p = bl > 1e-5f ? bent * (length(p) / bl) : bent;
    return p - v.rel;
}

// Translation-weight wind (COLOR_0 weights) of one state.
float3 foliage_weight_wind(FoliageWindVertex v, FoliageWindState st) {
    float s = st.s;
    float t = st.t;
    float phase = st.phase;
    float H = max(species0.x * v.scale, 1e-3f);
    float h = saturate(v.rel.y / H);
    float3 dir = st.dir;
    float wb = v.has_color ? v.color.r : saturate(length(v.rel.xz) / (0.5f * H)) * h;
    float pb = v.has_color ? v.color.b * kFoliageTwoPi : dot(v.rel, float3(1.3f, 0.7f, 1.1f));
    float wl = v.has_color ? v.color.g : h;
    float3 leaf = v.normal * (s * species0.w * 0.01f * H * wl * sin(11.0f * t + phase + 3.0f * pb));
    float3 trunk = dir * (s * species0.y * 0.04f * H * h * h * (0.75f + 0.25f * sin(1.7f * t + phase)));
    float3 branch = (dir + float3(0.0f, 0.5f, 0.0f)) * (s * species0.z * 0.03f * H * wb * sin(4.3f * t + phase + pb));
    return trunk + branch + leaf;
}

float3 foliage_wind_field(FoliageWind w, FoliageWindVertex v, float lod_fade) {
    FoliageWindState st = foliage_wind_state(w, v, lod_fade);
    if (st.s <= 0.0f) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    if ((draw_info.y & 16u) != 0u) {
        // Pivot Painter: element chain, then the length-preserving trunk bend. Pieces stay rigid
        // (no per-vertex jitter): leaves flutter by their element's twist.
        float3 p = v.rel;
        float3 unused = v.rel;
        foliage_pivot_motion2(v, st, st, p, unused);
        return foliage_pivot_trunk(v, p, st);
    }
    return foliage_weight_wind(v, st);
}

// Plants whose base is within an interactor's radius bend away from it and press down.
float3 foliage_interaction(FoliageWind w, float4 its[8], FoliageWindVertex v) {
    float istr = w.params.x;
    uint count = min(uint(w.params.y), 8u);
    float H = max(species0.x * v.scale, 1e-3f);
    float h = saturate(v.rel.y / H);
    float3 disp = float3(0.0f, 0.0f, 0.0f);
    for (uint i = 0u; i < count; ++i) {
        float r = its[i].w;
        float2 delta = v.base.xz - its[i].xz;
        float dist = length(delta);
        if (r <= 0.0f || dist >= r || dist < 1e-4f) {
            continue;
        }
        float f = (1.0f - dist / r) * (1.0f - dist / r) * istr;
        float2 away = delta / dist;
        disp += float3(away.x, 0.0f, away.y) * (f * 0.5f * r * h) - float3(0.0f, f * 0.25f * v.rel.y, 0.0f);
    }
    return disp;
}

// Current and previous frame displacement (G-Buffer velocity). Pivot wind walks the element
// chain once for both; the translation-weight wind is the two single evaluations.
void foliage_wind_displacement_pair(FoliageWindVertex v, float lod_fade, out float3 current, out float3 previous) {
    current = foliage_interaction(wind, interactors, v);
    previous = foliage_interaction(prev_wind, prev_interactors, v);
    FoliageWindState a = foliage_wind_state(wind, v, lod_fade);
    FoliageWindState b = foliage_wind_state(prev_wind, v, lod_fade);
    if ((draw_info.y & 16u) != 0u && (a.s > 0.0f || b.s > 0.0f)) {
        float3 pa = v.rel;
        float3 pb = v.rel;
        foliage_pivot_motion2(v, a, b, pa, pb);
        current += a.s > 0.0f ? foliage_pivot_trunk(v, pa, a) : float3(0.0f, 0.0f, 0.0f);
        previous += b.s > 0.0f ? foliage_pivot_trunk(v, pb, b) : float3(0.0f, 0.0f, 0.0f);
        return;
    }
    current = foliage_wind_field(wind, v, lod_fade) + current;
    previous = foliage_wind_field(prev_wind, v, lod_fade) + previous;
}

// `lod_fade` (foliage_wind_lod_fade of the camera distance) scales the wind, not the interactors.
float3 foliage_wind_displacement(FoliageWindVertex v, bool previous, float lod_fade) {
    if (previous) {
        return foliage_wind_field(prev_wind, v, lod_fade) + foliage_interaction(prev_wind, prev_interactors, v);
    }
    return foliage_wind_field(wind, v, lod_fade) + foliage_interaction(wind, interactors, v);
}
