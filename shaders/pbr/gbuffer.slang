#include "../common/normal_map.slang"
#include "../common/uv_transform.slang"
#include "../common/water_common.slang"
#include "material_layering.slang"
#include "surface_wetness.slang"
#include "surface_detail.slang"
#include "interior_mapping.slang"

// YR_INSTANCE_VARIATION: the per_instance_variation permutation (scalar of the same name). A define,
// not a runtime branch or a generic, so the default permutation's SPIR-V is exactly what it was.

struct GbufferVertexInput {
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv0 : TEXCOORD0;
};

struct GbufferVertexOutput {
    float4 position : SV_Position;
    float3 world_normal : NORMAL;
    float4 world_tangent : TANGENT;
    float2 uv0 : TEXCOORD0;
    float4 cur_clip : TEXCOORD1;
    float4 prev_clip : TEXCOORD2;
    float3 world_pos : TEXCOORD3;
    nointerpolation float winding_sign : TEXCOORD4; // -1 for mirrored (negative-determinant) instances
};

struct GbufferFragmentOutput {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
    float2 velocity : SV_Target3;
    float4 emissive : SV_Target4; // full-color linear HDR emissive radiance
};

// Same layout without the emissive MRT, for callers that do not provide a gbuffer_emissive target.
struct GbufferLegacyFragmentOutput {
    float4 albedo : SV_Target0;
    float4 normal : SV_Target1;
    float4 roughness_metallic : SV_Target2;
    float2 velocity : SV_Target3;
};

[[vk::binding(0, 0)]]
cbuffer GbufferFrameConstants {
    float4x4 view_proj;
    float4x4 prev_view_proj;
    float2 jitter;
    float2 inv_resolution;
    float4 camera_pos;      // xyz: world-space camera position (rim highlight view vector)
    float4 wet0;            // ECR-G06 shore wetness: sea level, wet band, run-up, darken (0 = no water)
    float4 wet1;            // xy: shore wave vector, z: omega * t, w: roughness drop
    float4 wet_a;           // 2.5-B2 rain wetness (surface_wetness.slang); wet_c.z = 0: off
    float4 wet_b;
    float4 wet_c;
    float4 tb_origin_spacing; // terrain under meshes (gbuffer_surface.slang): xyz sample (0, 0), w spacing (0 = none)
    float4 tb_extent;         // xy: local extent (m), zw: sample count
    float4 tb_material;       // x: layer count, y: blend depth, z: has macro, w: splat map count
    float4 tb_tiling_m[2];    // layer tiling (m) of layers 0-7
    float4 tb_misc;           // x: anti-tiling, y: macro tint strength, z: reversed-Z,
                              // w: item 176 surface finish strength (surface_detail.slang, 0 = off)
};

[[vk::binding(1, 0)]]
cbuffer GbufferDrawConstants {
    float4 base_color_factor;
    float4 pbr_factors;     // x: metallic, y: roughness, z: normal map scale (0 = none), w: use_emissive_map
    float4 emissive_factor; // rgb: emissive color, w: alpha cutoff (0 = opaque)
    uint4 instance_params;  // x: index of this draw's first entry in g_instances, y: normal map is BC5
    float4 detail_params;   // xy: detail UV tiling, z: detail strength (0 = off), w: translucency
    float4 triplanar_params; // x: |N.y| slope threshold, y: triplanar strength (0 = off), z: double sided, w: ignore winding
    float4 highlight;        // rgb: rim highlight color, w: intensity (0 = off)
    float4 layer0;           // ECR-G09 layering (material_layering.slang); all amounts 0 = off
    float4 layer1;
    float4 layer2;
    float4 layer3;           // x: curvature strength, y: use occlusion, z: per_instance_variation (0 = off)
    float4 uv_matrix;        // runtime material UV transform (uv_transform.slang); identity (1, 0, 0, 1)
    float4 uv_offset;        // xy: UV offset
    float4 surface0;         // gbuffer_surface.slang: x terrain blend band (m, 0 = off), y blend depth, z normal share, w up bias
    float4 surface1;         // x parallax depth (m, 0 = off), y max steps, z puddles on the height map (0 / 1),
                             // w surface finish share of this material (x tb_misc.w)
    float4 interior0;        // item 176 interior mapping (interior_mapping.slang); x room depth (0 = off)
    float4 interior1;
    float4 interior2;
};

