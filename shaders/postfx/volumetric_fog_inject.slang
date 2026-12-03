#include "volumetric_fog_common.slang"
#include "../clouds/cloud_common.slang"

[[vk::binding(1, 0)]]
Texture2DArray<float> shadow_cascades;

[[vk::binding(2, 0)]]
SamplerState linear_clamp;

[[vk::binding(3, 0)]]
[[vk::image_format("rgba16f")]]
RWTexture3D<float4> out_froxel_scatter;

[[vk::binding(4, 0)]]
Texture2D<float> g_cloud_shadow;

// Real CSM lookup with the same cascade split + UV convention as deferred lighting.
float sample_csm_visibility(float3 world_pos, float view_depth) {
    uint c = 3u;
    if (view_depth <= csm_split_depths.x) {
        c = 0u;
    } else if (view_depth <= csm_split_depths.y) {
        c = 1u;
    } else if (view_depth <= csm_split_depths.z) {
        c = 2u;
    } else if (view_depth > csm_split_depths.w) {
        return 1.0f;
    }

    float4 shadow_clip = mul(csm_light_view_proj[c], float4(world_pos, 1.0f));
    float3 shadow_ndc = shadow_clip.xyz / max(abs(shadow_clip.w), 1e-6f);
    float2 shadow_uv = float2(shadow_ndc.x * 0.5f + 0.5f, 0.5f - shadow_ndc.y * 0.5f);
    if (shadow_uv.x <= 0.0f || shadow_uv.x >= 1.0f || shadow_uv.y <= 0.0f || shadow_uv.y >= 1.0f ||
        shadow_ndc.z <= 0.0f || shadow_ndc.z >= 1.0f) {
        return 1.0f;
    }
    float occluder = shadow_cascades.SampleLevel(linear_clamp, float3(shadow_uv, float(c)), 0.0f);
    return (shadow_ndc.z <= occluder + 0.001f) ? 1.0f : 0.0f;
}

float sample_shadow_visibility(float3 world_pos, float linear_z, float3 sun_dir) {
    if (has_shadow_cascades == 0u) {
        return 1.0f;
    }
    if (has_csm_matrices != 0u) {
        return sample_csm_visibility(world_pos, linear_z);
    }

    float cascade = 0.0f;
    float extent = 15.0f;
    if (linear_z > 90.0f) {
        cascade = 3.0f;
        extent = 180.0f;
    } else if (linear_z > 30.0f) {
        cascade = 2.0f;
        extent = 75.0f;
    } else if (linear_z > 10.0f) {
        cascade = 1.0f;
        extent = 32.0f;
    }

    float3 up_ref = (abs(sun_dir.y) > 0.95f) ? float3(1.0f, 0.0f, 0.0f) : float3(0.0f, 1.0f, 0.0f);
    float3 sun_right = safe_normalize(cross(up_ref, sun_dir), float3(1.0f, 0.0f, 0.0f));
    float3 sun_up = cross(sun_dir, sun_right);
    float3 rel = world_pos - camera_pos;
    float2 sun_uv = float2(dot(rel, sun_right), dot(rel, sun_up)) / extent * 0.5f + 0.5f;
    if (sun_uv.x < 0.0f || sun_uv.x > 1.0f || sun_uv.y < 0.0f || sun_uv.y > 1.0f) {
        return 1.0f;
    }

    float shadow_depth = shadow_cascades.SampleLevel(linear_clamp, float3(sun_uv, cascade), 0.0f);
    float receiver_z = saturate(0.5f - dot(rel, sun_dir) / (extent * 2.0f));
    return (receiver_z <= shadow_depth + 0.005f) ? 1.0f : 0.2f;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_froxel_inject(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= froxel_width || gid.y >= froxel_height || gid.z >= froxel_depth) {
        return;
    }

    float2 uv = (float2(gid.xy) + 0.5f) / float2(float(froxel_width), float(froxel_height));
    // IGN jitter (rotated per frame) within each slice breaks up depth-slice banding; TAA resolves it.
    float2 noise_pos = float2(gid.xy) + float(frame_index % 64u) * float2(5.588238f, 5.588238f);
    float jitter = frac(52.9829189f * frac(dot(noise_pos, float2(0.06711056f, 0.00583715f)) + float(gid.z) * 0.618034f));
    float linear_z = slice_to_linear_depth(float(gid.z) + jitter, near_plane, fog_max_distance, froxel_depth);

    float3 ray_dir = reconstruct_world_ray(uv, inv_view_proj, camera_pos);
    float3 world_pos = camera_pos + ray_dir * linear_z;
    float3 sun_dir = safe_normalize(sun_direction, float3(0.4f, 0.8f, 0.3f));

    float height_falloff = exp(-max(world_pos.y - fog_base_height, 0.0f) * fog_height_falloff);
    float density = max(fog_density, 0.0f) * height_falloff;

    float cos_theta = dot(ray_dir, sun_dir);
    float phase = henyey_greenstein_phase(cos_theta, fog_anisotropy);
    float visibility = sample_shadow_visibility(world_pos, linear_z, sun_dir);
    if (cloud_shadow.w > 0.0f) {
        visibility *= sample_cloud_shadow(g_cloud_shadow, linear_clamp, cloud_shadow, sun_tint.w, world_pos, sun_dir);
    }

    float sun_elev = saturate(sun_dir.y * 0.5f + 0.5f);
    float3 sun_radiance = float3(1.0f, 0.94f, 0.86f) * (0.15f * max(sun_intensity, 0.0f)) * sun_tint.rgb;
    float3 ambient_fog = float3(0.16f, 0.22f, 0.32f) * (0.25f + 0.75f * sun_elev);

    float3 scattering_coeff = float3(density * 0.85f);
    float3 in_scatter = (sun_radiance * visibility * phase + ambient_fog * kInv4Pi) * scattering_coeff;

    out_froxel_scatter[gid] = float4(sanitize_hdr(in_scatter), density);
}
