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
// clock, direction and the instance phase. Item 191 (flags & 1): the hierarchical motion below,
// with a travelling gust front (scroll offset `off`, wavelength `lambda`) and a per-instance rate.
struct FoliageWindState {
    float s;
    float t;
    float3 dir;
    float phase;
    float2 off;
    float gust;
    float lambda;
    float rate;
    uint flags;
};

static const uint kFoliageWindHierarchy = 1u;
static const uint kFoliageWindNormals = 2u;
static const float kFoliageDeg = 0.0174532925f;

FoliageWindState foliage_wind_state(FoliageWind w, FoliageWindVertex v, float lod_fade) {
    FoliageWindState st;
    st.s = 0.0f;
    st.t = w.offset_time.z;
    st.dir = float3(w.dir_strength.x, 0.0f, w.dir_strength.y);
    st.phase = float(v.seed & 0xFFFFu) * (kFoliageTwoPi / 65536.0f);
    st.off = w.offset_time.xy;
    st.gust = w.dir_strength.w;
    st.lambda = max(0.5f * w.offset_time.w, 1.0f);
    st.rate = 0.85f + 0.3f * float((v.seed >> 16u) & 0xFFu) / 255.0f;
    st.flags = uint(w.params.z);
    float strength = w.dir_strength.z;
    if (strength > 0.0f && lod_fade > 0.0f) {
        float n = foliage_value_noise((v.base.xz - w.offset_time.xy) / w.offset_time.w);
        st.s = strength * max(1.0f + w.dir_strength.w * (2.0f * n - 1.0f), 0.0f) * min(lod_fade, 1.0f);
    }
    return st;
}

// Item 191 strength response: linear up to 1, then compressed (storm winds do not fold leaves over).
float foliage_wind_response(float s) {
    return s / (1.0f + 0.3f * max(s - 1.0f, 0.0f));
}

// Bend (x) and own-axis twist (y) angles of one element. Legacy: slow sways scaled by the element
// length. Item 191: branches 5-10 deg at 1-2 Hz, leaves 15-30 deg at 4-8 Hz (per element hash),
// times the instance rate, the species weights and the travelling gust front at the element pivot.
float2 foliage_element_angles(FoliageWindState st, bool leaf, uint hsh, float ext, float3 pivot_world) {
    float ph = float(hsh & 0xFFFFu) * (kFoliageTwoPi / 65536.0f);
    float jit = float((hsh >> 16u) & 0xFFu) / 255.0f;
    if ((st.flags & kFoliageWindHierarchy) == 0u) {
        float amp = leaf ? species0.w * kFoliageLeafBend : species0.z * kFoliageBranchBend;
        float freq = (leaf ? 3.2f : 1.4f) * (0.8f + 0.4f * jit) * clamp(sqrt(2.0f / ext), 0.6f, 1.6f);
        float twist = leaf ? st.s * species0.w * kFoliageLeafTwist * sin(1.7f * freq * st.t + 2.0f * ph) : 0.0f;
        return float2(st.s * amp * (0.3f + 0.7f * sin(freq * st.t + ph)), twist);
    }
    float jit2 = float(hsh >> 24u) / 255.0f;
    float front = dot(pivot_world.xz - st.off, st.dir.xz) / st.lambda;
    float sc = foliage_wind_response(st.s * (1.0f + 0.5f * st.gust * sin(kFoliageTwoPi * front)));
    float amp = leaf ? species0.w * lerp(15.0f, 30.0f, jit) * kFoliageDeg : species0.z * lerp(5.0f, 10.0f, jit) * kFoliageDeg;
    float w = kFoliageTwoPi * (leaf ? lerp(4.0f, 8.0f, jit2) : lerp(1.0f, 2.0f, jit2)) * st.rate;
    float bias = leaf ? 0.15f : 0.35f;
    float bend = sc * amp * (bias + (1.0f - bias) * sin(w * st.t + ph));
    return float2(bend, leaf ? sc * amp * 0.5f * sin(1.3f * w * st.t + 2.0f * ph) : 0.0f);
}

// Bend axis of an element: perpendicular to its own axis and the wind.
float3 foliage_bend_axis(float3 ax, float3 dir) {
    float3 k = cross(ax, dir);
    if (dot(k, k) < 0.04f) {
        k = cross(float3(0.0f, 1.0f, 0.0f), dir);
    }
    return normalize(k);
}

