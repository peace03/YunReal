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

// Local fog volumes (ecs::LocalFogVolume, packed by postfx_local_fog.cpp).
#define MAX_LOCAL_FOG 10
struct LocalFogVolume {
    float4 row0;   // world -> unit box [-1, 1]^3 row 0; w: density (1/m)
    float4 row1;   // w: height fall-off (1/m)
    float4 row2;   // w: edge softness (negative = ellipsoid)
    float4 center; // xyz: box centre; w: lowest world y
    float4 albedo; // rgb: scattering colour; w: noise strength
    float4 wind;   // xyz: noise drift (m/s); w: 1 / noise scale
};

[[vk::binding(5, 0)]]
cbuffer LocalFogConstants {
    uint4 local_fog_header; // x: volume count
    LocalFogVolume local_fog[MAX_LOCAL_FOG];
};

// Sky-SH of the dynamic sky (pbr/sky_sh.slang): [0..8] L2 radiance coefficients, sun_intensity units.
[[vk::binding(6, 0)]]
StructuredBuffer<float4> g_sky_sh;

// In-scattered sky radiance toward the camera for a Henyey-Greenstein medium: the phase convolution
// of the sky SH (zonal factor g^l per band, Funk-Hecke), evaluated along the view ray (forward
// scattering brightens the fog seen against the bright horizon). Isotropic g = 0 gives the mean sky.
float3 sky_ambient_radiance(float3 ray_dir, float g) {
    float3 d = ray_dir;
    float g2 = g * g;
    float3 l = g_sky_sh[0].rgb * 0.282095f;
    l += g * 0.488603f * (g_sky_sh[1].rgb * d.y + g_sky_sh[2].rgb * d.z + g_sky_sh[3].rgb * d.x);
    l += g2 * (g_sky_sh[4].rgb * (1.092548f * d.x * d.y) + g_sky_sh[5].rgb * (1.092548f * d.y * d.z) +
               g_sky_sh[6].rgb * (0.315392f * (3.0f * d.z * d.z - 1.0f)) + g_sky_sh[7].rgb * (1.092548f * d.x * d.z) +
               g_sky_sh[8].rgb * (0.546274f * (d.x * d.x - d.y * d.y)));
    return max(l, float3(0.0f, 0.0f, 0.0f));
}

float local_fog_hash(float3 p) {
    p = frac(p * 0.1031f);
    p += dot(p, p.zyx + 31.32f);
    return frac((p.x + p.y) * p.z);
}

float local_fog_value_noise(float3 p) {
    float3 i = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0f - 2.0f * f);
    float n000 = local_fog_hash(i);
    float n100 = local_fog_hash(i + float3(1.0f, 0.0f, 0.0f));
    float n010 = local_fog_hash(i + float3(0.0f, 1.0f, 0.0f));
    float n110 = local_fog_hash(i + float3(1.0f, 1.0f, 0.0f));
    float n001 = local_fog_hash(i + float3(0.0f, 0.0f, 1.0f));
    float n101 = local_fog_hash(i + float3(1.0f, 0.0f, 1.0f));
    float n011 = local_fog_hash(i + float3(0.0f, 1.0f, 1.0f));
    float n111 = local_fog_hash(i + float3(1.0f, 1.0f, 1.0f));
    float nx00 = lerp(n000, n100, f.x);
    float nx10 = lerp(n010, n110, f.x);
    float nx01 = lerp(n001, n101, f.x);
    float nx11 = lerp(n011, n111, f.x);
    return lerp(lerp(nx00, nx10, f.y), lerp(nx01, nx11, f.y), f.z);
}

