// Item 225 G-Buffer entries of a character whose face is animated: the skinned path of
// gbuffer_deform.slang plus the per-vertex shading record written by skin/face_morph.slang
// (binding 22, two float4 per vertex). The surface is the ordinary shade_gbuffer; closing eyelids
// then get fine crease relief (surface gradient of a procedural height), cavity / contact occlusion
// and roughness. A zero record changes nothing.
// instance_params.z: 1 = no previous positions this frame (motion from the instance matrices only).
#include "gbuffer_deform.slang"

[[vk::binding(22, 0)]]
StructuredBuffer<float4> g_face_shade;

struct FaceVertexOutput {
    GbufferVertexOutput base;
    float4 shade : TEXCOORD5; // x occlusion, y roughness increase, z crease mask, w lid u
    float lid_v : TEXCOORD6;
};

[shader("vertex")]
FaceVertexOutput vs_face(GbufferVertexInput input, uint vertex_id : SV_VertexID, uint instance_id : SV_InstanceID) {
    FaceVertexOutput o;
    const float3 prev = instance_params.z != 0u ? input.position : g_deform_positions[vertex_id].xyz;
    o.base = deform_output(input.position, prev, input.normal, input.tangent, input.uv0, instance_id);
    o.shade = g_face_shade[vertex_id * 2u];
    o.lid_v = g_face_shade[vertex_id * 2u + 1u].w;
    return o;
}

// Lid skin folds: thin lines along the eye, bent towards the corners. Returns height 0..1 (0 = fold).
float lid_folds(float u, float v) {
    const float bend = v + 0.10f * u * u;
    const float a = 0.5f + 0.5f * cos(6.2831853f * (bend * 3.5f + 0.06f * sin(5.0f * u)));
    return 1.0f - a * a * a * a;
}

GbufferFragmentOutput shade_face(FaceVertexOutput input, bool is_front) {
    GbufferSurfaceExtra extra;
    GbufferFragmentOutput o = shade_gbuffer<0>(input.base, is_front, extra);
    const float crease = saturate(input.shade.z);
    // Derivatives before the branch (uniform control flow).
    const float h = lid_folds(input.shade.w, input.lid_v);
    const float3 px = ddx(input.base.world_pos), py = ddy(input.base.world_pos);
    const float hx = ddx(h), hy = ddy(h), dv = fwidth(input.lid_v);
    float cavity = 1.0f;
    if (crease > 0.0f) {
        // Folds fade out before they alias (3.5 folds per unit of v).
        const float fade = crease * saturate(1.0f - dv * 3.5f * 3.0f) * saturate(input.lid_v * 4.0f);
        const float depth_m = 0.00012f * fade;
        const float3 n = o.normal.xyz;
        const float3 r1 = cross(py, n), r2 = cross(n, px);
        const float det = dot(px, r1);
        const float3 grad = (abs(det) > 1e-12f) ? sign(det) * (hx * r1 + hy * r2) * depth_m : float3(0.0f);
        o.normal.xyz = normalize(n - grad / max(abs(det), 1e-12f));
        cavity = 1.0f - 0.25f * fade * (1.0f - h);
    }
    o.albedo.a = max(o.albedo.a * saturate(input.shade.x) * cavity, 1.0f / 255.0f);
    o.roughness_metallic.g = clamp(o.roughness_metallic.g + input.shade.y, 0.04f, 1.0f);
    return o;
}

[shader("fragment")]
GbufferFragmentOutput fs_face(FaceVertexOutput input, bool is_front : SV_IsFrontFace) {
    return shade_face(input, is_front);
}

[shader("fragment")]
GbufferLegacyFragmentOutput fs_face_legacy(FaceVertexOutput input, bool is_front : SV_IsFrontFace) {
    return to_legacy(shade_face(input, is_front));
}
