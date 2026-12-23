// Phase G2-a: Screen-space expanded 3D debug line renderer (TriangleList, 6 vertices per segment).
// Supports crisp configurable pixel width without requiring Vulkan wideLines, clip-space near
// clipping, and hardware reversed-Z depth testing (CompareOp::GreaterOrEqual) or X-ray mode.

struct DebugLineGpu {
    float3 p0;
    uint color0;
    float3 p1;
    uint color1;
};

[[vk::binding(0, 0)]]
cbuffer DebugLineConstants {
    float4x4 view_proj;
    float2 viewport_size;
    float line_width_px;
    float depth_bias;
    uint line_offset;
    uint3 _pad;
};

[[vk::binding(1, 0)]]
StructuredBuffer<DebugLineGpu> g_lines;

struct VsOut {
    float4 position : SV_Position;
    float4 color : COLOR0;
};

float4 unpack_rgba8(uint packed) {
    float r = float((packed >> 24u) & 0xFFu) / 255.0f;
    float g = float((packed >> 16u) & 0xFFu) / 255.0f;
    float b = float((packed >> 8u) & 0xFFu) / 255.0f;
    float a = float(packed & 0xFFu) / 255.0f;
    return float4(r, g, b, a);
}

[shader("vertex")]
VsOut vs_main(uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID) {
    DebugLineGpu seg = g_lines[line_offset + instance_id];

    float4 c0 = mul(view_proj, float4(seg.p0, 1.0f));
    float4 c1 = mul(view_proj, float4(seg.p1, 1.0f));
    float4 col0 = unpack_rgba8(seg.color0);
    float4 col1 = unpack_rgba8(seg.color1);

    const float near_w = 0.01f;
    VsOut out_v;
    if (c0.w <= near_w && c1.w <= near_w) {
        out_v.position = float4(2.0f, 2.0f, 0.0f, 1.0f);
        out_v.color = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return out_v;
    }
    if (c0.w < near_w) {
        float t = (near_w - c0.w) / max(1e-6f, c1.w - c0.w);
        c0 = lerp(c0, c1, t);
        col0 = lerp(col0, col1, t);
    } else if (c1.w < near_w) {
        float t = (near_w - c1.w) / max(1e-6f, c0.w - c1.w);
        c1 = lerp(c1, c0, t);
        col1 = lerp(col1, col0, t);
    }

    // Two triangles forming a quad: (0,1,2), (2,1,3).
    // end_bit: 0 -> p0, 1 -> p1. side_sign: -1 or +1.
    static const uint kEndBits[6] = { 0u, 1u, 0u, 0u, 1u, 1u };
    static const float kSideSigns[6] = { -1.0f, -1.0f, 1.0f, 1.0f, -1.0f, 1.0f };

    uint end_bit = kEndBits[vertex_id % 6u];
    float side = kSideSigns[vertex_id % 6u];

    float2 vp = max(viewport_size, float2(1.0f, 1.0f));
    float2 ndc0 = c0.xy / c0.w;
    float2 ndc1 = c1.xy / c1.w;
    float2 scr0 = ndc0 * 0.5f * vp;
    float2 scr1 = ndc1 * 0.5f * vp;
    float2 dir = scr1 - scr0;
    float len = length(dir);
    float2 perp = (len > 1e-4f) ? float2(-dir.y, dir.x) / len : float2(0.0f, 1.0f);

    float4 clip = (end_bit == 0u) ? c0 : c1;
    float2 px_offset = perp * (side * max(line_width_px, 1.0f) * 0.5f);
    clip.xy += (px_offset * 2.0f / vp) * clip.w;
    // Slight reversed-Z bias toward camera so coplanar lines do not Z-fight with surfaces.
    clip.z = min(clip.w, clip.z + depth_bias * clip.w);

    out_v.position = clip;
    out_v.color = (end_bit == 0u) ? col0 : col1;
    return out_v;
}

[shader("fragment")]
float4 fs_main(VsOut input) : SV_Target0 {
    return input.color;
}
