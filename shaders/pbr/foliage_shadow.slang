// ECR-G03 foliage CSM casters: LOD1 geometry of the cascade's culled instances with the current
// wind (the shadow moves with the plant). Cascades have no temporal resolve: fixed alpha cutoff,
// and the frame constants carry a fixed frame index, so the LOD dither (fade-out where the
// impostor casters fade in) is a stable per-texel pattern.
#include "../common/uv_transform.slang"
#include "foliage_common.slang"
#include "foliage_wind.slang"

[[vk::binding(4, 0)]] Texture2D<float4> g_albedo_tex;
[[vk::binding(7, 0)]] SamplerState g_material_sampler;

struct ShadowInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv0 : TEXCOORD0;
    float4 color : COLOR0;
};

struct ShadowOutput {
    float4 position : SV_Position;
    float2 uv0 : TEXCOORD0;
    nointerpolation float2 fades : TEXCOORD1;
};

[shader("vertex")]
ShadowOutput vs_main(ShadowInput input, uint instance_id : SV_InstanceID, uint vertex_id : SV_VertexID) {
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
    ShadowOutput output;
    output.fades = foliage_lod_fades(inst_distance);
    output.position = mul(view_proj, float4(wv.base + wv.rel + foliage_wind_displacement(wv, false, wind_fade), 1.0f));
    output.uv0 = input.uv0;
    return output;
}

[shader("fragment")]
void fs_main(ShadowOutput input) {
    if (!foliage_dither_keep(input.fades, input.position.xy)) {
        discard; // LOD cross-fade with the impostor casters
    }
    if (pbr_params.w > 0.0f &&
        g_albedo_tex.Sample(g_material_sampler, apply_uv_transform(input.uv0, uv_matrix, uv_offset.xy)).a * base_color.a < pbr_params.w) {
        discard; // fixed cutoff: the material mips preserve its coverage
    }
}
