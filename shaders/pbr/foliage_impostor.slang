// ECR-G03 octahedral impostor LOD: a camera-facing quad per instance samples the 8x8 baked view
// atlas. The three cells around the view direction are picked per pixel with probability equal to
// their barycentric weight (TAA resolves the blend), each re-projected onto its own cell plane.
#include "foliage_common.slang"
#include "foliage_surface.slang"

[[vk::binding(4, 0)]] Texture2D<float4> g_impostor_albedo;
[[vk::binding(5, 0)]] Texture2D<float4> g_impostor_normal;
[[vk::binding(7, 0)]] SamplerState g_impostor_sampler;

struct ImpostorVaryings {
    float4 position : SV_Position;
    float4 cur_clip : TEXCOORD0;
    float4 prev_clip : TEXCOORD1;
    float4 local01 : TEXCOORD2; // cell-plane coordinates for cells 0 and 1
    float2 local2 : TEXCOORD3;
    nointerpolation uint3 cells : TEXCOORD4; // x + y * 8
    nointerpolation float3 weights : TEXCOORD5;
    nointerpolation float2 fades : TEXCOORD6;
    nointerpolation float yaw : TEXCOORD7;
};

struct ImpostorTargets {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
    float2 velocity : SV_Target3;
    float4 emissive : SV_Target4;
};

struct ImpostorLegacyTargets {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
    float2 velocity : SV_Target3;
};

float2 cell_plane(float3 q, float3 v, uint2 cell) {
    float3 d = foliage_impostor_cell_direction(cell);
    float3 right;
    float3 up;
    foliage_impostor_basis(d, right, up);
    float3 p = q - v * (dot(q, d) / max(dot(v, d), 0.1f)); // along the view ray onto the cell plane
    return float2(dot(p, right), dot(p, up));
}

// Billboard of one instance facing object-space direction `dir` (toward the viewer or the sun):
// the unit-radius corner `q` and the three view cells around `dir` with their barycentric weights
// and cell-plane coordinates.
struct ImpostorCorner {
    float3 q;
    uint3 cells;
    float3 weights;
    float2 l[3];
};

ImpostorCorner impostor_corner(float3 dir, uint vertex_id) {
    float3 v = float3(dir.x, max(dir.y, 0.0f), dir.z);
    v = dot(v, v) > 1e-8f ? normalize(v) : float3(0.0f, 1.0f, 0.0f);
    float3 right;
    float3 up;
    foliage_impostor_basis(v, right, up);
    float2 corner = float2((vertex_id == 1u || vertex_id == 2u) ? 1.0f : -1.0f, vertex_id >= 2u ? 1.0f : -1.0f);
    ImpostorCorner o;
    o.q = right * corner.x + up * corner.y; // unit-radius object space

    float2 g = foliage_hemi_oct_encode(v) * float(kImpostorGrid) - 0.5f;
    float2 b = floor(g);
    float2 f = g - b;
    int2 c0 = int2(b);
    int2 c[3];
    if (f.x + f.y < 1.0f) {
        c[0] = c0;
        c[1] = c0 + int2(1, 0);
        c[2] = c0 + int2(0, 1);
        o.weights = float3(1.0f - f.x - f.y, f.x, f.y);
    } else {
        c[0] = c0 + int2(1, 1);
        c[1] = c0 + int2(0, 1);
        c[2] = c0 + int2(1, 0);
        o.weights = float3(f.x + f.y - 1.0f, 1.0f - f.x, 1.0f - f.y);
    }
    for (uint k = 0u; k < 3u; ++k) {
        uint2 cell = uint2(clamp(c[k], int2(0, 0), int2(int(kImpostorGrid) - 1, int(kImpostorGrid) - 1)));
        o.cells[k] = cell.x + cell.y * kImpostorGrid;
        o.l[k] = cell_plane(o.q, v, cell);
    }
    return o;
}

