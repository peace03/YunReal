#include "postfx_common.slang"
#include "../atmosphere/atmosphere_common.slang"

[[vk::binding(0, 0)]]
cbuffer SkyConstants {
    float4x4 inv_view_proj;
    float3 camera_pos;
    float sun_intensity;
    float3 sun_direction;
    float mie_scattering;
    float3 rayleigh_scattering;
    float mie_anisotropy;
    float planet_radius_km;
    float atmosphere_height_km;
    float ozone_density;
    uint width;
    uint height;
    float aerial_perspective_strength;
    uint keep_background;
    uint dynamic_flags; // ECR-G07 bit0: Hillaire LUT sky + aerial perspective, bit1: composite clouds
    AtmosphereGpu atmo;
    float4 sky_scale; // rgb: visible sky radiance scale (SkyAtmosphere sky_intensity * sky_tint)
};

[[vk::binding(1, 0)]]
Texture2D<float4> in_hdr;

[[vk::binding(2, 0)]]
Texture2D<float> in_depth;

[[vk::binding(3, 0)]]
[[vk::image_format("rgba16f")]]
RWTexture2D<float4> out_hdr;

[[vk::binding(4, 0)]] Texture2D<float4> g_sky_view_lut;
[[vk::binding(5, 0)]] Texture2D<float4> g_transmittance_lut;
[[vk::binding(6, 0)]] Texture3D<float4> g_aerial_lut;
[[vk::binding(7, 0)]] SamplerState g_lut_sampler;
[[vk::binding(8, 0)]] Texture2D<float4> g_clouds; // rgb in-scatter, a transmittance

// Sky-View LUT + sun disc attenuated by the transmittance LUT (no disc below the horizon).
float3 dynamic_sky_radiance(float3 ray_dir) {
    float3 sky = atmo_sky_view_radiance(g_sky_view_lut, g_lut_sampler, atmo, ray_dir);
    float3 sun_dir = safe_normalize(atmo.sun.xyz, float3(0.4f, 0.8f, 0.3f));
    float disc = smoothstep(0.99985f, 0.99996f, dot(ray_dir, sun_dir));
    float3 cam = float3(0.0f, atmo.radii.z, 0.0f);
    if (disc > 0.0f && atmo_ray_sphere(cam, ray_dir, atmo.radii.x) < 0.0f) {
        float3 t = atmo_sample_transmittance(g_transmittance_lut, g_lut_sampler, atmo, atmo.radii.z, ray_dir.y);
        sky += t * disc * max(atmo.sun.w, 0.0f) * 8.0f;
    }
    return sanitize_hdr(sky);
}

float3 composite_clouds(uint2 px, float3 background) {
    if ((dynamic_flags & 2u) == 0u) {
        return background;
    }
    float4 c = g_clouds.Load(int3(px, 0));
    return sanitize_hdr(background * saturate(c.a) + c.rgb);
}

float2 ray_sphere_intersect(float3 ro, float3 rd, float radius) {
    float b = dot(ro, rd);
    float c = dot(ro, ro) - radius * radius;
    float disc = b * b - c;
    if (disc < 0.0f) {
        return float2(-1.0f, -1.0f);
    }
    float s = sqrt(disc);
    return float2(-b - s, -b + s);
}

void evaluate_atmosphere_densities(float altitude_km, out float d_rayleigh, out float d_mie, out float d_ozone) {
    float h = max(altitude_km, 0.0f);
    d_rayleigh = exp(-h / 8.0f);
    d_mie = exp(-h / 1.2f);
    d_ozone = max(0.0f, 1.0f - abs(h - 25.0f) / 15.0f) * max(ozone_density, 0.0f);
}

