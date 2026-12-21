#include "terrain_common.slang"
#include "terrain_material.slang"
#include "../common/water_common.slang"
#include "material_layering.slang"
#include "surface_wetness.slang"
#include "surface_detail.slang"

struct TerrainVertexInput {
    float2 grid : TEXCOORD0; // patch vertex (i, j)
};

struct TerrainVertexOutput {
    float4 position : SV_Position;
    float2 local_xz : TEXCOORD0;
    float4 cur_clip : TEXCOORD1;
    float4 prev_clip : TEXCOORD2;
    float3 world_pos : TEXCOORD3;
};

struct TerrainFragmentOutput {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
    float2 velocity : SV_Target3;
    float4 emissive : SV_Target4;
};

struct TerrainLegacyFragmentOutput {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
    float2 velocity : SV_Target3;
};

[shader("vertex")]
TerrainVertexOutput vs_main(TerrainVertexInput input, uint instance_id : SV_InstanceID) {
    TerrainVertexOutput output;
    float2 local_xz = terrain_vertex_local(input.grid, instance_id);
    float3 world_pos = terrain_world_pos(local_xz);
    float4 cur_clip = mul(view_proj, float4(world_pos, 1.0f));
    output.position = cur_clip;
    output.cur_clip = cur_clip;
    // ponytail: static terrain, so motion comes from the camera only (morph motion ignored).
    output.prev_clip = mul(prev_view_proj, float4(world_pos, 1.0f));
    output.local_xz = local_xz;
    output.world_pos = world_pos;
    return output;
}

// Puddle fill signal (surface_wetness.slang): heightmap hollows (the centre below the ring average at
// wet_c.x meters, full at 1 / wet_c.y meters deep), patch noise and the layer micro relief.
float terrain_puddle_fill(float3 world_pos, float2 local_xz, float micro) {
    float2 uv = local_xz / origin_spacing.w;
    float r = max(wet_c.x / origin_spacing.w, 0.5f);
    float hc = terrain_height_bilinear(uv);
    float ring = 0.25f * (terrain_height_bilinear(uv + float2(r, 0.0f)) + terrain_height_bilinear(uv - float2(r, 0.0f)) +
                          terrain_height_bilinear(uv + float2(0.0f, r)) + terrain_height_bilinear(uv - float2(0.0f, r)));
    float hollow = saturate((ring - hc) * wet_c.y);
    float noise = wet_patch_noise(world_pos.xz, wet_a.z);
    // Noise centered on 0.5 (coverage ~ share of flat ground under water), hollows and low micro relief first.
    return saturate(noise + 0.6f * hollow + 0.2f * (0.5f - micro));
}

TerrainFragmentOutput shade_terrain(TerrainVertexOutput input) {
    float3 N = terrain_normal(input.local_xz);
    float layer_curvature = layering_curvature(N, input.world_pos);
    TerrainSurface s = terrain_surface(input.world_pos, input.local_xz, N);
    if (detail1.x > 0.0f) {
        // Item 176 rock detail on cliffs (steeper than the cliff layer threshold).
        float footprint = max(length(ddx(input.world_pos)), length(ddy(input.world_pos)));
        float steep = saturate((material0.z - N.y) * 6.0f);
        // ECR-G16: distance / patch fade (both 0 by default: weight 1, the previous image).
        steep *= rock_detail_fade(input.world_pos, camera_pos.xyz, detail1.z, detail1.w);
        apply_rock_detail(input.world_pos, N, footprint, detail1.x, detail1.y, steep, s.normal, s.albedo, s.roughness);
    }
    // ECR-G09 moss / dust / wetness over the splatted layers (terrain AO is folded into albedo).
    apply_material_layering(layer0, layer1, layer2, layer3, s.normal, layer_curvature, 1.0f, s.albedo, s.roughness);
    apply_shore_wetness(input.world_pos, s.normal, s.albedo, s.roughness, wet0, wet1);
    if (wet_enabled(wet_c)) {
        float footprint = max(length(ddx(input.world_pos)), length(ddy(input.world_pos)));
        float fill = terrain_puddle_fill(input.world_pos, input.local_xz, s.micro);
        apply_surface_wetness(input.world_pos, N, fill, footprint, wet_a, wet_b, wet_c, s.albedo, s.normal, s.roughness,
                              s.metallic);
    }

    // Same velocity convention as gbuffer.slang so TAA reprojects terrain and meshes alike.
    float2 cur_ndc = input.cur_clip.xy / max(abs(input.cur_clip.w), 1e-6f);
    float2 prev_ndc = input.prev_clip.xy / max(abs(input.prev_clip.w), 1e-6f);
    float2 cur_uv = float2(cur_ndc.x * 0.5f + 0.5f, 0.5f - cur_ndc.y * 0.5f) - jitter_inv_res.xy * jitter_inv_res.zw;
    float2 prev_uv = float2(prev_ndc.x * 0.5f + 0.5f, 0.5f - prev_ndc.y * 0.5f);

    TerrainFragmentOutput output;
    output.albedo = float4(saturate(s.albedo), 1.0f);
    output.normal = float4(s.normal, 1.0f);
    output.roughness_metallic = float4(0.0f, clamp(s.roughness, 0.04f, 1.0f), saturate(s.metallic), 1.0f);
    output.velocity = cur_uv - prev_uv;
    output.emissive = float4(0.0f, 0.0f, 0.0f, 1.0f);
    return output;
}

[shader("fragment")]
TerrainFragmentOutput fs_main(TerrainVertexOutput input) {
    return shade_terrain(input);
}

TerrainLegacyFragmentOutput to_legacy(TerrainFragmentOutput full) {
    TerrainLegacyFragmentOutput output;
    output.albedo = full.albedo;
    output.normal = full.normal;
    output.roughness_metallic = full.roughness_metallic;
    output.velocity = full.velocity;
    return output;
}

[shader("fragment")]
TerrainLegacyFragmentOutput fs_main_legacy(TerrainVertexOutput input) {
    return to_legacy(shade_terrain(input));
}

// Rectangle holes, plus the control-map hole bit in the item 213 control variant.
bool terrain_pixel_hole(float2 local_xz) {
#ifdef YR_TERRAIN_CONTROL
    return terrain_in_hole(local_xz) || terrain_control_hole(local_xz);
#else
    return terrain_in_hole(local_xz);
#endif
}

// Hole variants (bound only while the terrain has holes, so the hole-free pipelines keep early-Z).
// The discard comes after shading: the quad's derivatives stay valid at the hole edge.
[shader("fragment")]
TerrainFragmentOutput fs_main_holes(TerrainVertexOutput input) {
    TerrainFragmentOutput output = shade_terrain(input);
    if (terrain_pixel_hole(input.local_xz)) {
        discard;
    }
    return output;
}

[shader("fragment")]
TerrainLegacyFragmentOutput fs_main_legacy_holes(TerrainVertexOutput input) {
    TerrainFragmentOutput output = shade_terrain(input);
    if (terrain_pixel_hole(input.local_xz)) {
        discard;
    }
    return to_legacy(output);
}