float2 impostor_cell_uv(uint cell, float2 l) {
    return (float2(cell % kImpostorGrid, cell / kImpostorGrid) + 0.5f + float2(0.5f, -0.5f) * l) /
           float(kImpostorGrid);
}

// Atlas LOD of the explicit gradients (SampleGrad picks the same level).
float impostor_mip(float2 grad_x, float2 grad_y) {
    uint w;
    uint h;
    uint levels;
    g_impostor_albedo.GetDimensions(0u, w, h, levels);
    float2 dx = grad_x * float2(w, h);
    float2 dy = grad_y * float2(w, h);
    float rho2 = max(dot(dx, dx), dot(dy, dy));
    return clamp(0.5f * log2(max(rho2, 1e-8f)), 0.0f, float(max(levels, 1u) - 1u));
}

[shader("vertex")]
ImpostorVaryings vs_main(uint vertex_id : SV_VulkanVertexID, uint instance_id : SV_InstanceID) {
    FoliageInstance inst = foliage_instance(instance_id);
    float radius = species1.w * inst.scale;
    float3 center = inst.position + foliage_rotate_yaw(species1.xyz * inst.scale, inst.yaw);
    ImpostorCorner c = impostor_corner(foliage_rotate_yaw(camera_pos.xyz - center, -inst.yaw), vertex_id);
    ImpostorVaryings o;
    float3 world = center + foliage_rotate_yaw(c.q * radius, inst.yaw);
    o.cur_clip = mul(view_proj, float4(world, 1.0f));
    o.prev_clip = mul(prev_view_proj, float4(world, 1.0f));
    o.position = o.cur_clip;
    o.local01 = float4(c.l[0], c.l[1]);
    o.local2 = c.l[2];
    o.cells = c.cells;
    o.weights = c.weights;
    o.fades = foliage_lod_fades(distance(camera_pos.xyz, inst.position));
    o.yaw = inst.yaw;
    return o;
}

ImpostorTargets shade_impostor(ImpostorVaryings input) {
    if (!foliage_dither_keep(input.fades, input.position.xy)) {
        discard;
    }
    // Gradients from cell 0 for all picks: the per-pixel cell choice must not break mip selection.
    float2 grad_x = ddx(input.local01.xy) * float2(0.5f, -0.5f) / float(kImpostorGrid);
    float2 grad_y = ddy(input.local01.xy) * float2(0.5f, -0.5f) / float(kImpostorGrid);
    float n = foliage_noise(input.position.xy, 17.0f); // decorrelated from the LOD dither
    uint k = n < input.weights.x ? 0u : (n < input.weights.x + input.weights.y ? 1u : 2u);
    float2 l = k == 0u ? input.local01.xy : (k == 1u ? input.local01.zw : input.local2);
    if (any(abs(l) > 1.0f)) {
        discard;
    }
    float2 uv = impostor_cell_uv(input.cells[k], l);
    float4 albedo = g_impostor_albedo.SampleGrad(g_impostor_sampler, uv, grad_x, grad_y);
    if (foliage_impostor_alpha_clip(albedo.a, input.position.xy, impostor_mip(grad_x, grad_y))) {
        discard;
    }
    float4 nt = g_impostor_normal.SampleGrad(g_impostor_sampler, uv, grad_x, grad_y);
    float3 N = foliage_rotate_yaw(nt.xyz * 2.0f - 1.0f, input.yaw);
    N = dot(N, N) > 1e-8f ? normalize(N) : float3(0.0f, 1.0f, 0.0f);
    ImpostorTargets o;
    o.albedo = float4(saturate(base_color.rgb * albedo.rgb), 1.0f);
    o.normal = float4(N, 1.0f);
    o.roughness_metallic = float4(0.0f, clamp(pbr_params.y, 0.04f, 1.0f), saturate(pbr_params.x),
                                  foliage_translucency_alpha(lod_params.w, nt.w));
    o.velocity = foliage_velocity(input.cur_clip, input.prev_clip);
    o.emissive = float4(0.0f, 0.0f, 0.0f, 1.0f);
    return o;
}

