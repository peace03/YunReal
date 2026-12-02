#include "../common/pbr.slang"

struct FullscreenOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

struct PointLightGpu {
    float4 position_radius;  // xyz: world pos, w: radius
    float4 color_intensity;  // rgb: color, w: physical intensity scale
};

[[vk::binding(0, 0)]]
cbuffer DeferredConstants {
    float4x4 inv_view_proj;
    float4x4 view;
    float4 camera_pos_near;       // xyz: camera world pos, w: near_plane
    float4 sun_dir_far;           // xyz: unit vector TOWARD sun, w: far_plane
    float4 sun_radiance_shadows;  // rgb: sun radiance, w: cast_shadows (0 or 1)
    float4 csm_split_depths;      // 4 cascade far view depths
    float4x4 light_view_proj[4];
    uint point_light_count;
    uint cascade_count;
    uint flags;                   // bit0: enable_csm, bit1: enable_gtao, bit2: has_ibl, bit3: custom HDRI skybox
    float prefilter_max_mip;
    float shadow_texel_size;
    float pad0;
    float pad1;
    float pad2;
};

[[vk::binding(1, 0)]]
Texture2D<float4> g_albedo_tex;

[[vk::binding(2, 0)]]
Texture2D<float4> g_normal_tex;

[[vk::binding(3, 0)]]
Texture2D<float4> g_roughness_metallic_tex;

[[vk::binding(4, 0)]]
Texture2D<float> g_depth_tex;

[[vk::binding(5, 0)]]
Texture2D<float4> g_gtao_tex;

[[vk::binding(6, 0)]]
TextureCube<float4> g_env_cubemap;

[[vk::binding(7, 0)]]
TextureCube<float4> g_irradiance_cubemap;

[[vk::binding(8, 0)]]
TextureCube<float4> g_prefilter_cubemap;

[[vk::binding(9, 0)]]
Texture2D<float2> g_brdf_lut;

[[vk::binding(10, 0)]]
Texture2DArray<float> g_csm_shadow_array;

[[vk::binding(11, 0)]]
StructuredBuffer<PointLightGpu> g_point_lights;

[[vk::binding(12, 0)]]
SamplerState g_linear_clamp_sampler;

[[vk::binding(13, 0)]]
SamplerState g_point_clamp_sampler;

[[vk::binding(14, 0)]]
SamplerComparisonState g_shadow_cmp_sampler;

float linear_view_depth(float d) {
    float n = camera_pos_near.w;
    float f = sun_dir_far.w;
    return n * f / max(f - d * (f - n), 1e-6f);
}

// GTAO may run at a lower resolution. Plain bilinear upsampling bleeds AO across depth edges
// (dark halos around silhouettes), so weight the 4 nearest AO texels by bilinear weight times
// depth similarity to this pixel. At equal resolution this reduces to the texel itself.
float sample_gtao_bilateral(float2 uv, float center_depth) {
    uint ao_w;
    uint ao_h;
    g_gtao_tex.GetDimensions(ao_w, ao_h);
    float2 ao_size = float2(float(ao_w), float(ao_h));
    float2 pos = uv * ao_size - 0.5f;
    float2 base = floor(pos);
    float2 f = pos - base;
    float center_z = linear_view_depth(center_depth);

    float sum = 0.0f;
    float weight_sum = 0.0f;
    for (uint i = 0; i < 4u; ++i) {
        float2 o = float2(float(i & 1u), float(i >> 1u));
        float2 tc = (clamp(base + o, float2(0.0f, 0.0f), ao_size - 1.0f) + 0.5f) / ao_size;
        float ao = g_gtao_tex.SampleLevel(g_point_clamp_sampler, tc, 0.0f).r;
        float z = linear_view_depth(g_depth_tex.SampleLevel(g_point_clamp_sampler, tc, 0.0f));
        float bilinear = (o.x > 0.5f ? f.x : 1.0f - f.x) * (o.y > 0.5f ? f.y : 1.0f - f.y);
        float similarity = saturate(1.0f - abs(z - center_z) / max(0.05f * center_z, 1e-4f));
        float w = bilinear * (similarity + 1e-3f);
        sum += ao * w;
        weight_sum += w;
    }
    return weight_sum > 0.0f ? sum / weight_sum : 1.0f;
}

