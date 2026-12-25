#pragma once
// Style presets (render/style_pass.hpp): constants, bindings and helpers shared by style_prep.slang
// (reduced-size first pass) and style.slang (final pass). Colours in and out are display (sRGB) values.
#include "../common/depth.slang"

[[vk::binding(0, 0)]]
cbuffer StyleConstants {
    float4x4 inv_view_proj;
    float4 resolution; // xy size, zw 1 / size
    float4 grid;       // xy cells, z pixels per cell
    float4 depth0;     // x near, y far, z 1 = orthographic, w world size of a pixel (x view depth when perspective)
    float4 params;     // x strength, y outline, z pattern scale, w colour / light levels
    float4 ink;        // rgb linear
    float4 paper;      // rgb linear
    float4 view_dir;   // xyz toward the viewer at the image centre, w time (s)
};

[[vk::binding(1, 0)]] Texture2D<float4> g_source;
[[vk::binding(2, 0)]] Texture2D<float> g_depth;
[[vk::binding(3, 0)]] Texture2D<float4> g_normal;
[[vk::binding(4, 0)]] Texture2D<float4> g_albedo; // linear
[[vk::binding(5, 0)]] Texture2D<float4> g_prep;
[[vk::binding(6, 0)]] Texture2D<float> g_wire_depth;
[[vk::binding(7, 0)]] SamplerState g_linear;

