#pragma once

// ECR-G07 Hillaire 2020 atmosphere: shared parameters, media, LUT parameterizations and lookups.
// Distances in km, scattering coefficients in 1/km, radiance in SkyAtmosphere::sun_intensity units.
// Density profiles match render::atmosphere::sun_transmittance (Rayleigh 8 km, Mie 1.2 km, ozone
// tent 10-40 km). Y is up; the camera sits at (0, view_height, 0) above the planet centre.

static const float kAtmoPi = 3.14159265358979323846f;

// Mirror of pbr_detail::AtmosphereGpu (all float4, 96 bytes).
struct AtmosphereGpu {
    float4 radii;    // x: bottom radius, y: top radius, z: camera view height, w: Mie g
    float4 rayleigh; // xyz: Rayleigh scattering, w: Mie scattering
    float4 ozone;    // xyz: ozone absorption (density applied), w: Mie extinction
    float4 sun;      // xyz: unit vector toward the sun, w: sun_intensity
    float4 misc;     // x: ground albedo, y: aerial max distance (m), z: aerial slices, w: unused
    float4 night;    // rgb: night sky radiance floor (moonlit), w: unused
};

struct AtmoMedium {
    float3 scattering_r;
    float scattering_m;
    float3 extinction;
};

AtmoMedium atmo_medium(AtmosphereGpu a, float height_km) {
    float h = max(height_km, 0.0f);
    float dr = exp(-h / 8.0f);
    float dm = exp(-h / 1.2f);
    float dozone = max(0.0f, 1.0f - abs(h - 25.0f) / 15.0f);
    AtmoMedium m;
    m.scattering_r = a.rayleigh.xyz * dr;
    m.scattering_m = a.rayleigh.w * dm;
    m.extinction = m.scattering_r + float3(a.ozone.w * dm) + a.ozone.xyz * dozone;
    return m;
}

float atmo_rayleigh_phase(float c) {
    return 3.0f / (16.0f * kAtmoPi) * (1.0f + c * c);
}

float atmo_cornette_shanks_phase(float g, float c) {
    float k = 3.0f / (8.0f * kAtmoPi) * (1.0f - g * g) / (2.0f + g * g);
    return k * (1.0f + c * c) / pow(max(1.0f + g * g - 2.0f * g * c, 1e-4f), 1.5f);
}

// Numerically stable nearest positive hit of a sphere (radius r, centre origin); -1 when missed.
float atmo_ray_sphere(float3 o, float3 d, float r) {
    float b = dot(o, d);
    float c = dot(o, o) - r * r;
    float disc = b * b - c;
    if (disc < 0.0f) {
        return -1.0f;
    }
    float s = sqrt(disc);
    float q = -b - (b >= 0.0f ? s : -s); // q = -(b + sign(b) s)
    float t0 = q;
    float t1 = (abs(q) > 1e-12f) ? c / q : 0.0f;
    float tn = min(t0, t1);
    float tf = max(t0, t1);
    if (tf < 0.0f) {
        return -1.0f;
    }
    return tn >= 0.0f ? tn : tf;
}

// ---- Transmittance LUT (Bruneton parameterization: x = distance to the top, y = height) ----
float2 atmo_transmittance_uv(AtmosphereGpu a, float view_height, float cos_zenith) {
    float bottom = a.radii.x;
    float top = a.radii.y;
    float H = sqrt(max(0.0f, top * top - bottom * bottom));
    float rho = sqrt(max(0.0f, view_height * view_height - bottom * bottom));
    float disc = view_height * view_height * (cos_zenith * cos_zenith - 1.0f) + top * top;
    float d = max(0.0f, -view_height * cos_zenith + sqrt(max(disc, 0.0f)));
    float d_min = top - view_height;
    float d_max = rho + H;
    return float2((d - d_min) / max(d_max - d_min, 1e-6f), rho / max(H, 1e-6f));
}

void atmo_transmittance_params(AtmosphereGpu a, float2 uv, out float view_height, out float cos_zenith) {
    float bottom = a.radii.x;
    float top = a.radii.y;
    float H = sqrt(max(0.0f, top * top - bottom * bottom));
    float rho = H * uv.y;
    view_height = sqrt(rho * rho + bottom * bottom);
    float d_min = top - view_height;
    float d_max = rho + H;
    float d = d_min + uv.x * (d_max - d_min);
    cos_zenith = d <= 0.0f ? 1.0f : (H * H - rho * rho - d * d) / (2.0f * view_height * d);
    cos_zenith = clamp(cos_zenith, -1.0f, 1.0f);
}

float3 atmo_sample_transmittance(Texture2D<float4> lut, SamplerState s, AtmosphereGpu a,
                                 float view_height, float cos_zenith) {
    return lut.SampleLevel(s, atmo_transmittance_uv(a, view_height, cos_zenith), 0.0f).rgb;
}

// Sun transmittance at `p` (planet-centred km), 0 inside the planet's shadow.
float3 atmo_sun_transmittance_at(Texture2D<float4> lut, SamplerState s, AtmosphereGpu a, float3 p, float3 sun) {
    float h = length(p);
    float3 up = p / max(h, 1e-6f);
    if (atmo_ray_sphere(p, sun, a.radii.x) >= 0.0f) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    return atmo_sample_transmittance(lut, s, a, h, dot(sun, up));
}

