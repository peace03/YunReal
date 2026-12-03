struct ImGuiVertexInput {
    float2 position : POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

struct ImGuiVertexOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};

[[vk::binding(0, 0)]]
cbuffer ImGuiDrawConstants {
    float4x4 ortho_proj;
    float4 clip_rect; // xy: min pixel, zw: max pixel
    uint texture_mode; // 0: RGBA/LDR, 1: depth/single-channel grayscale, 2: normal remap
    float3 _pad;
};

[[vk::binding(1, 0)]]
Texture2D<float4> g_ui_texture;

[[vk::binding(2, 0)]]
SamplerState g_ui_sampler;

[shader("vertex")]
ImGuiVertexOutput vs_main(ImGuiVertexInput input) {
    ImGuiVertexOutput output;
    output.position = mul(ortho_proj, float4(input.position, 0.0f, 1.0f));
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

[shader("fragment")]
float4 fs_main(ImGuiVertexOutput input) : SV_Target0 {
    float4 tex_color = g_ui_texture.Sample(g_ui_sampler, input.uv);
    if (input.position.x < clip_rect.x || input.position.y < clip_rect.y ||
        input.position.x > clip_rect.z || input.position.y > clip_rect.w) {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }

    if (texture_mode == 1u) {
        // Editor depth AOVs come from the Reversed-Z runtime: near = 1 (bright), far/sky = 0 (black).
        float d = saturate(tex_color.r);
        tex_color = float4(d, d, d, 1.0f);
    } else if (texture_mode == 2u) {
        tex_color = float4(saturate(tex_color.rgb * 0.5f + 0.5f), 1.0f);
    }

    return input.color * tex_color;
}
