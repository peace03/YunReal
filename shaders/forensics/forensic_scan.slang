// Item 205 (Phase D1-c) forensic scan. vs_mask / fs_mask rasterise the scannable meshes into an
// R16_FLOAT object-ID mask with an own Reversed-Z depth (nearest scannable wins): +id where the
// fragment is in front of the scene depth, -id where the scene hides it. cs_composite runs after
// tone mapping on final_ldr: an outline where a neighbour within outline_px carries another ID
// (dashed and dimmer when that neighbour is hidden: X-ray), a faint fill on revealed targets and the
// expanding scan wave (ring on the scene surfaces reconstructed from depth, with a metric grid).
#include "../common/depth.slang"

[[vk::binding(0, 0)]]
cbuffer ScanDraw {
    float4x4 view_proj;
    float4x4 model;
    float4 params; // x id, y relative depth tolerance
};

[[vk::binding(1, 0)]]
Texture2D<float> g_scene_depth;

struct MaskVaryings {
    float4 position : SV_Position;
};

[shader("vertex")]
MaskVaryings vs_mask(float3 position : POSITION) {
    MaskVaryings o;
    o.position = mul(view_proj, mul(model, float4(position, 1.0f)));
    return o;
}

[shader("fragment")]
float fs_mask(MaskVaryings input) : SV_Target0 {
    float scene = g_scene_depth.Load(int3(int2(input.position.xy), 0));
    // Reversed-Z depth ~ near / distance: a relative tolerance is a relative distance tolerance.
    bool visible = is_far_depth(scene) || input.position.z >= scene * (1.0f - params.y);
    return visible ? params.x : -params.x;
}

[[vk::binding(0, 0)]]
cbuffer ScanComposite {
    float4x4 inv_view_proj; // depth -> world (the scene depth's own camera)
    float4 origin_radius;   // xyz wave origin, w ring radius (< 0 = no wave)
    float4 wave;            // x ring width, y range, z time, w outline px
    uint4 size_flags;       // x width, y height, z xray, w unused
};

[[vk::binding(1, 0)]]
Texture2D<float> g_mask;
[[vk::binding(2, 0)]]
Texture2D<float> g_depth;
[[vk::binding(3, 0)]]
StructuredBuffer<float4> g_styles; // id -> rgb colour, w revealed 0..1
[[vk::binding(4, 0)]]
RWTexture2D<float4> g_out;

int mask_id(float m) {
    return int(abs(m) + 0.5f);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_composite(uint3 tid : SV_DispatchThreadID) {
    int2 size = int2(size_flags.xy);
    int2 p = int2(tid.xy);
    if (p.x >= size.x || p.y >= size.y) {
        return;
    }
    float m = g_mask.Load(int3(p, 0));
    int own = mask_id(m);
    float r = max(wave.w, 1.0f);
    // 8 taps on the outline radius + 4 at one pixel (thin features).
    static const float2 kDirs[8] = {float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1),
                                    float2(0.7071f, 0.7071f), float2(-0.7071f, 0.7071f),
                                    float2(0.7071f, -0.7071f), float2(-0.7071f, -0.7071f)};
    int edge = 0;
    bool edge_hidden = false;
    [unroll]
    for (int i = 0; i < 12; ++i) {
        float2 o = i < 8 ? kDirs[i] * r : kDirs[i - 8];
        int2 q = clamp(p + int2(round(o)), int2(0, 0), size - 1);
        float n = g_mask.Load(int3(q, 0));
        int nid = mask_id(n);
        if (nid != 0 && nid != own && (edge == 0 || nid > edge)) {
            edge = nid;
            edge_hidden = n < 0.0f;
        }
    }
    float4 dst = g_out[p];
    float3 col = dst.rgb;
    if (edge > 0) {
        float4 st = g_styles[edge];
        float a = 1.0f;
        if (edge_hidden) {
            bool dash = frac(float(p.x + p.y) / 10.0f) < 0.5f;
            a = (size_flags.z != 0u && dash) ? 0.6f : 0.0f;
        }
        col = lerp(col, st.rgb, a);
    } else if (own > 0) {
        float4 st = g_styles[own];
        float hidden = m < 0.0f ? (size_flags.z != 0u ? 0.5f : 0.0f) : 1.0f;
        float lines = frac(float(p.y) / 4.0f) < 0.25f ? 1.0f : 0.0f;
        col = lerp(col, st.rgb, saturate(st.w) * hidden * (0.16f + 0.1f * lines));
    }
    if (origin_radius.w >= 0.0f) {
        float d = g_depth.Load(int3(p, 0));
        if (!is_far_depth(d)) {
            float2 uv = (float2(p) + 0.5f) / float2(size);
            float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
            float4 h = mul(inv_view_proj, float4(ndc, d, 1.0f));
            float3 world = h.xyz / max(abs(h.w), 1e-6f);
            float dist = length(world - origin_radius.xyz);
            float band = saturate(1.0f - abs(dist - origin_radius.w) / max(wave.x, 1e-3f));
            float behind = dist < origin_radius.w ? saturate(1.0f - (origin_radius.w - dist) / (wave.x * 6.0f)) : 0.0f;
            float3 g = abs(frac(world * 2.0f + 0.5f) - 0.5f); // 0.5 m grid lines on the swept surfaces
            float grid = 1.0f - saturate(min(min(g.x, g.y), g.z) * 24.0f);
            float fade = saturate(1.0f - dist / max(wave.y, 1e-3f));
            float3 ring = float3(0.35f, 0.85f, 1.0f);
            col += ring * fade * (band * band * 0.55f + behind * grid * 0.22f);
        }
    }
    g_out[p] = float4(saturate(col), dst.a);
}
