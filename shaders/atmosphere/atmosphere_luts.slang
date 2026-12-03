#include "atmosphere_common.slang"

// ECR-G07 Hillaire 2020 LUTs: transmittance (256x64) and multi-scattering (32x32) when the
// atmosphere changes, Sky-View (192x108) and Aerial Perspective (32^3) every frame.

[[vk::binding(0, 0)]]
cbuffer AtmoLutConstants {
    AtmosphereGpu atmo;
    float4x4 inv_view_proj; // aerial perspective froxels
    float4 camera_pos_m;    // xyz: camera world position (m)
    uint4 dims;             // xy: output size, z: slices
};

[[vk::binding(1, 0)]] Texture2D<float4> g_transmittance;
[[vk::binding(2, 0)]] Texture2D<float4> g_multi_scatter;
[[vk::binding(3, 0)]] SamplerState g_linear_clamp;
[[vk::binding(4, 0)]] [[vk::image_format("rgba16f")]] RWTexture2D<float4> g_out_2d;
[[vk::binding(5, 0)]] [[vk::image_format("rgba16f")]] RWTexture3D<float4> g_out_3d;

float3 camera_planet_pos() {
    return float3(0.0f, atmo.radii.z, 0.0f);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_transmittance(uint3 id : SV_DispatchThreadID) {
    if (id.x >= dims.x || id.y >= dims.y) {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5f) / float2(dims.xy);
    float view_height;
    float cos_zenith;
    atmo_transmittance_params(atmo, uv, view_height, cos_zenith);
    float3 o = float3(0.0f, view_height, 0.0f);
    float3 d = float3(sqrt(max(1.0f - cos_zenith * cos_zenith, 0.0f)), cos_zenith, 0.0f);
    float t_max = max(atmo_ray_sphere(o, d, atmo.radii.y), 0.0f);
    const uint kSteps = 40u;
    float dt = t_max / float(kSteps);
    float3 od = float3(0.0f, 0.0f, 0.0f);
    for (uint i = 0; i < kSteps; ++i) {
        float3 p = o + d * ((float(i) + 0.5f) * dt);
        od += atmo_medium(atmo, length(p) - atmo.radii.x).extinction * dt;
    }
    g_out_2d[id.xy] = float4(exp(-od), 1.0f);
}

// Psi_ms (Hillaire 2020 sec. 5.5): 64 directions x 20 steps of isotropic second-order scattering,
// with the infinite multiple-scattering series 1 / (1 - f_ms). Unit sun illuminance.
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_multi_scatter(uint3 id : SV_DispatchThreadID) {
    if (id.x >= dims.x || id.y >= dims.y) {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5f) / float2(dims.xy);
    float cos_sun = uv.x * 2.0f - 1.0f;
    float bottom = atmo.radii.x;
    float top = atmo.radii.y;
    float view_height = bottom + clamp(uv.y, 0.002f, 0.998f) * (top - bottom);
    float3 sun = float3(sqrt(max(1.0f - cos_sun * cos_sun, 0.0f)), cos_sun, 0.0f);
    float3 o = float3(0.0f, view_height, 0.0f);
    const float kIsoPhase = 1.0f / (4.0f * kAtmoPi);
    float3 l_sum = float3(0.0f, 0.0f, 0.0f);
    float3 f_sum = float3(0.0f, 0.0f, 0.0f);
    for (uint i = 0; i < 8u; ++i) {
        for (uint j = 0; j < 8u; ++j) {
            float theta = 2.0f * kAtmoPi * (float(i) + 0.5f) / 8.0f;
            float cos_phi = 1.0f - 2.0f * (float(j) + 0.5f) / 8.0f;
            float sin_phi = sqrt(max(1.0f - cos_phi * cos_phi, 0.0f));
            float3 d = float3(cos(theta) * sin_phi, cos_phi, sin(theta) * sin_phi);
            float t_ground = atmo_ray_sphere(o, d, bottom);
            float t_top = atmo_ray_sphere(o, d, top);
            float t_max = t_ground >= 0.0f ? t_ground : max(t_top, 0.0f);
            const uint kSteps = 20u;
            float dt = t_max / float(kSteps);
            float3 trans = float3(1.0f, 1.0f, 1.0f);
            float3 l = float3(0.0f, 0.0f, 0.0f);
            float3 f = float3(0.0f, 0.0f, 0.0f);
            for (uint k = 0; k < kSteps; ++k) {
                float3 p = o + d * ((float(k) + 0.5f) * dt);
                AtmoMedium m = atmo_medium(atmo, length(p) - bottom);
                float3 scat = m.scattering_r + float3(m.scattering_m);
                float3 t_sun = atmo_sun_transmittance_at(g_transmittance, g_linear_clamp, atmo, p, sun);
                float3 step_t = exp(-m.extinction * dt);
                float3 inv_ext = 1.0f / max(m.extinction, float3(1e-7f, 1e-7f, 1e-7f));
                l += trans * (scat * t_sun * kIsoPhase - scat * t_sun * kIsoPhase * step_t) * inv_ext;
                f += trans * (scat - scat * step_t) * inv_ext;
                trans *= step_t;
            }
            if (t_ground >= 0.0f) {
                float3 p = o + d * t_ground;
                float3 n = normalize(p);
                float3 t_sun = atmo_sample_transmittance(g_transmittance, g_linear_clamp, atmo, length(p), dot(n, sun));
                l += trans * t_sun * saturate(dot(n, sun)) * (atmo.misc.x / kAtmoPi);
            }
            l_sum += l;
            f_sum += f;
        }
    }
    float3 l2 = l_sum / 64.0f;
    float3 f_ms = f_sum / 64.0f;
    float3 psi = l2 / max(1.0f - f_ms, float3(1e-3f, 1e-3f, 1e-3f));
    g_out_2d[id.xy] = float4(psi, 1.0f);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void cs_sky_view(uint3 id : SV_DispatchThreadID) {
    if (id.x >= dims.x || id.y >= dims.y) {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5f) / float2(dims.xy);
    float cos_view;
    float cos_light_view;
    atmo_sky_view_params(atmo, uv, cos_view, cos_light_view);
    float sin_view = sqrt(max(1.0f - cos_view * cos_view, 0.0f));
    float3 d = float3(sin_view * cos_light_view, cos_view,
                      sin_view * sqrt(max(1.0f - cos_light_view * cos_light_view, 0.0f)));
    // Local frame: the sun's azimuth is +X (the LUT is symmetric around it).
    AtmosphereGpu a = atmo;
    float cos_sun = clamp(atmo.sun.y, -1.0f, 1.0f);
    a.sun.xyz = float3(sqrt(max(1.0f - cos_sun * cos_sun, 0.0f)), cos_sun, 0.0f);
    float3 o = camera_planet_pos();
    float t_ground = atmo_ray_sphere(o, d, a.radii.x);
    float t_top = atmo_ray_sphere(o, d, a.radii.y);
    float t_max = t_ground >= 0.0f ? t_ground : max(t_top, 0.0f);
    float3 trans;
    float3 l = atmo_integrate(g_transmittance, g_multi_scatter, g_linear_clamp, a, o, d, t_max, 30u, trans);
    if (t_ground >= 0.0f) {
        float3 p = o + d * t_ground;
        float3 n = normalize(p);
        float3 t_sun = atmo_sample_transmittance(g_transmittance, g_linear_clamp, a, length(p), dot(n, a.sun.xyz));
        l += trans * t_sun * saturate(dot(n, a.sun.xyz)) * (a.misc.x / kAtmoPi) * a.sun.w;
    }
    l += atmo.night.rgb;
    g_out_2d[id.xy] = float4(max(l, float3(0.0f, 0.0f, 0.0f)), 1.0f);
}

// One thread per froxel column: marches the camera ray and stores the cumulative in-scatter
// (rgb) and mean transmittance (a) at each slice centre, distance = max * ((s + 0.5) / slices)^2.
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_aerial_perspective(uint3 id : SV_DispatchThreadID) {
    if (id.x >= dims.x || id.y >= dims.y) {
        return;
    }
    float2 uv = (float2(id.xy) + 0.5f) / float2(dims.xy);
    float2 ndc = float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f);
    float4 far_h = mul(inv_view_proj, float4(ndc, 0.5f, 1.0f));
    float3 dir = normalize(far_h.xyz / far_h.w - camera_pos_m.xyz);
    if (!all(isfinite(dir))) {
        dir = float3(0.0f, 0.0f, -1.0f);
    }
    float3 o = camera_planet_pos();
    float max_km = atmo.misc.y * 0.001f;
    uint slices = dims.z;
    float3 radiance = float3(0.0f, 0.0f, 0.0f);
    float3 trans = float3(1.0f, 1.0f, 1.0f);
    float t_prev = 0.0f;
    for (uint s = 0; s < slices; ++s) {
        float w = (float(s) + 0.5f) / float(slices);
        float t = max_km * w * w;
        float3 seg_t;
        float3 p = o + dir * t_prev;
        // Keep the march above the ground: geometry never lies inside the planet.
        float h = length(p);
        if (h < atmo.radii.x + 1e-3f) {
            p *= (atmo.radii.x + 1e-3f) / max(h, 1e-6f);
        }
        float3 seg = atmo_integrate(g_transmittance, g_multi_scatter, g_linear_clamp, atmo, p, dir, t - t_prev, 2u, seg_t);
        radiance += trans * seg;
        trans *= seg_t;
        t_prev = t;
        g_out_3d[uint3(id.xy, s)] = float4(radiance, dot(trans, float3(1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f)));
    }
}
