#include "particle_common.slang"

[[vk::binding(0, 0)]]
cbuffer RenderConstants {
    float4x4 view_proj;
    float4 cam_right;
    float4 cam_up;
};

[[vk::binding(1, 0)]]
ByteAddressBuffer g_particles;

[[vk::binding(2, 0)]]
ByteAddressBuffer g_alive;

struct VsOut {
    float4 position : SV_Position;
    float4 color : TEXCOORD0;
    float2 uv : TEXCOORD1;
};

// Camera-facing quad. The index buffer holds 6 indices per quad slot (4q + {0,1,2,2,1,3}), so
// quad = vertex_id / 4 is the alive-list slot and vertex_id % 4 the corner (no instancing needed).
[shader("vertex")]
VsOut vs_main(uint vertex_id : SV_VulkanVertexID) {
    uint index = g_alive.Load((vertex_id >> 2u) * 4);
    Particle p = load_particle(g_particles, index);
    uint c = vertex_id & 3u;
    float2 corner = float2(float(c & 1u) * 2.0f - 1.0f, float(c >> 1u) * 2.0f - 1.0f);
    float3 world = p.position + (cam_right.xyz * corner.x + cam_up.xyz * corner.y) * p.size;

    float fade = saturate(p.life / max(p.max_life, 1e-4f));
    VsOut o;
    o.position = mul(view_proj, float4(world, 1.0f));
    o.color = float4(p.color.rgb, p.color.a * fade);
    o.uv = corner;
    return o;
}

[shader("fragment")]
float4 fs_main(VsOut i) : SV_Target {
    float soft = saturate(1.0f - dot(i.uv, i.uv)); // round soft sprite, zero outside the unit circle
    return float4(i.color.rgb, i.color.a * soft);
}
