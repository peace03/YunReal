// ECR-G03 foliage mesh LODs into the G-Buffer (indirect draws of GPU-culled instances). MRT
// encoding, velocity and back-face normal conventions match shaders/pbr/gbuffer.slang.
#include "../common/normal_map.slang"
#include "../common/uv_transform.slang"
#include "foliage_common.slang"
#include "foliage_wind.slang"
#include "foliage_surface.slang"

struct FoliageVertexInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv0 : TEXCOORD0;
    float4 color : COLOR0;
};

struct FoliageVertexOutput {
    float4 position : SV_Position;
    float3 world_normal : NORMAL;
    float4 world_tangent : TANGENT;
    float2 uv0 : TEXCOORD0;
    float4 cur_clip : TEXCOORD1;
    float4 prev_clip : TEXCOORD2;
    nointerpolation float2 fades : TEXCOORD3;
    float thickness : TEXCOORD4;
    float3 world_pos : TEXCOORD5;
    nointerpolation float debug_on : TEXCOORD6;
    float3 debug_color : TEXCOORD7; // item 191 wind debug view (FoliageWind.params.w != 0)
};

struct FoliageFragmentOutput {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
    float2 velocity : SV_Target3;
    float4 emissive : SV_Target4;
};

struct FoliageLegacyFragmentOutput {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
    float2 velocity : SV_Target3;
};

[[vk::binding(4, 0)]] Texture2D<float4> g_albedo_tex;
[[vk::binding(5, 0)]] Texture2D<float4> g_normal_tex;
[[vk::binding(6, 0)]] Texture2D<float4> g_metallic_roughness_tex;
[[vk::binding(7, 0)]] SamplerState g_material_sampler;

[shader("vertex")]
FoliageVertexOutput vs_main(FoliageVertexInput input, uint instance_id : SV_InstanceID, uint vertex_id : SV_VertexID) {
    FoliageInstance inst = foliage_instance(instance_id);
    FoliageWindVertex wv;
    wv.base = inst.position;
    wv.rel = foliage_rotate_yaw(input.position * inst.scale, inst.yaw);
    wv.normal = normalize(foliage_rotate_yaw(input.normal, inst.yaw));
    wv.has_color = (draw_info.y & 1u) != 0u;
    wv.color = wv.has_color ? input.color : float4(1.0f, 1.0f, 1.0f, 1.0f);
    wv.scale = inst.scale;
    wv.yaw = inst.yaw;
    wv.seed = inst.seed;
    wv.vertex_id = vertex_id;
    float inst_distance = distance(camera_pos.xyz, inst.position);
    float wind_fade = foliage_wind_lod_fade(inst_distance);
    float3 wind_now;
    float3 wind_prev;
    float3 shading_normal = wv.normal;
    foliage_wind_displacement_pair(wv, wind_fade, wind_now, wind_prev, shading_normal);
    float3 world_pos = wv.base + wv.rel + wind_now;
    float3 prev_world_pos = wv.base + wv.rel + wind_prev;

    FoliageVertexOutput output;
    output.cur_clip = mul(view_proj, float4(world_pos, 1.0f));
    output.prev_clip = mul(prev_view_proj, float4(prev_world_pos, 1.0f));
    output.position = output.cur_clip;
    output.world_normal = shading_normal;
    uint debug_view = uint(wind.params.w);
    output.debug_on = debug_view != 0u ? 1.0f : 0.0f;
    output.debug_color = debug_view != 0u ? foliage_wind_debug_color(wv, debug_view) : float3(0.0f, 0.0f, 0.0f);
    output.world_tangent = float4(normalize(foliage_rotate_yaw(input.tangent.xyz, inst.yaw)),
                                  input.tangent.w >= 0.0f ? 1.0f : -1.0f);
    output.uv0 = input.uv0;
    output.fades = foliage_lod_fades(inst_distance);
    output.thickness = wv.color.a;
    output.world_pos = world_pos;
    return output;
}

