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
    uint seed;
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

float3 foliage_wind_field(FoliageWind w, FoliageWindVertex v) {
    float strength = w.dir_strength.z;
    if (strength <= 0.0f) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    float n = foliage_value_noise((v.base.xz - w.offset_time.xy) / w.offset_time.w);
    float s = strength * max(1.0f + w.dir_strength.w * (2.0f * n - 1.0f), 0.0f);
    float t = w.offset_time.z;
    float phase = float(v.seed & 0xFFFFu) * (kFoliageTwoPi / 65536.0f);
    float H = max(species0.x * v.scale, 1e-3f);
    float h = saturate(v.rel.y / H);
    float3 dir = float3(w.dir_strength.x, 0.0f, w.dir_strength.y);
    float wb = v.has_color ? v.color.r : saturate(length(v.rel.xz) / (0.5f * H)) * h;
    float pb = v.has_color ? v.color.b * kFoliageTwoPi : dot(v.rel, float3(1.3f, 0.7f, 1.1f));
    float wl = v.has_color ? v.color.g : h;
    float3 trunk = dir * (s * species0.y * 0.04f * H * h * h * (0.75f + 0.25f * sin(1.7f * t + phase)));
    float3 branch = (dir + float3(0.0f, 0.5f, 0.0f)) * (s * species0.z * 0.03f * H * wb * sin(4.3f * t + phase + pb));
    float3 leaf = v.normal * (s * species0.w * 0.01f * H * wl * sin(11.0f * t + phase + 3.0f * pb));
    return trunk + branch + leaf;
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

float3 foliage_wind_displacement(FoliageWindVertex v, bool previous) {
    if (previous) {
        return foliage_wind_field(prev_wind, v) + foliage_interaction(prev_wind, prev_interactors, v);
    }
    return foliage_wind_field(wind, v) + foliage_interaction(wind, interactors, v);
}
