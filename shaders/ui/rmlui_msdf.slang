// Item 235 (Phase G1-b): RmlUi 6.3 pure yr::rhi shader supporting solid geometry, RGBA textures,
// and multi-channel signed distance field (MSDF) glyphs built by yr::asset::build_msdf_atlas.
// Outputs premultiplied alpha for BlendEquation::Premultiplied.

struct UiVertexInput {
    float2 position : POSITION;
    float4 color : COLOR0; // Rml::ColourbPremultiplied normalized to 0..1
    float2 uv : TEXCOORD0;
};

struct UiVertexOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

[[vk::binding(0, 0)]]
cbuffer UiDrawConstants {
    float4x4 mvp;         // ortho_proj * element_transform
    float4 translation;   // xy: local translation (px), zw: unused
    float4 clip_rect;     // xy: min pixel, zw: max pixel (inclusive)
    float4 msdf_params;   // x: mode (0=solid, 1=rgba, 2=msdf), y: px_range, z: atlas_w, w: atlas_h
};

[[vk::binding(1, 0)]]
Texture2D<float4> g_ui_texture;

[[vk::binding(2, 0)]]
SamplerState g_ui_sampler;

[shader("vertex")]
UiVertexOutput vs_main(UiVertexInput input) {
    UiVertexOutput output;
    float2 pos = input.position + translation.xy;
    output.position = mul(mvp, float4(pos, 0.0f, 1.0f));
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

float median3(float3 v) {
    return max(min(v.x, v.y), min(max(v.x, v.y), v.z));
}

[shader("fragment")]
float4 fs_main(UiVertexOutput input) : SV_Target0 {
    if (input.position.x < clip_rect.x || input.position.y < clip_rect.y ||
        input.position.x > clip_rect.z || input.position.y > clip_rect.w) {
        discard;
    }

    uint mode = uint(msdf_params.x + 0.5f);
    if (mode == 0u) {
        return input.color;
    }

    float4 tex = g_ui_texture.Sample(g_ui_sampler, input.uv);
    if (mode == 1u) {
        return input.color * tex;
    }

    // Mode 2: MSDF glyph rendering using screen-space derivatives for crisp edges at any DPI.
    float sd = median3(tex.rgb) - 0.5f;
    float2 unit_range = float2(msdf_params.y, msdf_params.y) / max(msdf_params.zw, float2(1.0f, 1.0f));
    float2 screen_tex_size = float2(1.0f, 1.0f) / max(fwidth(input.uv), float2(1e-5f, 1e-5f));
    float screen_px_range = max(0.5f * dot(unit_range, screen_tex_size), 1.0f);
    float coverage = saturate(sd * screen_px_range + 0.5f);
    if (coverage <= 0.002f) {
        discard;
    }
    return input.color * coverage;
}