FoliageFragmentOutput shade_foliage(FoliageVertexOutput input, bool is_front) {
    if (!foliage_dither_keep(input.fades, input.position.xy)) {
        discard; // LOD cross-fade: the neighbouring LOD covers this pixel
    }
    // Rasterizer front = CW while glTF fronts are CCW (see gbuffer.slang): the authored front
    // arrives with is_front == false. Untrusted winding counts as front.
    bool front = (draw_info.y & 2u) == 0u || !is_front;
    if (!front && (draw_info.y & 4u) == 0u) {
        discard;
    }
    float2 uv = apply_uv_transform(input.uv0, uv_matrix, uv_offset.xy);
    float4 albedo_sample = g_albedo_tex.Sample(g_material_sampler, uv);
    if (foliage_alpha_clip(albedo_sample.a * base_color.a, pbr_params.w, input.position.xy,
                           foliage_alpha_lod(g_albedo_tex, uv))) {
        discard;
    }
    float4 mr = g_metallic_roughness_tex.Sample(g_material_sampler, uv);
    float3 N = normalize(input.world_normal);
    if (pbr_params.z != 0.0f) {
        float3 ts = decode_normal_map(g_normal_tex.Sample(g_material_sampler, uv), (draw_info.y & 8u) != 0u);
        ts.xy = uv_transform_normal_xy(ts.xy, uv_matrix) * pbr_params.z;
        float3 T = input.world_tangent.xyz - N * dot(N, input.world_tangent.xyz);
        if (length(T) > 1e-5f) {
            T = normalize(T);
            float3 B = cross(N, T) * input.world_tangent.w;
            float3 mapped = normalize(T * ts.x + B * ts.y + N * ts.z);
            N = all(isfinite(mapped)) ? mapped : N;
        }
    }
    if (!front) {
        N = -N;
    } else if ((draw_info.y & 2u) == 0u) {
        // Untrusted winding (authored normals contradict the faces, e.g. a crown's spherical
        // normals): no face tells which side is seen. A thin sheet is seen from the side its
        // shading normal faces, so a normal pointing away (a frond seen from below with an
        // upward normal) is mirrored across the view plane: continuous at N.V = 0, unchanged
        // where it already faces the viewer. Left alone it shaded the far side (grazing Fresnel
        // sky, back-light terms on the wrong side) and fronds read as blue glass (ECR-G12).
        float3 V = normalize(camera_pos.xyz - input.world_pos);
        N = normalize(N - 2.0f * min(dot(N, V), 0.0f) * V);
    }
    FoliageFragmentOutput output;
    output.albedo = float4(saturate(base_color.rgb * albedo_sample.rgb), 1.0f);
    if (input.debug_on != 0.0f) {
        // Wind debug view: flat colour (albedo AOV), lit as an emitter facing the camera.
        output.albedo = float4(input.debug_color, 1.0f);
        output.normal = float4(normalize(camera_pos.xyz - input.world_pos), 1.0f);
        output.roughness_metallic = float4(0.0f, 1.0f, 0.0f, 1.0f);
        output.velocity = foliage_velocity(input.cur_clip, input.prev_clip);
        output.emissive = float4(input.debug_color * 0.25f, 1.0f);
        return output;
    }
    output.normal = float4(N, 1.0f);
    output.roughness_metallic = float4(0.0f, clamp(pbr_params.y * mr.g, 0.04f, 1.0f), saturate(pbr_params.x * mr.b),
                                       foliage_translucency_alpha(lod_params.w, input.thickness));
    output.velocity = foliage_velocity(input.cur_clip, input.prev_clip);
    output.emissive = float4(0.0f, 0.0f, 0.0f, 1.0f);
    return output;
}

[shader("fragment")]
FoliageFragmentOutput fs_main(FoliageVertexOutput input, bool is_front : SV_IsFrontFace) {
    return shade_foliage(input, is_front);
}

[shader("fragment")]
FoliageLegacyFragmentOutput fs_main_legacy(FoliageVertexOutput input, bool is_front : SV_IsFrontFace) {
    FoliageFragmentOutput full = shade_foliage(input, is_front);
    FoliageLegacyFragmentOutput output;
    output.albedo = full.albedo;
    output.normal = full.normal;
    output.roughness_metallic = full.roughness_metallic;
    output.velocity = full.velocity;
    return output;
}
