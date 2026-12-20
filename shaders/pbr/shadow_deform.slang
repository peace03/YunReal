// Item 202 VAT crowds in the CSM cascades (GPU-skinned characters need nothing here: their vertex
// buffer already holds the skinned positions). instance_params.y / .z: VAT vertex / frame count.
#include "shadow_csm.slang"
#include "vat_common.slang"

[[vk::binding(20, 0)]]
StructuredBuffer<float4> g_vat_frames;

[[vk::binding(21, 0)]]
StructuredBuffer<float4> g_vat_time;

[shader("vertex")]
ShadowVertexOutput vs_vat(ShadowVertexInput input, uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID) {
    ShadowVertexOutput output;
    float3 n;
    const float3 p = vat_sample(g_vat_frames, vertex_id, instance_params.y, instance_params.z,
                                g_vat_time[instance_id].x, n);
    output.position = mul(light_view_proj, instance_world_pos(p, instance_id));
    return output;
}
