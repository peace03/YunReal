// Phase I-4 CSM caster of a dissolving object: the same mask as gbuffer_fx.slang, so the shadow goes
// with the surface. A cutaway never cuts the shadow (the wall is still there).
#include "shadow_csm.slang"
#include "surface_fx.slang"

struct ShadowFxVertexInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv0 : TEXCOORD0;
};

struct ShadowFxVertexOutput {
    float4 position : SV_Position;
    float2 uv0 : TEXCOORD0;
    float3 world_pos : TEXCOORD1;
    float3 world_normal : NORMAL;
};

[shader("vertex")]
ShadowFxVertexOutput vs_fx(ShadowFxVertexInput input, uint instance_id : SV_InstanceID) {
    ShadowFxVertexOutput output;
    float4 world_pos = instance_world_pos(input.position, instance_id);
    output.position = mul(light_view_proj, world_pos);
    output.uv0 = input.uv0;
    output.world_pos = world_pos.xyz;
    output.world_normal = mul((float3x3)g_instances[instance_params.x + instance_id].normal_matrix, input.normal);
    return output;
}

[shader("fragment")]
void fs_fx(ShadowFxVertexOutput input) {
    float2 fluid = float2(0.0f, 0.0f);
    if (fx_mask.z > 0.5f && fx_mask.z < 1.5f) {
        fluid = fx_fluid_at(g_mask_sampler, input.uv0, input.world_pos, normalize(input.world_normal));
    }
    float alpha = g_mask_albedo_tex.Sample(g_mask_sampler, apply_uv_transform(input.uv0, uv_matrix, mask_params.zw)).a * mask_params.y;
    if (fx_mask_value(input.uv0, input.world_pos, fluid) < fx_mask.x || (mask_params.x > 0.0f && alpha < mask_params.x)) {
        discard;
    }
}
