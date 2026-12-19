// ECR-G09 deferred decals: one unit box per decal, drawn by its far faces (front faces culled, no
// depth test) so it still covers the screen when the camera is inside the box. Each pixel
// reconstructs the G-Buffer surface from depth and keeps it only inside the box's local
// [-0.5, 0.5]^3. Blending (SrcAlpha / InvSrcAlpha) plus per-target write masks touch albedo.rgb,
// normal.xyz and roughness_metallic.g only.
#include "../common/depth.slang"
#include "../common/normal_map.slang"
#include "../common/proc_noise.slang"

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
    float4 proc;            // item 176: x procedural kind (0 = texture / flat), y pattern scale (m), z seed
    float4 uv_rect;         // item 176 trim sheet: texture sub-rectangle (u0, v0, u1, v1)
    float4 stain;           // ECR-G18: rgb stain albedo, a mix toward it for procedural kinds (0 = off)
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

// Item 176 procedural decal kinds (no texture needed; AI places them with scene.add_decals):
// 1 crack, 2 water stain, 3 moss, 4 grime. `plane_m` = position on the decal plane in meters.
// The albedo target blends lerp(dst, src, a): the darkening kinds (crack, stain, grime) write a near-black
// tint so the blend is a multiplicative darkening dst * (1 - a) that keeps the surface's own texture.
struct ProcDecal {
    float3 albedo;
    float mask;
    float height;        // bump height (m)
    float roughness;
    float roughness_share;
};

ProcDecal proc_decal(uint kind, float3 local, float2 plane_m, float3 world, float scale_m, uint seed) {
    ProcDecal r;
    float2 q = plane_m / scale_m;
    // Irregular outline instead of the box's square: noisy radial falloff.
    float outline_noise = pn_value3(float3(q * 1.3f, 0.5f), seed + 41u);
    float radial = length(local.xz * 2.0f);
    float shape = saturate((1.0f - radial) * 3.0f + (outline_noise - 0.5f) * 1.6f);
    r.albedo = float3(1.0f, 1.0f, 1.0f);
    r.height = 0.0f;
    r.roughness = 0.5f;
    r.roughness_share = 0.0f;
    if (kind == 1u) {
        // Crack: branching fracture lines (Voronoi borders), wider at the centre.
        float2 vor = pn_voronoi_edge(q * 1.6f + (pn_value3(float3(q * 3.0f, 1.0f), seed) - 0.5f) * 0.3f, seed + 3u);
        float width = 0.04f * (0.4f + shape);
        float line = 1.0f - saturate(vor.x / width);
        float branch = saturate(pn_value3(float3(q * 0.9f, 2.0f), seed + 5u) * 2.0f - 0.35f);
        float c = line * branch;
        r.albedo = float3(0.02f, 0.018f, 0.016f);
        r.mask = saturate(c * 1.5f) * shape * 0.85f;
        r.height = -0.006f * c * scale_m;
        r.roughness = 0.95f;
        r.roughness_share = 0.6f;
    } else if (kind == 2u) {
        // Water stain: vertical runs from a soaked top edge, ragged ends, slightly darker and glossier.
        float runs = pn_value3(float3(q.x * 4.5f, world.y / scale_m * 0.25f, 3.0f), seed + 7u);
        float down = saturate(0.5f - local.z); // decal plane v: 0 at the top edge (+Z) .. 1 at the bottom
        float run_len = pn_value3(float3(q.x * 2.0f, 0.0f, 4.0f), seed + 9u);
        float s = saturate(runs * 1.8f - 0.55f) * saturate((run_len * 1.2f + 0.2f - down) * 4.0f);
        s = max(s, saturate(0.25f - down) * 4.0f * saturate(outline_noise * 1.5f - 0.2f)); // soaked band
        r.albedo = float3(0.05f, 0.045f, 0.035f);
        r.mask = 0.45f * s * saturate((1.0f - abs(local.x) * 2.0f) * 4.0f);
        r.roughness = 0.35f;
        r.roughness_share = 0.5f;
    } else if (kind == 3u) {
        // Moss: clumpy patches with fine fuzzy relief.
        float clump = pn_fbm2(float3(q * 2.2f, 5.0f), seed + 11u);
        float m = saturate((clump - 0.5f) * 5.0f) * shape;
        float fuzz = pn_value3(float3(plane_m * 60.0f, 6.0f), seed + 13u);
        float tone = pn_value3(float3(q * 5.0f, 7.0f), seed + 15u);
        r.albedo = lerp(float3(0.07f, 0.1f, 0.03f), float3(0.15f, 0.19f, 0.05f), tone) * lerp(0.7f, 1.1f, fuzz);
        r.mask = m;
        r.height = (fuzz * 0.003f + m * 0.006f);
        r.roughness = 0.9f;
        r.roughness_share = 1.0f;
    } else {
        // Grime: low-frequency dirt blotches, heavier toward the lower edge (runoff, splash).
        float g = pn_fbm2(float3(q * 1.5f, 8.0f), seed + 17u);
        float low = saturate(0.5f - local.z); // toward the bottom of the plane
        float d = saturate((g - 0.35f) * 2.5f) * lerp(0.45f, 1.0f, low) * shape;
        r.albedo = float3(0.06f, 0.05f, 0.04f);
        r.mask = 0.6f * saturate(d * 1.4f);
        r.roughness = 0.85f;
        r.roughness_share = 0.7f;
    }
    return r;
}