float3 fresnel_schlick_roughness(float cos_theta, float3 F0, float roughness) {
    float3 max_f = max(float3(1.0f - roughness, 1.0f - roughness, 1.0f - roughness), F0);
    return F0 + (max_f - F0) * pow(clamp(1.0f - cos_theta, 0.0f, 1.0f), 5.0f);
}

float3 reconstruct_world_pos(float2 uv, float depth) {
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 world_h = mul(inv_view_proj, float4(ndc, depth, 1.0f));
    return world_h.xyz / max(abs(world_h.w), 1e-6f);
}

float evaluate_csm_shadow(float3 world_pos, float3 N, float3 L_sun, float view_depth) {
    if ((flags & 1u) == 0u || sun_radiance_shadows.w < 0.5f || cascade_count == 0u) {
        return 1.0f;
    }

    uint c = cascade_count - 1u;
    if (view_depth <= csm_split_depths.x) {
        c = 0u;
    } else if (cascade_count > 1u && view_depth <= csm_split_depths.y) {
        c = 1u;
    } else if (cascade_count > 2u && view_depth <= csm_split_depths.z) {
        c = 2u;
    }

    float NdotL = max(dot(N, L_sun), 0.0f);
    float normal_offset = shadow_texel_size * (12.0f + 18.0f * (1.0f - NdotL));
    float3 biased_pos = world_pos + N * normal_offset;

    float4 shadow_clip = mul(light_view_proj[c], float4(biased_pos, 1.0f));
    float3 shadow_ndc = shadow_clip.xyz / max(abs(shadow_clip.w), 1e-6f);
    float2 shadow_uv = float2(shadow_ndc.x * 0.5f + 0.5f, 0.5f - shadow_ndc.y * 0.5f);
    float compare_depth = shadow_ndc.z;

    if (shadow_uv.x <= 0.001f || shadow_uv.x >= 0.999f ||
        shadow_uv.y <= 0.001f || shadow_uv.y >= 0.999f ||
        compare_depth <= 0.0f || compare_depth >= 1.0f) {
        return 1.0f;
    }

    float depth_bias = max(0.0005f, 0.002f * (1.0f - NdotL));
    float cmp_z = saturate(compare_depth - depth_bias);

    // 3x3 PCF with hardware comparison sampler
    float shadow_sum = 0.0f;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            float2 offset_uv = shadow_uv + float2(float(x), float(y)) * shadow_texel_size;
            shadow_sum += g_csm_shadow_array.SampleCmpLevelZero(
                g_shadow_cmp_sampler, float3(offset_uv, float(c)), cmp_z);
        }
    }
    return shadow_sum / 9.0f;
}

[shader("vertex")]
FullscreenOutput vs_main(uint vertex_id : SV_VulkanVertexID) {
    FullscreenOutput output;
    float2 uv = float2((vertex_id << 1) & 2, vertex_id & 2);
    output.uv = uv;
    output.position = float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.0f, 1.0f);
    return output;
}

