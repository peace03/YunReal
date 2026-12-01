#include "volumetric_fog_common.slang"

[[vk::binding(1, 0)]]
Texture2DArray<float> shadow_cascades;

[[vk::binding(2, 0)]]
SamplerState linear_clamp;

[[vk::binding(3, 0)]]
[[vk::image_format("rgba16f")]]
RWTexture3D<float4> out_froxel_scatter;

float sample_shadow_visibility(float3 world_pos, float linear_z, float3 sun_dir) {
    if (has_shadow_cascades == 0u) {
        return 1.0f;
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
    float linear_z = slice_to_linear_depth(float(gid.z) + 0.5f, near_plane, fog_max_distance, froxel_depth);

    float3 ray_dir = reconstruct_world_ray(uv, inv_view_proj, camera_pos);
    float3 world_pos = camera_pos + ray_dir * linear_z;
    float3 sun_dir = safe_normalize(sun_direction, float3(0.4f, 0.8f, 0.3f));

    float height_falloff = exp(-max(world_pos.y, 0.0f) * 0.035f);
    float density = max(fog_density, 0.0f) * height_falloff;

    float cos_theta = dot(ray_dir, sun_dir);
    float phase = henyey_greenstein_phase(cos_theta, fog_anisotropy);
    float visibility = sample_shadow_visibility(world_pos, linear_z, sun_dir);

    float sun_elev = saturate(sun_dir.y * 0.5f + 0.5f);
    float3 sun_radiance = float3(1.0f, 0.94f, 0.86f) * (0.15f * max(sun_intensity, 0.0f));
    float3 ambient_fog = float3(0.16f, 0.22f, 0.32f) * (0.25f + 0.75f * sun_elev);

    float3 scattering_coeff = float3(density * 0.85f);
    float3 in_scatter = (sun_radiance * visibility * phase + ambient_fog * kInv4Pi) * scattering_coeff;

    out_froxel_scatter[gid] = float4(sanitize_hdr(in_scatter), density);
}
