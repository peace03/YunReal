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