struct StyleVertex {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float3 to_linear(float3 c) {
    return lerp(c / 12.92f, pow((max(c, 0.0f) + 0.055f) / 1.055f, 2.4f), step(0.04045f, c));
}
float3 to_srgb(float3 c) {
    c = saturate(c);
    return lerp(c * 12.92f, 1.055f * pow(c, 1.0f / 2.4f) - 0.055f, step(0.0031308f, c));
}
float luma(float3 c) { return dot(c, float3(0.2126f, 0.7152f, 0.0722f)); }

float hash21(float2 p) {
    float3 q = frac(float3(p.xyx) * 0.1031f);
    q += dot(q, q.yzx + 33.33f);
    return frac((q.x + q.y) * q.z);
}
float value_noise(float2 p) {
    float2 i = floor(p);
    float2 f = p - i;
    f = f * f * (3.0f - 2.0f * f);
    return lerp(lerp(hash21(i), hash21(i + float2(1, 0)), f.x),
                lerp(hash21(i + float2(0, 1)), hash21(i + float2(1, 1)), f.x), f.y);
}
float fbm(float2 p) {
    return 0.5f * value_noise(p) + 0.3f * value_noise(p * 2.03f + 17.1f) + 0.2f * value_noise(p * 4.11f + 41.7f);
}
/// Ordered dither threshold in (0, 1) of an 8x8 Bayer matrix.
float bayer8(int2 p) {
    uint v = 0u;
    uint2 q = uint2(p) & 7u;
    for (uint i = 0u; i < 3u; ++i) {
        uint2 b = (q >> i) & 1u;
        v |= (((b.x ^ b.y) << 1u) | b.y) << (2u * (2u - i));
    }
    return (float(v) + 0.5f) / 64.0f;
}

int2 clamp_px(int2 p) { return clamp(p, int2(0, 0), int2(resolution.xy) - 1); }

float view_depth(float d) {
    if (depth0.z > 0.5f) { // orthographic (near is signed, see YR_ORTHOGRAPHIC in depth.slang)
#ifdef YR_REVERSED_Z
        return depth0.y - d * (depth0.y + depth0.x);
#else
        return d * (depth0.y + depth0.x) - depth0.x;
#endif
    }
    return linearize_scene_depth(d, depth0.x, depth0.y, 1e-7f);
}

struct StyleEdge {
    float depth;  // 0..1 relative depth gap; 0 on any flat surface, however tilted
    float crease; // 0..1 change of the surface normal
    bool front;   // the pixel lies on the nearer side
    bool sky;     // the pixel and its neighbours are all sky
};

/// Edges from the depth and normal around `p`, `r` pixels apart. The raw depth is affine across a
/// plane (it is 1/z in perspective), so its second difference is exactly 0 on flat ground.
StyleEdge find_edge(int2 p, int r) {
    float c = g_depth.Load(int3(clamp_px(p), 0));
    int2 pl = clamp_px(p - int2(r, 0)), pr = clamp_px(p + int2(r, 0));
    int2 pu = clamp_px(p - int2(0, r)), pd = clamp_px(p + int2(0, r));
    float4 n4 = float4(g_depth.Load(int3(pl, 0)), g_depth.Load(int3(pr, 0)),
                       g_depth.Load(int3(pu, 0)), g_depth.Load(int3(pd, 0)));
    float bend = max(abs(n4.x + n4.y - 2.0f * c), abs(n4.z + n4.w - 2.0f * c));
    float hi = max(c, max(max(n4.x, n4.y), max(n4.z, n4.w)));
    float lo = min(c, min(min(n4.x, n4.y), min(n4.z, n4.w)));
    StyleEdge e;
    // Orthographic: metres over the visible height, the same scale as the relative gap at 60 degrees.
    e.depth = depth0.z > 0.5f ? saturate(bend * (depth0.y - depth0.x) / (depth0.w * resolution.y))
                              : bend / max(hi, 1e-7f);
    e.front = c * 2.0f >= hi + lo;
    e.sky = hi <= 0.0f;
    e.crease = 0.0f;
    if (lo > 0.0f) {
        float3 nl = g_normal.Load(int3(pl, 0)).xyz, nr = g_normal.Load(int3(pr, 0)).xyz;
        float3 nu = g_normal.Load(int3(pu, 0)).xyz, nd = g_normal.Load(int3(pd, 0)).xyz;
        e.crease = saturate(1.0f - min(dot(nl, nr), dot(nu, nd)));
    }
    return e;
}

/// Share of depth breaks on two rings around `p` (0 open shapes .. 1 foliage): where every pixel is an
/// edge, lines would fill the area instead of drawing it.
float clutter(int2 p, float radius) {
    static const float2 kRing[12] = {float2(1, 0), float2(0.5f, 0.87f), float2(-0.5f, 0.87f), float2(-1, 0), float2(-0.5f, -0.87f), float2(0.5f, -0.87f),
                                     float2(0.35f, 0.2f), float2(0, 0.4f), float2(-0.35f, 0.2f), float2(-0.35f, -0.2f), float2(0, -0.4f), float2(0.35f, -0.2f)};
    float sum = 0.0f;
    for (int i = 0; i < 12; ++i) {
        int2 q = p + int2(kRing[i] * radius);
        float a = g_depth.Load(int3(clamp_px(q - int2(3, 2)), 0)), b = g_depth.Load(int3(clamp_px(q + int2(3, 2)), 0));
        float c = g_depth.Load(int3(clamp_px(q), 0));
        float bend = abs(a + b - 2.0f * c);
        float gap = depth0.z > 0.5f ? bend * (depth0.y - depth0.x) / (depth0.w * resolution.y) : bend / max(max(a, max(b, c)), 1e-7f);
        sum += smoothstep(0.01f, 0.03f, gap);
    }
    return smoothstep(0.2f, 0.6f, sum / 12.0f);
}

/// Ink line of `width` pixels, 0..1. Creases fade with distance, where they would merge into a mass.
float ink_line(int2 p, int width, float depth_gap, float crease_gap) {
    StyleEdge e = find_edge(p, width);
    if (e.sky) return 0.0f;
    float d = g_depth.Load(int3(clamp_px(p), 0));
    float px_world = depth0.z > 0.5f ? depth0.w : depth0.w * view_depth(max(d, 1e-6f));
    float near_fade = saturate(1.6f - px_world * 25.0f); // a pixel covering more than ~6 cm: silhouettes only
    return saturate(max(smoothstep(depth_gap, depth_gap * 2.5f, e.depth),
                        smoothstep(crease_gap, crease_gap * 1.8f, e.crease) * near_fade));
}

float3 world_position(float2 uv, float d) {
    float4 h = mul(inv_view_proj, float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, d, 1.0f));
    return h.xyz / h.w;
}