[shader("fragment")]
ImpostorTargets fs_main(ImpostorVaryings input) {
    return shade_impostor(input);
}

[shader("fragment")]
ImpostorLegacyTargets fs_main_legacy(ImpostorVaryings input) {
    ImpostorTargets full = shade_impostor(input);
    ImpostorLegacyTargets o;
    o.albedo = full.albedo;
    o.normal = full.normal;
    o.roughness_metallic = full.roughness_metallic;
    o.velocity = full.velocity;
    return o;
}

// ---- CSM casters ---------------------------------------------------------------------------
// The same atlas on a billboard facing the sun (frame light_dir), pushed back along the light so
// the camera-facing impostor of the same plant is not cut in half by its own shadow plane. The
// push grows linearly with the height above the plant base (kShadowPush * radius at the bounds
// center, 0 at the base), so it never sinks the caster under the ground the plant stands on: a
// ground point at the base height sees the caster at s0 / (1 + a * L.y) > 0 along the light
// instead of s0 - push (< 0 next to the trunk with a low sun). The projection onto the ground is
// unchanged (every point moves along the light). The three cells are blended deterministically
// (no temporal resolve here) and the LOD dither fades it in exactly where the LOD1 mesh casters
// fade out.
static const float kShadowPush = 0.6f;

struct ImpostorShadowVaryings {
    float4 position : SV_Position;
    float4 local01 : TEXCOORD0;
    float2 local2 : TEXCOORD1;
    nointerpolation uint3 cells : TEXCOORD2;
    nointerpolation float3 weights : TEXCOORD3;
    nointerpolation float2 fades : TEXCOORD4;
};

[shader("vertex")]
ImpostorShadowVaryings vs_shadow(uint vertex_id : SV_VulkanVertexID, uint instance_id : SV_InstanceID) {
    FoliageInstance inst = foliage_instance(instance_id);
    float radius = species1.w * inst.scale;
    float3 center = inst.position + foliage_rotate_yaw(species1.xyz * inst.scale, inst.yaw);
    ImpostorCorner c = impostor_corner(foliage_rotate_yaw(light_dir.xyz, -inst.yaw), vertex_id);
    float3 world = center + foliage_rotate_yaw(c.q * radius, inst.yaw);
    // Push per meter above the base (linear: exact across the quad); a tall-bounds floor of 0.5 R
    // keeps low, wide plants from tilting the caster to the light.
    float slope = kShadowPush * radius / max(center.y - inst.position.y, 0.5f * radius);
    world -= light_dir.xyz * (slope * (world.y - inst.position.y));
    ImpostorShadowVaryings o;
    o.position = mul(view_proj, float4(world, 1.0f));
    o.local01 = float4(c.l[0], c.l[1]);
    o.local2 = c.l[2];
    o.cells = c.cells;
    o.weights = c.weights;
    o.fades = foliage_lod_fades(distance(camera_pos.xyz, inst.position));
    return o;
}

[shader("fragment")]
void fs_shadow(ImpostorShadowVaryings input) {
    if (!foliage_dither_keep(input.fades, input.position.xy)) {
        discard;
    }
    float2 grad_x = ddx(input.local01.xy) * float2(0.5f, -0.5f) / float(kImpostorGrid);
    float2 grad_y = ddy(input.local01.xy) * float2(0.5f, -0.5f) / float(kImpostorGrid);
    float alpha = 0.0f;
    for (uint k = 0u; k < 3u; ++k) {
        float2 l = k == 0u ? input.local01.xy : (k == 1u ? input.local01.zw : input.local2);
        if (all(abs(l) <= 1.0f)) {
            alpha += input.weights[k] *
                     g_impostor_albedo.SampleGrad(g_impostor_sampler, impostor_cell_uv(input.cells[k], l), grad_x, grad_y).a;
        }
    }
    if (foliage_impostor_alpha_clip(alpha, input.position.xy, impostor_mip(grad_x, grad_y))) {
        discard;
    }
}
