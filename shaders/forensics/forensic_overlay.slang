// Item 205 (Phase D1-c) 3D analysis overlay, after tone mapping on final_ldr. Every element is a
// screen-space quad prepared on the CPU (projected with the unjittered camera, near-plane clipped):
//   kind 0  MSDF glyph       a = pixel rect, b = atlas uv rect
//   kind 1  label panel      a = pixel rect, b.x = border width (px)
//   kind 2  trajectory / leader segment  a = (x0, y0, x1, y1) px, b = (1/z0, 1/z1, width px, dash px)
// Segments are depth-tested against the scene in the shader: hidden parts turn dashed and dimmer.
#include "../common/depth.slang"

[[vk::binding(0, 0)]]
cbuffer OverlayFrame {
    float4 screen;  // x width, y height, z 1/width, w 1/height
    float4 proj_z;  // x P[2][2], y P[3][2] (view z -> clip z), z atlas px range, w atlas cell height px
};

struct OverlayQuad {
    float4 a;
    float4 b;
    float4 color;
    uint4 meta; // x kind
};

[[vk::binding(1, 0)]]
StructuredBuffer<OverlayQuad> g_quads;
[[vk::binding(2, 0)]]
Texture2D<float4> g_atlas;
[[vk::binding(3, 0)]]
SamplerState g_linear;
[[vk::binding(4, 0)]]
Texture2D<float> g_scene_depth;

struct OverlayVaryings {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;      // glyph: atlas uv; panel: 0..1; segment: (along 0..1, across -1..1)
    nointerpolation uint quad : TEXCOORD1;
};

[shader("vertex")]
OverlayVaryings vs_main(uint vertex_id : SV_VulkanVertexID) {
    uint q = vertex_id / 6u;
    uint c = vertex_id % 6u;
    uint corner = c < 3u ? c : (c == 3u ? 2u : (c == 4u ? 1u : 3u));
    float2 k = float2(float(corner & 1u), float(corner >> 1u));
    OverlayQuad quad = g_quads[q];
    float2 px;
    OverlayVaryings o;
    if (quad.meta.x == 2u) {
        float2 p0 = quad.a.xy;
        float2 p1 = quad.a.zw;
        float2 d = p1 - p0;
        float len = max(length(d), 1e-3f);
        float2 dir = d / len;
        float2 nrm = float2(-dir.y, dir.x);
        float half_w = quad.b.z * 0.5f + 1.0f; // +1 px for the anti-aliased edge
        px = lerp(p0, p1, k.x) + nrm * (k.y * 2.0f - 1.0f) * half_w + dir * (k.x * 2.0f - 1.0f) * 1.0f;
        o.uv = float2(k.x, k.y * 2.0f - 1.0f);
    } else {
        px = lerp(quad.a.xy, quad.a.zw, k);
        o.uv = quad.meta.x == 0u ? lerp(quad.b.xy, quad.b.zw, k) : k;
    }
    o.position = float4(px.x * screen.z * 2.0f - 1.0f, 1.0f - px.y * screen.w * 2.0f, 0.5f, 1.0f);
    o.quad = q;
    return o;
}

float median3(float3 v) {
    return max(min(v.x, v.y), min(max(v.x, v.y), v.z));
}

[shader("fragment")]
float4 fs_main(OverlayVaryings input) : SV_Target0 {
    OverlayQuad quad = g_quads[input.quad];
    float4 col = quad.color;
    if (quad.meta.x == 0u) {
        float3 msd = g_atlas.SampleLevel(g_linear, input.uv, 0.0f).rgb;
        float glyph_px = quad.a.w - quad.a.y; // on-screen cell height
        float atlas_px = proj_z.w;            // atlas cell height
        float range = proj_z.z * max(glyph_px / max(atlas_px, 1.0f), 0.25f);
        float sd = (median3(msd) - 0.5f) * range;
        col.a *= saturate(sd + 0.5f);
    } else if (quad.meta.x == 1u) {
        float2 size = quad.a.zw - quad.a.xy;
        float2 px = input.uv * size;
        float border = quad.b.x;
        bool edge = px.x < border || px.y < border || px.x > size.x - border || px.y > size.y - border;
        bool corner_tick = (px.x < 10.0f || px.x > size.x - 10.0f) && edge;
        col.a *= edge ? (corner_tick ? 1.0f : 0.55f) : 1.0f;
        if (!edge) {
            col.rgb = quad.b.yzw; // panel fill colour
        }
    } else {
        float across = abs(input.uv.y) * (quad.b.z * 0.5f + 1.0f);
        col.a *= saturate(quad.b.z * 0.5f + 0.5f - across);
        float inv_z = lerp(quad.b.x, quad.b.y, input.uv.x); // 1/z is linear in screen space
        float z = 1.0f / max(inv_z, 1e-6f);
        float depth = (proj_z.x * -z + proj_z.y) / z;
        float scene = g_scene_depth.Load(int3(int2(input.position.xy), 0));
        bool hidden = !is_far_depth(scene) && depth < scene * 0.985f;
        if (hidden) {
            float along = input.uv.x * length(quad.a.zw - quad.a.xy);
            if (frac(along / max(quad.b.w, 2.0f)) > 0.5f) {
                discard;
            }
            col.a *= 0.45f;
        }
    }
    if (col.a <= 0.002f) {
        discard;
    }
    return col;
}
