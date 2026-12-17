#pragma once

// 2.5-B2 extended G-Buffer entry points (terrain blend / parallax / height puddles; PDO writes SV_Depth),
// included at the end of gbuffer.slang (shade_gbuffer<1>, to_legacy).

// Extended surface (gbuffer_surface.slang): terrain blend and parallax, depth from the rasterizer.
[shader("fragment")]
GbufferFragmentOutput fs_main_ext(GbufferVertexOutput input, bool is_front : SV_IsFrontFace) {
    GbufferSurfaceExtra extra;
    return shade_gbuffer<1>(input, is_front, extra);
}

[shader("fragment")]
GbufferLegacyFragmentOutput fs_main_ext_legacy(GbufferVertexOutput input, bool is_front : SV_IsFrontFace) {
    GbufferSurfaceExtra extra;
    return to_legacy(shade_gbuffer<1>(input, is_front, extra));
}

// Extended surface with pixel depth offset: the parallax hit point is written to the depth buffer.
struct GbufferPdoFragmentOutput {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
    float2 velocity : SV_Target3;
    float4 emissive : SV_Target4;
    float depth : SV_Depth;
};

struct GbufferPdoLegacyFragmentOutput {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
    float2 velocity : SV_Target3;
    float depth : SV_Depth;
};

float pdo_depth(GbufferVertexOutput input, bool is_front, float depth_m) {
    float3 n = normalize(input.world_normal) * (((input.winding_sign < 0.0f) == is_front) ? 1.0f : -1.0f);
    return parallax_depth_value(input.world_pos, n, depth_m, input.position.z);
}

[shader("fragment")]
GbufferPdoFragmentOutput fs_main_ext_pdo(GbufferVertexOutput input, bool is_front : SV_IsFrontFace) {
    GbufferSurfaceExtra extra;
    GbufferFragmentOutput full = shade_gbuffer<1>(input, is_front, extra);
    GbufferPdoFragmentOutput output;
    output.albedo = full.albedo;
    output.normal = full.normal;
    output.roughness_metallic = full.roughness_metallic;
    output.velocity = full.velocity;
    output.emissive = full.emissive;
    output.depth = pdo_depth(input, is_front, extra.pixel_depth_m);
    return output;
}

[shader("fragment")]
GbufferPdoLegacyFragmentOutput fs_main_ext_pdo_legacy(GbufferVertexOutput input, bool is_front : SV_IsFrontFace) {
    GbufferSurfaceExtra extra;
    GbufferFragmentOutput full = shade_gbuffer<1>(input, is_front, extra);
    GbufferPdoLegacyFragmentOutput output;
    output.albedo = full.albedo;
    output.normal = full.normal;
    output.roughness_metallic = full.roughness_metallic;
    output.velocity = full.velocity;
    output.depth = pdo_depth(input, is_front, extra.pixel_depth_m);
    return output;
}