float3 compute_sun_transmittance(float3 sample_pos, float3 sun_dir, float r_planet, float r_atmo,
                                 float3 beta_r, float3 beta_m_ext, float3 beta_o) {
    float2 hit_atmo = ray_sphere_intersect(sample_pos, sun_dir, r_atmo);
    if (hit_atmo.y <= 0.0f) {
        return float3(1.0f, 1.0f, 1.0f);
    }
    float2 hit_ground = ray_sphere_intersect(sample_pos, sun_dir, r_planet);
    if (hit_ground.x > 0.0f) {
        return float3(0.0f, 0.0f, 0.0f);
    }

    const int kSunSteps = 6;
    float step_len = hit_atmo.y / float(kSunSteps);
    float od_r = 0.0f;
    float od_m = 0.0f;
    float od_o = 0.0f;

    for (int i = 0; i < kSunSteps; ++i) {
        float t = (float(i) + 0.5f) * step_len;
        float3 p = sample_pos + sun_dir * t;
        float alt = length(p) - r_planet;
        float dr, dm, do3;
        evaluate_atmosphere_densities(alt, dr, dm, do3);
        od_r += dr * step_len;
        od_m += dm * step_len;
        od_o += do3 * step_len;
    }

    float3 tau = beta_r * od_r + beta_m_ext * od_m + beta_o * od_o;
    return exp(-tau);
}

