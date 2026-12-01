struct ShadowVertexInput {
    float3 position : POSITION;
};

struct ShadowVertexOutput {
    float4 position : SV_Position;
};

[[vk::binding(0, 0)]]
cbuffer ShadowDrawConstants {
    float4x4 light_view_proj;
    float4x4 model;
    float4 mask_params; // x: alpha cutoff, y: base color alpha factor (alpha-tested draws only)
};

[[vk::binding(1, 0)]]
Texture2D<float4> g_mask_albedo_tex;

[[vk::binding(2, 0)]]
SamplerState g_mask_sampler;

struct ShadowMaskVertexInput {
    float3 position : POSITION;
    float2 uv0 : TEXCOORD0;
};

struct ShadowMaskVertexOutput {
    float4 position : SV_Position;
    float2 uv0 : TEXCOORD0;
};

[shader("vertex")]
ShadowVertexOutput vs_main(ShadowVertexInput input) {
    ShadowVertexOutput output;
    float4 world_pos = mul(model, float4(input.position, 1.0f));
    output.position = mul(light_view_proj, world_pos);
    return output;
}

[shader("fragment")]
void fs_main() {
}

// Alpha-tested casters (glTF MASK: foliage, chains) must cut their shadow like the G-Buffer cuts
// the surface, otherwise leaves cast solid quads.
[shader("vertex")]
ShadowMaskVertexOutput vs_mask(ShadowMaskVertexInput input) {
    ShadowMaskVertexOutput output;
    float4 world_pos = mul(model, float4(input.position, 1.0f));
    output.position = mul(light_view_proj, world_pos);
    output.uv0 = input.uv0;
    return output;
}

[shader("fragment")]
void fs_mask(ShadowMaskVertexOutput input) {
    float alpha = g_mask_albedo_tex.Sample(g_mask_sampler, input.uv0).a * mask_params.y;
    if (alpha < mask_params.x) {
        discard;
    }
}