// Sum of the local volumes at world_pos: xyz = albedo-weighted scattering, w = extinction.
float4 sample_local_fog(float3 world_pos) {
    float4 acc = float4(0.0f, 0.0f, 0.0f, 0.0f);
    uint count = min(local_fog_header.x, (uint)MAX_LOCAL_FOG);
    for (uint i = 0u; i < count; ++i) {
        LocalFogVolume v = local_fog[i];
        float3 d = world_pos - v.center.xyz;
        float3 u = float3(dot(v.row0.xyz, d), dot(v.row1.xyz, d), dot(v.row2.xyz, d));
        bool ellipsoid = v.row2.w < 0.0f;
        float m = ellipsoid ? length(u) : max(max(abs(u.x), abs(u.y)), abs(u.z));
        if (m >= 1.0f) {
            continue;
        }
        float soft = max(abs(v.row2.w), 1e-4f);
        float edge = saturate((1.0f - m) / soft);
        edge = edge * edge * (3.0f - 2.0f * edge);
        float dens = v.row0.w * edge * exp(-max(world_pos.y - v.center.w, 0.0f) * v.row1.w);
        if (v.albedo.w > 0.0f) {
            // Two drifting octaves; remapped so strong noise opens clear gaps (wisps, not haze).
            float3 p = (world_pos - v.wind.xyz * time_seconds) * v.wind.w;
            float n = 0.65f * local_fog_value_noise(p) + 0.35f * local_fog_value_noise(p * 2.03f + 17.1f);
            float wisp = smoothstep(0.3f, 0.75f, n) * 1.6f;
            dens *= lerp(1.0f, wisp, v.albedo.w);
        }
        acc += float4(v.albedo.rgb * dens, dens);
    }
    return acc;
}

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
#ifdef YR_ORTHOGRAPHIC
    float3 world_pos = reconstruct_ray_origin(uv, inv_view_proj, camera_pos, ray_dir) + ray_dir * linear_z;
#else
    float3 world_pos = camera_pos + ray_dir * linear_z;
#endif
    float3 sun_dir = safe_normalize(sun_direction, float3(0.4f, 0.8f, 0.3f));

    float height_falloff = exp(-max(world_pos.y - fog_base_height, 0.0f) * fog_height_falloff);
    float global_density = max(fog_density, 0.0f) * height_falloff;
    float4 local = sample_local_fog(world_pos);
    float density = global_density + local.w;

    float cos_theta = dot(ray_dir, sun_dir);
    float phase = henyey_greenstein_phase(cos_theta, fog_anisotropy);
    float visibility = sample_shadow_visibility(world_pos, linear_z, sun_dir);
    if (cloud_shadow.w > 0.0f) {
        visibility *= sample_cloud_shadow(g_cloud_shadow, linear_clamp, cloud_shadow, sun_tint.w, world_pos, sun_dir);
    }

    float sun_elev = saturate(sun_dir.y * 0.5f + 0.5f);
    float3 sun_radiance = float3(1.0f, 0.94f, 0.86f) * (0.15f * max(sun_intensity, 0.0f)) * sun_tint.rgb;
    float3 ambient_fog = float3(0.16f, 0.22f, 0.32f) * (0.25f + 0.75f * sun_elev);

    float3 global_scatter = float3(global_density * 0.85f, global_density * 0.85f, global_density * 0.85f);
    float3 local_scatter = local.xyz * 0.85f;
    // Local volumes (mist, smoke) take their ambient from the sky, whose radiance is in sun_intensity
    // units (atmosphere LUTs), so shaded smoke reads sky-lit instead of a dark blob. Global fog keeps
    // its fixed ambient.
    float3 local_ambient = ambient_fog * max(0.15f * max(sun_intensity, 0.0f), 1.0f);
    float3 ambient_in = (ambient_fog * global_scatter + local_ambient * local_scatter) * kInv4Pi;
    if (fog_sky_ambient > 0.0f) {
        // Sky-lit fog: the sky radiance (already in the scene's HDR units, like the Sky-SH IBL on
        // surfaces) scattered toward the camera; global and local media alike.
        ambient_in = sky_ambient_radiance(ray_dir, fog_anisotropy) * fog_sky_ambient * (global_scatter + local_scatter);
    }
    float3 in_scatter = sun_radiance * visibility * phase * (global_scatter + local_scatter) + ambient_in;

    out_froxel_scatter[gid] = float4(sanitize_hdr(in_scatter), density);
}