float3 evaluate_sky_radiance(float3 ray_dir, bool include_sun_disc) {
    float r_planet = max(planet_radius_km, 100.0f);
    float h_atmo = max(atmosphere_height_km, 5.0f);
    float r_atmo = r_planet + h_atmo;

    // Convert m^-1 coefficients to km^-1 for consistent kilometer-scale integration.
    float3 beta_r = max(rayleigh_scattering, 0.0f) * 1000.0f;
    float3 beta_m_scat = float3(max(mie_scattering, 0.0f)) * 1000.0f;
    float3 beta_m_ext = beta_m_scat * 1.11f;
    float3 beta_o = float3(0.650e-3f, 1.881e-3f, 0.085e-3f);

    float3 sun_dir = safe_normalize(sun_direction, float3(0.4f, 0.8f, 0.3f));
    float cam_alt_km = max(camera_pos.y * 0.001f, 0.05f);
    float3 ro = float3(0.0f, r_planet + min(cam_alt_km, h_atmo * 0.95f), 0.0f);

    // Gently lift downward rays toward horizon for seamless ground-hemisphere scattering.
    float below_horizon = saturate(-ray_dir.y * 6.0f);
    float3 eval_dir = safe_normalize(float3(ray_dir.x, max(ray_dir.y, 0.01f), ray_dir.z), float3(0.0f, 1.0f, 0.0f));

    float2 hit_atmo = ray_sphere_intersect(ro, eval_dir, r_atmo);
    if (hit_atmo.y <= 0.0f) {
        return float3(0.0f, 0.0f, 0.0f);
    }

    float t_min = max(hit_atmo.x, 0.0f);
    float t_max = hit_atmo.y;
    const int kViewSteps = 16;
    float step_len = (t_max - t_min) / float(kViewSteps);

    float cos_theta = dot(eval_dir, sun_dir);
    float phase_r = rayleigh_phase(cos_theta);
    float phase_m = henyey_greenstein_phase(cos_theta, mie_anisotropy);

    float3 accum_scatter = float3(0.0f, 0.0f, 0.0f);
    float3 view_transmittance = float3(1.0f, 1.0f, 1.0f);

    // Approximate isotropic multi-scattering albedo based on sun elevation.
    float sun_elev = saturate(sun_dir.y * 0.5f + 0.5f);
    float3 multi_scatter_albedo = float3(0.18f, 0.28f, 0.45f) * (0.15f + 0.85f * sun_elev);

    for (int i = 0; i < kViewSteps; ++i) {
        float t = t_min + (float(i) + 0.5f) * step_len;
        float3 p = ro + eval_dir * t;
        float alt = length(p) - r_planet;

        float dr, dm, do3;
        evaluate_atmosphere_densities(alt, dr, dm, do3);

        float3 sigma_s_r = beta_r * dr;
        float3 sigma_s_m = beta_m_scat * dm;
        float3 sigma_t = sigma_s_r + beta_m_ext * dm + beta_o * do3;

        float3 sun_trans = compute_sun_transmittance(p, sun_dir, r_planet, r_atmo, beta_r, beta_m_ext, beta_o);
        float3 single_scatter = (sigma_s_r * phase_r + sigma_s_m * phase_m) * sun_trans;
        float3 approx_multi = (sigma_s_r + sigma_s_m) * multi_scatter_albedo * kInv4Pi;
        float3 in_scatter = (single_scatter + approx_multi) * max(sun_intensity, 0.0f);

        float3 step_trans = exp(-sigma_t * step_len);
        float3 safe_sigma = max(sigma_t, 1e-6f);
        float3 integ = (in_scatter - in_scatter * step_trans) / safe_sigma;

        accum_scatter += view_transmittance * integ;
        view_transmittance *= step_trans;
    }

    // Subtle solar disc attenuated by atmospheric transmittance.
    float sun_disc = include_sun_disc ? smoothstep(0.99985f, 0.99996f, dot(ray_dir, sun_dir)) : 0.0f;
    accum_scatter += view_transmittance * sun_disc * max(sun_intensity, 0.0f) * 8.0f;

    // Ground hemisphere shading below the horizon.
    float3 ground_color = float3(0.08f, 0.075f, 0.068f) * max(sun_intensity, 0.0f) * (0.04f + 0.10f * saturate(sun_dir.y));
    float3 sky = lerp(accum_scatter, ground_color, below_horizon);
    return sanitize_hdr(sky);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_sky_atmosphere(uint3 gid : SV_DispatchThreadID) {
    if (gid.x >= width || gid.y >= height) {
        return;
    }

    float4 existing = in_hdr.Load(int3(gid.xy, 0));
    uint depth_w = 1u;
    uint depth_h = 1u;
    in_depth.GetDimensions(depth_w, depth_h);
    int2 depth_coord = min(int2(gid.xy), int2(max(int(depth_w) - 1, 0), max(int(depth_h) - 1, 0)));
    float depth = in_depth.Load(int3(depth_coord, 0));
    float2 uv = (float2(gid.xy) + 0.5f) / float2(float(width), float(height));
    float3 ray_dir = reconstruct_world_ray(uv, inv_view_proj, camera_pos);

    if (is_far_depth(depth)) {
        if ((dynamic_flags & 1u) != 0u) {
            out_hdr[gid.xy] = float4(composite_clouds(gid.xy, dynamic_sky_radiance(ray_dir) * sky_scale.rgb), 1.0f);
        } else if (keep_background != 0u) {
            out_hdr[gid.xy] = float4(composite_clouds(gid.xy, sanitize_hdr(existing.rgb)), existing.a);
        } else {
            out_hdr[gid.xy] = float4(composite_clouds(gid.xy, evaluate_sky_radiance(ray_dir, true) * sky_scale.rgb), 1.0f);
        }
        return;
    }

    // Aerial perspective: Beer-Lambert extinction toward the camera with in-scatter taken from the
    // horizon-lifted sky radiance (sea-level Rayleigh + Mie coefficients, metres).
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 world_h = mul(inv_view_proj, float4(ndc, depth, 1.0f));
    float3 world_pos = world_h.xyz / max(abs(world_h.w), 1e-6f);
    float dist = length(world_pos - camera_pos) * max(aerial_perspective_strength, 0.0f);
    if ((dynamic_flags & 1u) != 0u) {
        // Aerial perspective froxels: slice centre s holds distance max * ((s + 0.5) / slices)^2;
        // the first half slice blends from identity so the camera position is untouched.
        float3 surface_d = sanitize_hdr(existing.rgb);
        float w = sqrt(saturate(dist / max(atmo.misc.y, 1.0f)));
        float4 ap = g_aerial_lut.SampleLevel(g_lut_sampler, float3(uv, w), 0.0f);
        ap = lerp(float4(0.0f, 0.0f, 0.0f, 1.0f), ap, saturate(w * atmo.misc.z * 2.0f));
        out_hdr[gid.xy] = float4(sanitize_hdr(surface_d * saturate(ap.a) + ap.rgb), existing.a);
        return;
    }
    float3 sigma_t = max(rayleigh_scattering, 0.0f) + float3(max(mie_scattering, 0.0f) * 1.11f);
    float3 transmittance = exp(-sigma_t * dist);
    float3 surface = sanitize_hdr(existing.rgb);
    if (max(1.0f - transmittance.b, 1.0f - transmittance.r) < (1.0f / 1024.0f)) {
        out_hdr[gid.xy] = float4(surface, existing.a); // Too close to matter: skip the sky march.
        return;
    }
    float3 horizon_dir = safe_normalize(float3(ray_dir.x, max(ray_dir.y, 0.0f), ray_dir.z), float3(0.0f, 0.0f, -1.0f));
    float3 in_scatter = evaluate_sky_radiance(horizon_dir, false);
    out_hdr[gid.xy] = float4(sanitize_hdr(surface * transmittance + in_scatter * (1.0f - transmittance)), existing.a);
}