[shader("fragment")]
DecalFragmentOutput fs_main(DecalVertexOutput input) {
    int2 pixel = int2(input.position.xy);
    float depth = g_depth_tex.Load(int3(pixel, 0));
    float2 uv_screen = input.position.xy * inv_resolution.xy;
    float3 world = reconstruct_world(uv_screen, depth);
    float3 local = mul(inv_model, float4(world, 1.0f)).xyz;
    float2 uv = float2(local.x + 0.5f, 0.5f - local.z);
    uv = lerp(uv_rect.xy, uv_rect.zw, uv);
    // Item 176 procedural kinds: pattern on the decal plane in meters, evaluated in uniform control
    // flow (before any discard) so the bump can use screen derivatives.
    ProcDecal pd = (ProcDecal)0;
    pd.mask = 1.0f;
    uint kind = uint(proc.x + 0.5f);
    if (kind != 0u) {
        float2 box_m = float2(length(mul((float3x3)model, float3(1.0f, 0.0f, 0.0f))),
                              length(mul((float3x3)model, float3(0.0f, 0.0f, 1.0f))));
        pd = proc_decal(kind, local, local.xz * box_m, world, max(proc.y, 1e-3f), uint(proc.z));
        if (stain.a > 0.0f) {
            pd.albedo = lerp(pd.albedo, stain.rgb, stain.a); // ECR-G18: visible on dark stone
        }
    }
    float h_dx = ddx(pd.height);
    float h_dy = ddy(pd.height);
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
    if (kind != 0u) {
        tex = float4(pd.albedo * tex.rgb, pd.mask * tex.a);
    }
    float mask = opacity * tex.a;
    if (kind == 3u) {
        mask *= saturate(surf_n.y * 1.2f + 0.4f); // moss gathers on the tops and upper flanks
    }

    DecalFragmentOutput output;
    output.albedo = float4(saturate(tex.rgb * color.rgb), mask * saturate(strengths.x));

    float normal_alpha = 0.0f;
    float3 n_out = surf_n;
    if (kind != 0u && flags.y < 0.5f) {
        // Bump from the procedural height via screen derivatives (surface gradient).
        float3 r1 = cross(dpdy, surf_n);
        float3 r2 = cross(surf_n, dpdx);
        float det = dot(dpdx, r1);
        float3 bumped = normalize(abs(det) * surf_n - sign(det) * (h_dx * r1 + h_dy * r2));
        if (all(isfinite(bumped)) && abs(det) > 1e-12f) {
            n_out = bumped;
            normal_alpha = mask * saturate(strengths.y);
        }
    }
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
    float rough = kind != 0u ? pd.roughness : saturate(strengths.z);
    float rough_alpha = kind != 0u ? mask * pd.roughness_share : mask * saturate(strengths.w);
    output.roughness_metallic = float4(0.0f, rough, 0.0f, rough_alpha);
    return output;
}