// Pivot Painter element chain of the vertex (child first) for two wind states at once (G-Buffer:
// current and previous frame share the element loads). Each element bends toward the wind around
// its attachment point, leaf elements also twist around their own axis; a child's attachment point
// is a point of its parent, so it rides every ancestor's motion (the leaf's petiole root has no
// motion of its own, its tip the most). `na` (state a only, flags & 2) gets the same rotations.
// g_pivots (uint4): vertex element ids (4 per entry), then 2 entries per element from
// draw_info.w / 4 (pivot.xyz, parent_flags | axis.xyz, extent).
void foliage_pivot_motion2(FoliageWindVertex v, FoliageWindState a, FoliageWindState b, inout float3 pa,
                           inout float3 pb, inout float3 na) {
    uint e = g_pivots[v.vertex_id >> 2u][v.vertex_id & 3u];
    bool normals = (a.flags & kFoliageWindNormals) != 0u;
    for (uint i = 0u; i < kFoliagePivotDepth && e != kFoliageNoPivot; ++i) {
        uint base = (draw_info.w >> 2u) + e * 2u;
        uint4 w0 = g_pivots[base];
        uint4 w1 = g_pivots[base + 1u];
        float3 pv = foliage_rotate_yaw(asfloat(w0.xyz) * v.scale, v.yaw);
        float3 ax = foliage_rotate_yaw(asfloat(w1.xyz), v.yaw);
        float ext = max(asfloat(w1.w) * v.scale, 0.05f);
        uint hsh = foliage_pcg((e * 2654435769u) ^ v.seed);
        bool leaf = (w0.w & (1u << 20u)) != 0u;
        float2 ga = foliage_element_angles(a, leaf, hsh, ext, v.base + pv);
        float2 gb = foliage_element_angles(b, leaf, hsh, ext, v.base + pv);
        float3 ka = foliage_bend_axis(ax, a.dir);
        float3 kb = foliage_bend_axis(ax, b.dir);
        float3 qa = pa - pv;
        float3 qb = pb - pv;
        if (leaf) {
            qa = foliage_rotate_axis(qa, ax, ga.y);
            qb = foliage_rotate_axis(qb, ax, gb.y);
            if (normals) na = foliage_rotate_axis(na, ax, ga.y);
        }
        pa = pv + foliage_rotate_axis(qa, ka, ga.x);
        pb = pv + foliage_rotate_axis(qb, kb, gb.x);
        if (normals) na = foliage_rotate_axis(na, ka, ga.x);
        uint parent = w0.w & 0xFFFFFu;
        e = parent == 0xFFFFFu ? kFoliageNoPivot : parent;
    }
}

// Length-preserving trunk bend after the element chain; returns the displacement from rest.
// Legacy: 0.04 H top offset; item 191: 1-3 deg at the top per instance (x the trunk sway weight).
float3 foliage_pivot_trunk(FoliageWindVertex v, float3 p, FoliageWindState st) {
    float H = max(species0.x * v.scale, 1e-3f);
    float hp = saturate(p.y / H);
    float k = 0.04f;
    float s = st.s;
    float t = st.t;
    if ((st.flags & kFoliageWindHierarchy) != 0u) {
        k = 0.5f * lerp(1.0f, 3.0f, float(v.seed >> 24u) / 255.0f) * kFoliageDeg;
        s = foliage_wind_response(s);
        t *= st.rate;
    }
    float3 bent = p + st.dir * (s * species0.y * k * H * hp * hp * (0.75f + 0.25f * sin(1.7f * t + st.phase)));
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
        float3 n = v.normal;
        st.flags &= ~kFoliageWindNormals;
        foliage_pivot_motion2(v, st, st, p, unused, n);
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
// chain once for both; the translation-weight wind is the two single evaluations. `normal` is the
// current shading normal, rotated with the elements when the wind animates normals (flags & 2).
void foliage_wind_displacement_pair(FoliageWindVertex v, float lod_fade, out float3 current, out float3 previous,
                                    inout float3 normal) {
    current = foliage_interaction(wind, interactors, v);
    previous = foliage_interaction(prev_wind, prev_interactors, v);
    FoliageWindState a = foliage_wind_state(wind, v, lod_fade);
    FoliageWindState b = foliage_wind_state(prev_wind, v, lod_fade);
    if ((draw_info.y & 16u) != 0u && (a.s > 0.0f || b.s > 0.0f)) {
        float3 pa = v.rel;
        float3 pb = v.rel;
        foliage_pivot_motion2(v, a, b, pa, pb, normal);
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

// Item 191 wind debug view (FoliageWind.params.w): 1 = hierarchy (trunk grey, branch elements red /
// orange / yellow / violet by depth, leaf elements green from black at the attachment point to bright
// at the tip), 2 = local motion weight (blue 0 at the pivot -> red 1 at the farthest point; trunk by
// its bend weight h^2; translation-weight wind: COLOR_0 r = branch, g = leaf jitter). 0 = off.
float3 foliage_wind_debug_color(FoliageWindVertex v, uint mode) {
    float H = max(species0.x * v.scale, 1e-3f);
    float h = saturate(v.rel.y / H);
    uint e = kFoliageNoPivot;
    if ((draw_info.y & 16u) != 0u) {
        e = g_pivots[v.vertex_id >> 2u][v.vertex_id & 3u];
    } else if (mode == 2u) {
        return v.has_color ? float3(v.color.r, v.color.g, 0.0f) : float3(h, h, 0.0f);
    }
    if (e == kFoliageNoPivot) {
        return mode == 1u ? float3(0.45f, 0.45f, 0.45f) : lerp(float3(0.0f, 0.0f, 1.0f), float3(1.0f, 0.0f, 0.0f), h * h);
    }
    uint base = (draw_info.w >> 2u) + e * 2u;
    uint4 w0 = g_pivots[base];
    uint4 w1 = g_pivots[base + 1u];
    float3 pv = foliage_rotate_yaw(asfloat(w0.xyz) * v.scale, v.yaw);
    float wgt = saturate(length(v.rel - pv) / max(asfloat(w1.w) * v.scale, 1e-4f));
    if (mode == 2u) {
        return lerp(float3(0.0f, 0.0f, 1.0f), float3(1.0f, 0.0f, 0.0f), wgt);
    }
    if ((w0.w & (1u << 20u)) != 0u) {
        return lerp(float3(0.0f, 0.04f, 0.0f), float3(0.25f, 1.0f, 0.3f), wgt);
    }
    uint depth = min((w0.w >> 24u) & 0xFFu, 3u);
    float3 palette[4] = { float3(1.0f, 0.12f, 0.08f), float3(1.0f, 0.55f, 0.05f), float3(0.95f, 0.95f, 0.15f),
                          float3(0.65f, 0.3f, 1.0f) };
    return palette[depth];
}
