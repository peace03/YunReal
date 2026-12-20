// Item 202 deformed geometry in the G-Buffer: the ordinary gbuffer.slang surface with two extra
// vertex entries. A separate file so the static gbuffer.slang (and its SPIR-V) stays untouched.
//   vs_skinned: vertex_buffer already holds this frame's GPU-skinned vertices; binding 20 holds
//               last frame's skinned object-space positions -> deformation motion vector.
//   vs_vat:     vertex animation texture (frames x vertices float4: xyz position, w octahedral
//               normal bits) sampled per instance; binding 21 holds per-instance (frame, prev frame).
// instance_params.z / .w: VAT vertex count / frame count (0 in the static path).
#include "gbuffer.slang"
#include "vat_common.slang"

[[vk::binding(20, 0)]]
StructuredBuffer<float4> g_deform_positions; // skinned: previous positions, VAT: frames

[[vk::binding(21, 0)]]
StructuredBuffer<float4> g_vat_time; // VAT: x frame (fractional), y previous frame

GbufferVertexOutput deform_output(float3 pos, float3 prev_pos, float3 normal, float4 tangent, float2 uv,
                                  uint instance_id) {
    GbufferVertexOutput output;
    InstanceData inst = g_instances[instance_params.x + instance_id];
    float4 world_pos = mul(inst.model, float4(pos, 1.0f));
    float4 prev_world_pos = mul(inst.prev_model, float4(prev_pos, 1.0f));
    float4 cur_clip = mul(view_proj, world_pos);
    output.position = cur_clip;
    output.cur_clip = cur_clip;
    output.prev_clip = mul(prev_view_proj, prev_world_pos);
    float3x3 nmat = (float3x3)inst.normal_matrix;
    float3x3 mmat = (float3x3)inst.model;
    output.world_normal = normalize(mul(nmat, normal));
    float3 tw = mul(mmat, tangent.xyz);
    float tw_len = length(tw);
    output.world_tangent = float4(tw_len > 1e-5f ? (tw / tw_len) : float3(1.0f, 0.0f, 0.0f),
                                  tangent.w >= 0.0f ? 1.0f : -1.0f);
    output.uv0 = uv;
    output.world_pos = world_pos.xyz;
    output.winding_sign = determinant(mmat) < 0.0f ? -1.0f : 1.0f;
    return output;
}

[shader("vertex")]
GbufferVertexOutput vs_skinned(GbufferVertexInput input, uint vertex_id : SV_VertexID,
                               uint instance_id : SV_InstanceID) {
    const float3 prev = g_deform_positions[vertex_id].xyz;
    return deform_output(input.position, prev, input.normal, input.tangent, input.uv0, instance_id);
}

[shader("vertex")]
GbufferVertexOutput vs_vat(GbufferVertexInput input, uint vertex_id : SV_VertexID,
                           uint instance_id : SV_InstanceID) {
    const float2 t = g_vat_time[instance_id].xy;
    const uint vc = instance_params.z;
    const uint fc = instance_params.w;
    float3 n;
    const float3 p = vat_sample(g_deform_positions, vertex_id, vc, fc, t.x, n);
    float3 n_prev;
    const float3 prev = vat_sample(g_deform_positions, vertex_id, vc, fc, t.y, n_prev);
    // Rest tangent re-orthogonalised against the animated normal (VAT stores no tangent frame).
    float3 tg = input.tangent.xyz - n * dot(n, input.tangent.xyz);
    const float tl = length(tg);
    tg = tl > 1e-5f ? tg / tl : float3(1.0f, 0.0f, 0.0f);
    return deform_output(p, prev, n, float4(tg, input.tangent.w), input.uv0, instance_id);
}