[shader("fragment")]
float4 fs_main(FullscreenOutput input) : SV_Target0 {
    float2 uv = input.uv;
    float depth = g_depth_tex.SampleLevel(g_point_clamp_sampler, uv, 0.0f);
    float4 normal_sample = g_normal_tex.SampleLevel(g_point_clamp_sampler, uv, 0.0f);

    // Background / sky pixel
    if (depth >= 0.9999f || normal_sample.w < 0.1f) {
        float3 far_world = reconstruct_world_pos(uv, 1.0f);
        float3 ray_dir = normalize(far_world - camera_pos_near.xyz);
        if ((flags & 4u) != 0u) {
            float3 env = g_env_cubemap.SampleLevel(g_linear_clamp_sampler, ray_dir, 0.0f).rgb;
            // A custom HDRI is the visible skybox at its authored radiance.
            return float4(env * (((flags & 8u) != 0u) ? 1.0f : 0.25f), 1.0f);
        }
        float sky_t = clamp(ray_dir.y * 0.5f + 0.5f, 0.0f, 1.0f);
        float3 sky_bg = lerp(float3(0.03f, 0.04f, 0.05f), float3(0.08f, 0.13f, 0.22f), sky_t);
        return float4(sky_bg, 1.0f);
    }

    float3 albedo = g_albedo_tex.SampleLevel(g_point_clamp_sampler, uv, 0.0f).rgb;
    float4 rm_sample = g_roughness_metallic_tex.SampleLevel(g_point_clamp_sampler, uv, 0.0f);
    float emissive_strength = rm_sample.r;
    float roughness = clamp(rm_sample.g, 0.04f, 1.0f);
    float metallic = clamp(rm_sample.b, 0.0f, 1.0f);

    float3 N = normalize(normal_sample.xyz);
    float3 world_pos = reconstruct_world_pos(uv, depth);
    float3 V = normalize(camera_pos_near.xyz - world_pos);
    float3 L_sun = normalize(sun_dir_far.xyz);

    float3 view_pos = mul(view, float4(world_pos, 1.0f)).xyz;
    float view_depth = max(-view_pos.z, camera_pos_near.w);

    // 1. Direct sun lighting with 4-cascade CSM PCF shadows
    float shadow = evaluate_csm_shadow(world_pos, N, L_sun, view_depth);
    float3 Lo = evaluate_pbr_direct(
        N, V, L_sun, sun_radiance_shadows.rgb, albedo, metallic, roughness) * shadow;

    // 2. Direct point lights
    for (uint i = 0; i < point_light_count; ++i) {
        PointLightGpu pl = g_point_lights[i];
        float3 to_light = pl.position_radius.xyz - world_pos;
        float dist_sq = dot(to_light, to_light);
        float radius = max(pl.position_radius.w, 0.01f);
        float dist = sqrt(max(dist_sq, 1e-6f));
        if (dist < radius) {
            float3 L = to_light / dist;
            float ratio = dist / radius;
            float ratio2 = ratio * ratio;
            float window = saturate(1.0f - ratio2 * ratio2);
            float atten = (window * window) / (dist_sq + 1.0f);
            float3 radiance = pl.color_intensity.rgb * pl.color_intensity.w * atten;
            Lo += evaluate_pbr_direct(N, V, L, radiance, albedo, metallic, roughness);
        }
    }

    // 3. Ambient occlusion (GTAO)
    float ao = 1.0f;
    if ((flags & 2u) != 0u) {
        ao = clamp(sample_gtao_bilateral(uv, depth), 0.0f, 1.0f);
    }

    // 4. Image-Based Lighting (Split-Sum Diffuse + Specular)
    float NdotV = max(dot(N, V), 0.0f);
    float3 F0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, metallic);
    float3 F_ibl = fresnel_schlick_roughness(NdotV, F0, roughness);
    float3 kD_ibl = (float3(1.0f, 1.0f, 1.0f) - F_ibl) * (1.0f - metallic);

    float3 ambient = float3(0.0f, 0.0f, 0.0f);
    if ((flags & 4u) != 0u) {
        float3 irradiance = g_irradiance_cubemap.SampleLevel(g_linear_clamp_sampler, N, 0.0f).rgb;
        float3 diffuse_ibl = irradiance * albedo * kD_ibl;

        float3 R = reflect(-V, N);
        float mip = roughness * prefilter_max_mip;
        float3 prefiltered = g_prefilter_cubemap.SampleLevel(g_linear_clamp_sampler, R, mip).rgb;
        float2 env_brdf = g_brdf_lut.SampleLevel(g_linear_clamp_sampler, float2(NdotV, roughness), 0.0f);
        float3 specular_ibl = prefiltered * (F0 * env_brdf.x + env_brdf.y);

        ambient = (diffuse_ibl + specular_ibl) * ao * 0.45f;
    } else {
        float hemi = N.y * 0.5f + 0.5f;
        float3 hemi_sky = lerp(float3(0.04f, 0.04f, 0.05f), float3(0.18f, 0.24f, 0.32f), hemi);
        ambient = (kD_ibl * albedo * hemi_sky + F_ibl * hemi_sky * (1.0f - 0.5f * roughness)) * ao;
    }

    float3 emissive = albedo * emissive_strength;
    float3 hdr_color = max(Lo + ambient + emissive, float3(0.0f, 0.0f, 0.0f));
    return float4(hdr_color, 1.0f);
}
