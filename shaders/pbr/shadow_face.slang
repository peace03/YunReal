// Item 225 CSM caster of an animated face: a closing eyelid folds two skin layers within a
// millimetre or two, closer than the shadow map's depth bias resolves, and shadows itself in
// blotches. The caster vertices there move inwards by the per-vertex offset of skin/face_morph.slang
// (binding 22), so only this region gets the larger bias.
#include "shadow_csm.slang"

[[vk::binding(22, 0)]]
StructuredBuffer<float4> g_face_shade;

[shader("vertex")]
ShadowVertexOutput vs_face(ShadowVertexInput input, uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID) {
    ShadowVertexOutput output;
    const float3 p = input.position + g_face_shade[vertex_id * 2u + 1u].xyz;
    output.position = mul(light_view_proj, instance_world_pos(p, instance_id));
    return output;
}