struct InstanceData {
    float4x4 model;
    float4x4 prev_model;
    float4x4 normal_matrix;
};

// Every instance of every draw in the pass; a draw reads [instance_params.x, + instance_count).
[[vk::binding(7, 0)]]
StructuredBuffer<InstanceData> g_instances;

[[vk::binding(2, 0)]]
Texture2D<float4> g_albedo_tex;

[[vk::binding(3, 0)]]
Texture2D<float4> g_normal_tex;

[[vk::binding(4, 0)]]
Texture2D<float4> g_metallic_roughness_tex;

[[vk::binding(5, 0)]]
Texture2D<float4> g_emissive_tex;

[[vk::binding(6, 0)]]
SamplerState g_material_sampler;

[[vk::binding(8, 0)]]
Texture2D<float4> g_detail_albedo_tex;

[[vk::binding(10, 0)]]
Texture2D<float4> g_occlusion_tex; // red = material occlusion (white when absent)

[[vk::binding(9, 0)]]
Texture2D<float4> g_detail_normal_tex;

#include "gbuffer_surface.slang"

// Material texture fetch: the base pipelines keep implicit derivatives (unchanged codegen); the
// extended ones (EXT != 0) sample at a parallax-shifted UV with the unshifted UV's gradients.
float4 sample_material<let EXT : int>(Texture2D<float4> tex, float2 uv, float2 duv_dx, float2 duv_dy) {
    if (EXT != 0) {
        return tex.SampleGrad(g_material_sampler, uv, duv_dx, duv_dy);
    }
    return tex.Sample(g_material_sampler, uv);
}

[shader("vertex")]
GbufferVertexOutput vs_main(GbufferVertexInput input, uint instance_id : SV_InstanceID) {
    GbufferVertexOutput output;
    InstanceData inst = g_instances[instance_params.x + instance_id];
    float4x4 model = inst.model;
    float4x4 prev_model = inst.prev_model;
    float4x4 normal_matrix = inst.normal_matrix;
    float4 world_pos = mul(model, float4(input.position, 1.0f));
    float4 prev_world_pos = mul(prev_model, float4(input.position, 1.0f));

    float4 cur_clip = mul(view_proj, world_pos);
    float4 prev_clip = mul(prev_view_proj, prev_world_pos);

    output.position = cur_clip;
    output.cur_clip = cur_clip;
    output.prev_clip = prev_clip;

    float3x3 nmat = (float3x3)normal_matrix;
    float3x3 mmat = (float3x3)model;
    output.world_normal = normalize(mul(nmat, input.normal));
    float3 tw = mul(mmat, input.tangent.xyz);
    float tw_len = length(tw);
    output.world_tangent = float4(tw_len > 1e-5f ? (tw / tw_len) : float3(1.0f, 0.0f, 0.0f),
                                  input.tangent.w >= 0.0f ? 1.0f : -1.0f);
    output.uv0 = input.uv0;
    output.world_pos = world_pos.xyz;
    output.winding_sign = determinant(mmat) < 0.0f ? -1.0f : 1.0f;
#ifdef YR_INSTANCE_VARIATION
    output.winding_sign *= 1.0f + normal_matrix[3][3]; // magnitude: 1 + the instance's variation seed
#endif
    return output;
}

// World-space 3-axis projection of the base albedo: cliffs keep texel density where the UVs of a
// height-field terrain stretch. Weights favour the dominant axis of the geometric normal.
float3 sample_triplanar_albedo(float3 world_pos, float3 N, float2 tiling) {
    // ponytail: world scale = detail_tiling / 8 (1 repeat per meter by default); add a dedicated
    // triplanar_scale material param if art needs it decoupled from the detail layer.
    float2 s = tiling * 0.125f;
    float3 w = pow(abs(N), float3(4.0f, 4.0f, 4.0f));
    w /= max(w.x + w.y + w.z, 1e-5f);
    float3 x_proj = g_albedo_tex.Sample(g_material_sampler, world_pos.zy * s).rgb;
    float3 y_proj = g_albedo_tex.Sample(g_material_sampler, world_pos.xz * s).rgb;
    float3 z_proj = g_albedo_tex.Sample(g_material_sampler, world_pos.xy * s).rgb;
    return x_proj * w.x + y_proj * w.y + z_proj * w.z;
}

