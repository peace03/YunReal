#include "../common/uv_transform.slang"

struct ShadowVertexInput {
    float3 position : POSITION;
};

struct ShadowVertexOutput {
    float4 position : SV_Position;
};

[[vk::binding(0, 0)]]
cbuffer ShadowDrawConstants {
    float4x4 light_view_proj;
    float4 mask_params; // x: alpha cutoff, y: base color alpha factor, zw: material UV offset (alpha-tested draws only)
    uint4 instance_params; // x: index of this draw's first entry in g_instances
    float4 uv_matrix;      // material UV transform (uv_transform.slang), alpha-tested draws only
};

struct InstanceData {
    float4x4 model;
    float4x4 prev_model;
    float4x4 normal_matrix;
};

[[vk::binding(3, 0)]]
StructuredBuffer<InstanceData> g_instances;

float4 instance_world_pos(float3 position, uint instance_id) {
    return mul(g_instances[instance_params.x + instance_id].model, float4(position, 1.0f));
}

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
ShadowVertexOutput vs_main(ShadowVertexInput input, uint instance_id : SV_InstanceID) {
    ShadowVertexOutput output;
    float4 world_pos = instance_world_pos(input.position, instance_id);
    output.position = mul(light_view_proj, world_pos);
    return output;
}

[shader("fragment")]
void fs_main() {
}

// Alpha-tested casters (glTF MASK: foliage, chains) must cut their shadow like the G-Buffer cuts
// the surface, otherwise leaves cast solid quads.
[shader("vertex")]
ShadowMaskVertexOutput vs_mask(ShadowMaskVertexInput input, uint instance_id : SV_InstanceID) {
    ShadowMaskVertexOutput output;
    float4 world_pos = instance_world_pos(input.position, instance_id);
    output.position = mul(light_view_proj, world_pos);
    output.uv0 = input.uv0;
    return output;
}

[shader("fragment")]
void fs_mask(ShadowMaskVertexOutput input) {
    float alpha = g_mask_albedo_tex.Sample(g_mask_sampler, apply_uv_transform(input.uv0, uv_matrix, mask_params.zw)).a * mask_params.y;
    if (alpha < mask_params.x) {
        discard;
    }
}