// ---- Multi-scattering LUT: x = cos(sun zenith) * 0.5 + 0.5, y = normalized height ----
float3 atmo_sample_multi_scatter(Texture2D<float4> lut, SamplerState s, AtmosphereGpu a, float view_height,
                                 float cos_sun_zenith) {
    float2 uv = float2(cos_sun_zenith * 0.5f + 0.5f,
                       saturate((view_height - a.radii.x) / max(a.radii.y - a.radii.x, 1e-3f)));
    return lut.SampleLevel(s, uv, 0.0f).rgb;
}

// ---- Sky-View LUT (non-linear latitude around the horizon, azimuth relative to the sun) ----
void atmo_sky_view_params(AtmosphereGpu a, float2 uv, out float cos_view_zenith, out float cos_light_view) {
    float view_height = a.radii.z;
    float v_horizon = sqrt(max(view_height * view_height - a.radii.x * a.radii.x, 0.0f));
    float beta = acos(clamp(v_horizon / view_height, -1.0f, 1.0f));
    float zenith_horizon = kAtmoPi - beta;
    if (uv.y < 0.5f) {
        float coord = 1.0f - 2.0f * uv.y;
        coord = 1.0f - coord * coord;
        cos_view_zenith = cos(zenith_horizon * coord);
    } else {
        float coord = uv.y * 2.0f - 1.0f;
        cos_view_zenith = cos(zenith_horizon + beta * coord * coord);
    }
    float cx = uv.x * uv.x;
    cos_light_view = -(cx * 2.0f - 1.0f);
}

float2 atmo_sky_view_uv(AtmosphereGpu a, bool hits_ground, float cos_view_zenith, float cos_light_view) {
    float view_height = a.radii.z;
    float v_horizon = sqrt(max(view_height * view_height - a.radii.x * a.radii.x, 0.0f));
    float beta = acos(clamp(v_horizon / view_height, -1.0f, 1.0f));
    float zenith_horizon = kAtmoPi - beta;
    float view_zenith = acos(clamp(cos_view_zenith, -1.0f, 1.0f));
    float2 uv;
    if (!hits_ground) {
        float coord = 1.0f - saturate(view_zenith / zenith_horizon);
        uv.y = (1.0f - sqrt(coord)) * 0.5f;
    } else {
        float coord = saturate((view_zenith - zenith_horizon) / max(beta, 1e-5f));
        uv.y = sqrt(coord) * 0.5f + 0.5f;
    }
    uv.x = sqrt(saturate(-cos_light_view * 0.5f + 0.5f));
    return uv;
}

// Sky radiance toward `dir` (world, unit) from the Sky-View LUT; no sun disc.
float3 atmo_sky_view_radiance(Texture2D<float4> lut, SamplerState s, AtmosphereGpu a, float3 dir) {
    float3 cam = float3(0.0f, a.radii.z, 0.0f);
    bool hits_ground = atmo_ray_sphere(cam, dir, a.radii.x) >= 0.0f;
    float2 dxz = dir.xz;
    float2 sxz = a.sun.xz;
    float cos_light_view = (dot(dxz, dxz) > 1e-8f && dot(sxz, sxz) > 1e-8f)
                               ? dot(normalize(dxz), normalize(sxz))
                               : 1.0f;
    return lut.SampleLevel(s, atmo_sky_view_uv(a, hits_ground, dir.y, cos_light_view), 0.0f).rgb;
}

// Single + multiple scattering (Psi_ms LUT) along a ray of length t_max from `o`, `steps` midpoint
// samples. Returns in-scattered radiance (sun_intensity units); `trans` receives the transmittance.
float3 atmo_integrate(Texture2D<float4> trans_lut, Texture2D<float4> ms_lut, SamplerState s, AtmosphereGpu a,
                      float3 o, float3 d, float t_max, uint steps, out float3 trans) {
    float3 sun = a.sun.xyz;
    float c = dot(d, sun);
    float phase_r = atmo_rayleigh_phase(c);
    float phase_m = atmo_cornette_shanks_phase(a.radii.w, c);
    float3 radiance = float3(0.0f, 0.0f, 0.0f);
    trans = float3(1.0f, 1.0f, 1.0f);
    float dt = t_max / float(max(steps, 1u));
    for (uint i = 0; i < steps; ++i) {
        float3 p = o + d * ((float(i) + 0.5f) * dt);
        float h = length(p);
        AtmoMedium m = atmo_medium(a, h - a.radii.x);
        float3 up = p / max(h, 1e-6f);
        float cos_sun = dot(sun, up);
        float3 t_sun = atmo_sun_transmittance_at(trans_lut, s, a, p, sun);
        float3 psi = atmo_sample_multi_scatter(ms_lut, s, a, h, cos_sun);
        float3 scat = m.scattering_r + float3(m.scattering_m);
        float3 S = (m.scattering_r * phase_r + float3(m.scattering_m * phase_m)) * t_sun + scat * psi;
        float3 step_t = exp(-m.extinction * dt);
        float3 integ = (S - S * step_t) / max(m.extinction, float3(1e-7f, 1e-7f, 1e-7f));
        radiance += trans * integ;
        trans *= step_t;
    }
    return radiance * a.sun.w;
}