#ifdef YR_INSTANCE_VARIATION
// Hue turns up to ~14 degrees about the grey axis, value +-25 %, roughness +-0.2 at strength 1; each
// placement draws its own three offsets from its seed.
void apply_instance_variation(float seed, float strength, inout float3 base_color, inout float roughness) {
    uint state = asuint(seed) * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    word = (word >> 22u) ^ word;
    float3 r = float3(word & 1023u, (word >> 10u) & 1023u, (word >> 20u) & 1023u) / 511.5f - 1.0f;
    float angle = r.x * strength * 0.25f;
    const float3 k = float3(0.57735027f, 0.57735027f, 0.57735027f);
    float3 turned = base_color * cos(angle) + cross(k, base_color) * sin(angle) +
                    k * dot(k, base_color) * (1.0f - cos(angle));
    base_color = saturate(turned * (1.0f + r.y * strength * 0.25f));
    roughness = clamp(roughness + r.z * strength * 0.2f, 0.04f, 1.0f);
}
#endif

struct GbufferSurfaceExtra {
    float pixel_depth_m; // parallax hit depth below the surface (EXT only)
};

GbufferFragmentOutput shade_gbuffer<let EXT : int>(GbufferVertexOutput input, bool is_front, out GbufferSurfaceExtra extra) {
    GbufferFragmentOutput output;
    extra.pixel_depth_m = 0.0f;

    // The rasterizer treats clockwise as front (RHI default) while glTF fronts are CCW, so the
    // authored front face arrives with is_front == false. Mirrored instances flip the winding.
    // An unreliable winding (normals contradict it) counts as front: no culling, authored normals.
    bool front = triplanar_params.w > 0.5f || (input.winding_sign < 0.0f) == is_front;
    // Layering curvature from the geometric normal; derivatives are taken before any discard.
    float layer_curvature = layering_curvature(normalize(input.world_normal), input.world_pos);
    float surface_footprint = max(length(ddx(input.world_pos)), length(ddy(input.world_pos)));
    if (!front && triplanar_params.z < 0.5f) {
        discard; // single-sided material (glTF doubleSided = false): back faces are culled
    }

    // Material UV transform: every base slot reads `uv`; the detail layer tiles the mesh UV.
    float2 uv = apply_uv_transform(input.uv0, uv_matrix, uv_offset.xy);
    // Extended surface: derivatives before any discard, then the parallax-shifted UV.
    float3 wdx = float3(0.0f, 0.0f, 0.0f);
    float3 wdy = float3(0.0f, 0.0f, 0.0f);
    float2 duv_dx = float2(0.0f, 0.0f);
    float2 duv_dy = float2(0.0f, 0.0f);
    float relief_height = 1.0f;
    if (EXT != 0) {
        wdx = ddx(input.world_pos);
        wdy = ddy(input.world_pos);
        duv_dx = ddx(uv);
        duv_dy = ddy(uv);
        if (surface1.x > 0.0f) {
            float3 n_face = normalize(input.world_normal) * (front ? 1.0f : -1.0f);
            ParallaxHit hit = parallax_occlusion(uv, duv_dx, duv_dy, input.world_pos, n_face, wdx, wdy, surface1.x,
                                                 surface1.y);
            uv = hit.uv;
            extra.pixel_depth_m = hit.depth_m;
            relief_height = 1.0f - hit.depth_m / surface1.x;
        }
    }
    float4 albedo_sample = sample_material<EXT>(g_albedo_tex, uv, duv_dx, duv_dy);
    if (emissive_factor.w > 0.0f && albedo_sample.a * base_color_factor.a < emissive_factor.w) {
        discard; // glTF alphaMode MASK (foliage, chains)
    }
    float3 geo_N = normalize(input.world_normal); // vertex normal, before normal mapping
    if (triplanar_params.y > 0.0f) {
        // Samples stay outside the per-pixel slope test (implicit derivatives need uniform flow).
        float3 tri = sample_triplanar_albedo(input.world_pos, geo_N, detail_params.xy);
        float slope = saturate((triplanar_params.x - abs(geo_N.y)) * 8.0f);
        albedo_sample.rgb = lerp(albedo_sample.rgb, tri, slope * saturate(triplanar_params.y));
    }
    float detail_strength = saturate(detail_params.z);
    float2 detail_uv = input.uv0 * detail_params.xy;
    if (detail_strength > 0.0f) {
        float3 detail = g_detail_albedo_tex.Sample(g_material_sampler, detail_uv).rgb;
        albedo_sample.rgb *= lerp(float3(1.0f, 1.0f, 1.0f), detail, detail_strength);
    }
    float3 base_color = saturate(base_color_factor.rgb * albedo_sample.rgb);

    float4 mr_sample = sample_material<EXT>(g_metallic_roughness_tex, uv, duv_dx, duv_dy);
    float roughness = clamp(pbr_factors.y * mr_sample.g, 0.04f, 1.0f);
    float metallic = clamp(pbr_factors.x * mr_sample.b, 0.0f, 1.0f);

    float3 N = geo_N;
    float3 ts_normal = float3(0.0f, 0.0f, 1.0f);
    if (pbr_factors.z != 0.0f) {
        ts_normal = decode_normal_map(sample_material<EXT>(g_normal_tex, uv, duv_dx, duv_dy), instance_params.y != 0u);
        ts_normal.xy = uv_transform_normal_xy(ts_normal.xy, uv_matrix);
        ts_normal.xy *= pbr_factors.z; // glTF normalTexture.scale
    }
    if (detail_strength > 0.0f) {
        // Whiteout-style blend: add the detail slope; the flat fallback normal adds nothing.
        // Only XY is read, so RGB and BC5 detail maps decode alike.
        float2 d = g_detail_normal_tex.Sample(g_material_sampler, detail_uv).xy * 2.0f - 1.0f;
        ts_normal.xy += d * detail_strength;
    }
    float3 T = input.world_tangent.xyz;
    T = T - N * dot(N, T);
    float t_len = length(T);
    // Normal mapping always runs in the authored (front) TBN frame: T, B and N stay consistent.
    if ((pbr_factors.z != 0.0f || detail_strength > 0.0f) && t_len > 1e-5f) {
        T /= t_len;
        float3 B = cross(N, T) * input.world_tangent.w;
        float3 mapped = normalize(T * ts_normal.x + B * ts_normal.y + N * ts_normal.z);
        if (all(isfinite(mapped))) {
            N = mapped;
        }
    }
    // Back face of a double-sided sheet: mirror the final normal, so the back sees the same
    // relief from the other side instead of a re-interpreted (mismatched) tangent frame.
    if (!front) {
        N = -N;
    }

    // Item 176 surface finish: macro variation, micro normal, smudges / scratches / dust.
    float finish = tb_misc.w * surface1.w;
    if (finish > 0.0f) {
        apply_surface_detail(input.world_pos, geo_N * (front ? 1.0f : -1.0f), surface_footprint, finish, N,
                             base_color, roughness, metallic);
    }

    float3 emissive = emissive_factor.rgb;
    if (interior0.x > 0.0f) {
        // Item 176 interior mapping: a furnished room behind the glass (albedo + lamp emissive).
        float3 V = normalize(camera_pos.xyz - input.world_pos);
        // Geometric normal: the room must not wobble with the normal map / surface finish micro normal.
        InteriorSample room = sample_interior(input.uv0, input.world_pos, V, geo_N * (front ? 1.0f : -1.0f),
                                              input.world_tangent, interior0, interior1, interior2);
        base_color = room.albedo;
        emissive += room.emissive;
        roughness = max(roughness, room.roughness);
    }
#ifdef YR_INSTANCE_VARIATION
    float instance_seed = abs(input.winding_sign) - 1.0f; // 0: no per-instance id
    if (instance_seed > 0.0f) {
        apply_instance_variation(instance_seed, layer3.z, base_color, roughness);
    }
#endif
    if (pbr_factors.w > 0.5f) {
        emissive *= sample_material<EXT>(g_emissive_tex, uv, duv_dx, duv_dy).rgb;
    }
    emissive = max(emissive, float3(0.0f, 0.0f, 0.0f));
    if (highlight.w > 0.0f) {
        // Rim highlight (ctx.setHighlight): fresnel-like edge glow plus a faint fill so flat faces
        // seen head-on still read as selected. Lives in the pre-TAA HDR emissive, so it reuses
        // the object's motion vectors and stays stable under jitter.
        float3 V = normalize(camera_pos.xyz - input.world_pos);
        float rim = pow(1.0f - saturate(dot(N, V)), 3.0f) + 0.15f;
        emissive += highlight.rgb * (highlight.w * rim);
    }
    // Legacy scalar kept in roughness_metallic.r for consumers without the emissive MRT.
    float emissive_strength = saturate(max(emissive.r, max(emissive.g, emissive.b)));

    float2 cur_ndc = input.cur_clip.xy / max(abs(input.cur_clip.w), 1e-6f);
    float2 prev_ndc = input.prev_clip.xy / max(abs(input.prev_clip.w), 1e-6f);
    float2 cur_uv = float2(cur_ndc.x * 0.5f + 0.5f, 0.5f - cur_ndc.y * 0.5f) - jitter * inv_resolution;
    float2 prev_uv = float2(prev_ndc.x * 0.5f + 0.5f, 0.5f - prev_ndc.y * 0.5f);

    // ECR-G09 moss / dust / wetness (ORM red = occlusion when the material opts in).
    apply_material_layering(layer0, layer1, layer2, layer3, N, layer_curvature, mr_sample.r, base_color, roughness);
    // ECR-G06: meshes on the shoreline get wet like the terrain (no-op without water).
    apply_shore_wetness(input.world_pos, N, base_color, roughness, wet0, wet1);

    // .a = material occlusion: deferred_lighting applies it to indirect light.
    // Never 0: albedo captures tell geometry from the cleared background by alpha.
    float material_ao = max(sample_material<EXT>(g_occlusion_tex, uv, duv_dx, duv_dy).r, 1.0f / 255.0f);
    if (EXT != 0 && surface0.x > 0.0f) {
        // Terrain blend: the ground creeps up the mesh's crevices near the contact line.
        TerrainBlend tb = terrain_blend(input.world_pos, geo_N * (front ? 1.0f : -1.0f), wdx, wdy, material_ao);
        if (tb.weight > 0.0f) {
            base_color = lerp(base_color, tb.albedo, tb.weight);
            N = normalize(lerp(N, tb.normal, tb.weight * saturate(surface0.z)));
            roughness = lerp(roughness, tb.roughness, tb.weight);
            metallic = lerp(metallic, 0.0f, tb.weight);
            material_ao = lerp(material_ao, 1.0f, tb.weight);
        }
    }
    if (wet_enabled(wet_c)) {
        // 2.5-B2 rain: porous darkening everywhere, puddles only in material height maps (EXT).
        float footprint = max(length(ddx(input.world_pos)), length(ddy(input.world_pos)));
        float fill = -1.0f;
        if (EXT != 0 && surface1.z > 0.5f) {
            fill = saturate(0.55f * (1.0f - relief_height) + 0.45f * wet_patch_noise(input.world_pos.xz, wet_a.z));
        }
        float3 geo_face = geo_N * (front ? 1.0f : -1.0f);
        apply_surface_wetness(input.world_pos, geo_face, fill, footprint, wet_a, wet_b, wet_c, base_color, N,
                              roughness, metallic);
    }
    output.albedo = float4(base_color, material_ao);
    output.normal = float4(N, 1.0f);
    // .a = 1 - translucency: opaque materials keep the historical 1.0 (deferred_lighting decodes).
    output.roughness_metallic =
        float4(emissive_strength, roughness, metallic, 1.0f - saturate(detail_params.w));
    output.velocity = cur_uv - prev_uv;
    output.emissive = float4(min(emissive, float3(60000.0f, 60000.0f, 60000.0f)), 1.0f); // half-float max
    return output;
}

GbufferLegacyFragmentOutput to_legacy(GbufferFragmentOutput full) {
    GbufferLegacyFragmentOutput output;
    output.albedo = full.albedo;
    output.normal = full.normal;
    output.roughness_metallic = full.roughness_metallic;
    output.velocity = full.velocity;
    return output;
}

[shader("fragment")]
GbufferFragmentOutput fs_main(GbufferVertexOutput input, bool is_front : SV_IsFrontFace) {
    GbufferSurfaceExtra extra;
    return shade_gbuffer<0>(input, is_front, extra);
}

[shader("fragment")]
GbufferLegacyFragmentOutput fs_main_legacy(GbufferVertexOutput input, bool is_front : SV_IsFrontFace) {
    GbufferSurfaceExtra extra;
    return to_legacy(shade_gbuffer<0>(input, is_front, extra));
}

#include "gbuffer_ext_entry.slang"
