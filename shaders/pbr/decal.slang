// ECR-G09 deferred decals: one unit box per decal, drawn by its far faces (front faces culled, no
// depth test) so it still covers the screen when the camera is inside the box. Each pixel
// reconstructs the G-Buffer surface from depth and keeps it only inside the box's local
// [-0.5, 0.5]^3. Blending (SrcAlpha / InvSrcAlpha) plus per-target write masks touch albedo.rgb,
// normal.xyz and roughness_metallic.g only.
#include "../common/depth.slang"
#include "../common/normal_map.slang"

[[vk::binding(0, 0)]]
cbuffer DecalFrameConstants {
    float4x4 view_proj;
    float4x4 inv_view_proj;
    float4 camera_pos;     // xyz: camera world position
    float4 inv_resolution; // xy: 1 / render size
};

[[vk::binding(1, 0)]]
cbuffer DecalConstants {
    float4x4 model;
    float4x4 inv_model;
    float4 color;           // rgb tint, a opacity
    float4 strengths;       // x albedo, y normal, z roughness value, w roughness strength
    float4 fade;            // x cos(angle_fade), y cos(angle_fade - 10 deg), z fade distance (0 = off)
    float4 flags;           // x has albedo texture, y has normal texture, z normal texture is BC5
};

[[vk::binding(2, 0)]]
Texture2D<float> g_depth_tex;

[[vk::binding(3, 0)]]
Texture2D<float4> g_decal_albedo;

[[vk::binding(4, 0)]]
Texture2D<float4> g_decal_normal;

[[vk::binding(5, 0)]]
SamplerState g_decal_sampler;

struct DecalVertexOutput {
    float4 position : SV_Position;
};

struct DecalFragmentOutput {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
};

[shader("vertex")]
DecalVertexOutput vs_main(float3 position : POSITION) {
    DecalVertexOutput output;
    output.position = mul(view_proj, mul(model, float4(position, 1.0f)));
    return output;
}

float3 reconstruct_world(float2 uv, float depth) {
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 world_h = mul(inv_view_proj, float4(ndc, depth, 1.0f));
    return world_h.xyz / max(abs(world_h.w), 1e-6f);
}

[shader("fragment")]
DecalFragmentOutput fs_main(DecalVertexOutput input) {
    int2 pixel = int2(input.position.xy);
    float depth = g_depth_tex.Load(int3(pixel, 0));
    float2 uv_screen = input.position.xy * inv_resolution.xy;
    float3 world = reconstruct_world(uv_screen, depth);
    float3 local = mul(inv_model, float4(world, 1.0f)).xyz;
    float2 uv = float2(local.x + 0.5f, 0.5f - local.z);
    // Derivatives (surface normal, texture LOD) are taken before any discard: quad neighbours
    // stop contributing once they are killed.
    float3 dpdx = ddx(world);
    float3 dpdy = ddy(world);
    float2 duvdx = ddx(uv);
    float2 duvdy = ddy(uv);
    if (is_far_depth(depth) || any(abs(local) > 0.5f)) {
        discard;
    }

    // Surface normal from the depth buffer (the G-Buffer normal is a render target of this pass).
    float3 surf_n = cross(dpdy, dpdx);
    float surf_len = length(surf_n);
    surf_n = surf_len > 1e-12f ? surf_n / surf_len : float3(0.0f, 1.0f, 0.0f);
    float3 to_cam = camera_pos.xyz - world;
    if (dot(surf_n, to_cam) < 0.0f) {
        surf_n = -surf_n; // face the camera whatever the screen derivative orientation
    }

    // Projection axis: the box's local +Y in world space (surfaces facing it receive the decal).
    float3 axis_y = normalize(mul((float3x3)model, float3(0.0f, 1.0f, 0.0f)));
    float3 axis_x = normalize(mul((float3x3)model, float3(1.0f, 0.0f, 0.0f)));
    float cos_a = dot(surf_n, axis_y);
    float angle_fade = saturate((cos_a - fade.x) / max(fade.y - fade.x, 1e-4f));
    float dist_fade = 1.0f;
    if (fade.z > 0.0f) {
        float dist = length(to_cam);
        dist_fade = 1.0f - saturate((dist - 0.8f * fade.z) / (0.2f * fade.z));
    }
    // Soften the last 5% toward the box's projection ends so cut-offs are not hard lines.
    float edge_fade = saturate((0.5f - abs(local.y)) * 20.0f);
    float opacity = saturate(color.a) * angle_fade * dist_fade * edge_fade;
    if (opacity <= 0.0f) {
        discard;
    }

    float4 tex = flags.x > 0.5f ? g_decal_albedo.SampleGrad(g_decal_sampler, uv, duvdx, duvdy)
                                : float4(1.0f, 1.0f, 1.0f, 1.0f);
    float mask = opacity * tex.a;

    DecalFragmentOutput output;
    output.albedo = float4(saturate(tex.rgb * color.rgb), mask * saturate(strengths.x));

    float normal_alpha = 0.0f;
    float3 n_out = surf_n;
    if (flags.y > 0.5f) {
        float3 ts = decode_normal_map(g_decal_normal.SampleGrad(g_decal_sampler, uv, duvdx, duvdy), flags.z > 0.5f);
        float3 t = axis_x - surf_n * dot(axis_x, surf_n);
        float t_len = length(t);
        t = t_len > 1e-5f ? t / t_len : float3(1.0f, 0.0f, 0.0f);
        float3 b = cross(surf_n, t);
        float3 mapped = normalize(t * ts.x + b * ts.y + surf_n * ts.z);
        if (all(isfinite(mapped))) {
            n_out = mapped;
            normal_alpha = mask * saturate(strengths.y);
        }
    }
    output.normal = float4(n_out, normal_alpha);
    output.roughness_metallic = float4(0.0f, saturate(strengths.z), 0.0f, mask * saturate(strengths.w));
    return output;
}
