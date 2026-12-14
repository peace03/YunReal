// ECR-G07 CPU side of the dynamic sky: input sanitizing, sun transmittance (same density profiles
// as shaders/atmosphere/atmosphere_common.slang) and the sun -> moon direct light hand-off.
#include "yunreal/render/pbr_passes.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace yr::render::atmosphere {

namespace {

constexpr f32 kDeg = std::numbers::pi_v<f32> / 180.0f;

[[nodiscard]] f32 fin(f32 v, f32 fallback, f32 lo, f32 hi) noexcept {
    return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}

[[nodiscard]] f32 smooth01(f32 e0, f32 e1, f32 x) noexcept {
    const f32 t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

ecs::SkyAtmosphere sanitize(const ecs::SkyAtmosphere& in) noexcept {
    const ecs::SkyAtmosphere d{};
    ecs::SkyAtmosphere s = in;
    s.sun_intensity = fin(in.sun_intensity, d.sun_intensity, 0.0f, 1.0e4f);
    for (usize i = 0; i < 3u; ++i) {
        s.rayleigh_scattering[i] = fin(in.rayleigh_scattering[i], d.rayleigh_scattering[i], 0.0f, 1.0e-3f);
    }
    s.mie_scattering = fin(in.mie_scattering, d.mie_scattering, 0.0f, 1.0e-3f);
    s.mie_anisotropy = fin(in.mie_anisotropy, d.mie_anisotropy, -0.95f, 0.95f);
    s.planet_radius_km = fin(in.planet_radius_km, d.planet_radius_km, 100.0f, 1.0e5f);
    s.atmosphere_height_km = fin(in.atmosphere_height_km, d.atmosphere_height_km, 5.0f, 1000.0f);
    s.ozone_density = fin(in.ozone_density, d.ozone_density, 0.0f, 10.0f);
    s.cloud_coverage = fin(in.cloud_coverage, d.cloud_coverage, 0.0f, 1.0f);
    s.cloud_type = fin(in.cloud_type, d.cloud_type, 0.0f, 1.0f);
    s.cloud_density = fin(in.cloud_density, d.cloud_density, 0.0f, 10.0f);
    s.cloud_base_m = fin(in.cloud_base_m, d.cloud_base_m, 0.0f, 20000.0f);
    s.cloud_thickness_m = fin(in.cloud_thickness_m, d.cloud_thickness_m, 10.0f, 20000.0f);
    s.cloud_wind = {fin(in.cloud_wind[0], 0.0f, -500.0f, 500.0f), fin(in.cloud_wind[1], 0.0f, -500.0f, 500.0f)};
    s.cloud_shadow_strength = fin(in.cloud_shadow_strength, d.cloud_shadow_strength, 0.0f, 1.0f);
    s.moon_intensity = fin(in.moon_intensity, d.moon_intensity, 0.0f, 1.0f);
    s.sky_intensity = fin(in.sky_intensity, d.sky_intensity, 0.0f, 1000.0f);
    for (usize i = 0; i < 3u; ++i) {
        s.sky_tint[i] = fin(in.sky_tint[i], d.sky_tint[i], 0.0f, 1000.0f);
    }
    s.ibl_intensity = fin(in.ibl_intensity, d.ibl_intensity, 0.0f, 1000.0f);
    s.time_of_day_h = std::isfinite(in.time_of_day_h) ? std::min(in.time_of_day_h, 24.0f) : d.time_of_day_h;
    s.latitude_deg = fin(in.latitude_deg, d.latitude_deg, -90.0f, 90.0f);
    s.day_of_year = fin(in.day_of_year, d.day_of_year, 1.0f, 366.0f);
    s.north_heading_deg = fin(in.north_heading_deg, d.north_heading_deg, -3600.0f, 3600.0f);
    return s;
}

std::optional<std::array<f32, 3>> solar_direction(const ecs::SkyAtmosphere& sky_in) noexcept {
    const ecs::SkyAtmosphere sky = sanitize(sky_in);
    if (!(sky.time_of_day_h >= 0.0f)) {
        return std::nullopt;
    }
    // Declination (Cooper) and hour angle of local solar time; east / north / up components.
    const f64 decl = -23.44 * static_cast<f64>(kDeg) *
                     std::cos(2.0 * std::numbers::pi / 365.0 * (static_cast<f64>(sky.day_of_year) + 10.0));
    const f64 hour = (static_cast<f64>(sky.time_of_day_h) - 12.0) * 15.0 * static_cast<f64>(kDeg);
    const f64 lat = static_cast<f64>(sky.latitude_deg) * static_cast<f64>(kDeg);
    const f64 east = -std::cos(decl) * std::sin(hour);
    const f64 north = std::cos(lat) * std::sin(decl) - std::sin(lat) * std::cos(decl) * std::cos(hour);
    const f64 up = std::sin(lat) * std::sin(decl) + std::cos(lat) * std::cos(decl) * std::cos(hour);
    // North = yaw(heading) * (0, 0, -1), east = yaw(heading) * (1, 0, 0) (Transform yaw sense).
    const f64 yaw = static_cast<f64>(sky.north_heading_deg) * static_cast<f64>(kDeg);
    const f64 sy = std::sin(yaw);
    const f64 cy = std::cos(yaw);
    const f64 x = east * cy - north * sy;
    const f64 z = -east * sy - north * cy;
    const f64 len = std::sqrt(x * x + up * up + z * z);
    if (!(len > 0.0)) {
        return std::nullopt;
    }
    return std::array<f32, 3>{static_cast<f32>(x / len), static_cast<f32>(up / len), static_cast<f32>(z / len)};
}

Vec3 sun_transmittance(const ecs::SkyAtmosphere& sky_in, f32 elevation_rad, f32 altitude_m) noexcept {
    const ecs::SkyAtmosphere sky = sanitize(sky_in);
    const f32 elev = std::isfinite(elevation_rad) ? std::clamp(elevation_rad, -0.5f * std::numbers::pi_v<f32>,
                                                               0.5f * std::numbers::pi_v<f32>)
                                                  : 0.0f;
    // The disc sinks below the horizon over +-1 deg; the path itself is evaluated just above it.
    const f32 fade = smooth01(-1.0f * kDeg, 1.0f * kDeg, elev);
    if (fade <= 0.0f) {
        return Vec3(0.0f);
    }
    const f32 e = std::max(elev, 0.5f * kDeg);
    const f64 r_ground = sky.planet_radius_km;
    const f64 r_top = r_ground + sky.atmosphere_height_km;
    const f64 h0 = std::clamp(std::isfinite(altitude_m) ? altitude_m * 0.001 : 0.0, 0.0,
                              0.95 * sky.atmosphere_height_km);
    const f64 oy = r_ground + h0;
    const f64 dx = std::cos(e);
    const f64 dy = std::sin(e);
    // Distance to the top sphere from (0, oy) along (dx, dy).
    const f64 b = oy * dy;
    const f64 c = oy * oy - r_top * r_top;
    const f64 t_max = -b + std::sqrt(std::max(b * b - c, 0.0));
    constexpr int kSteps = 64;
    const f64 dt = t_max / kSteps;
    f64 od_r = 0.0;
    f64 od_m = 0.0;
    f64 od_o = 0.0;
    for (int i = 0; i < kSteps; ++i) {
        const f64 t = (i + 0.5) * dt;
        const f64 px = dx * t;
        const f64 py = oy + dy * t;
        const f64 h = std::max(std::sqrt(px * px + py * py) - r_ground, 0.0);
        od_r += std::exp(-h / 8.0) * dt;
        od_m += std::exp(-h / 1.2) * dt;
        od_o += std::max(0.0, 1.0 - std::abs(h - 25.0) / 15.0) * dt;
    }
    constexpr std::array<f64, 3> kOzone{0.650e-3, 1.881e-3, 0.085e-3};
    Vec3 out(0.0f);
    for (int ch = 0; ch < 3; ++ch) {
        const f64 tau = sky.rayleigh_scattering[ch] * 1000.0 * od_r + sky.mie_scattering * 1.11 * 1000.0 * od_m +
                        kOzone[ch] * sky.ozone_density * od_o;
        out[ch] = static_cast<f32>(std::exp(-tau)) * fade;
    }
    return glm::clamp(out, Vec3(0.0f), Vec3(1.0f));
}

f32 moon_weight(f32 sun_elevation_rad) noexcept {
    if (!std::isfinite(sun_elevation_rad)) {
        return 0.0f;
    }
    return 1.0f - smooth01(-10.0f * kDeg, -4.0f * kDeg, sun_elevation_rad);
}

DirectLight direct_light(const ecs::SkyAtmosphere& sky_in, const std::array<f32, 3>& sun_to_sky) noexcept {
    const ecs::SkyAtmosphere sky = sanitize(sky_in);
    Vec3 l(sun_to_sky[0], sun_to_sky[1], sun_to_sky[2]);
    const f32 len = glm::length(l);
    l = (std::isfinite(len) && len > 1e-6f) ? l / len : glm::normalize(Vec3(0.4f, 0.8f, 0.3f));
    const f32 elev = std::asin(std::clamp(l.y, -1.0f, 1.0f));
    const f32 moon = moon_weight(elev);
    if (moon > 0.0f) {
        // Sun transmittance is already 0 below -1 deg, so the hand-off is continuous (both 0).
        constexpr Vec3 kMoonColor(0.55f, 0.65f, 1.0f);
        const Vec3 c = kMoonColor * (sky.moon_intensity * moon);
        return {.direction_to_light = {-l.x, -l.y, -l.z}, .color_scale = {c.x, c.y, c.z}, .moon = true};
    }
    const Vec3 t = sun_transmittance(sky, elev);
    return {.direction_to_light = {l.x, l.y, l.z}, .color_scale = {t.x, t.y, t.z}, .moon = false};
}

} // namespace yr::render::atmosphere
