// Open-ocean FFT options (opt-in): wind/fetch-driven sea state (JONSWAP fetch-limited, Phillips),
// tile-repetition breakup (detiling) and shallow-water wave fade toward the shore.
#include "test_pbr_water_rig.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>

using namespace yr;

namespace {

constexpr f32 kTwoPi = 2.0f * std::numbers::pi_v<f32>;

f64 h0_energy(const std::vector<f32>& h0) {
    f64 e = 0.0;
    for (usize i = 0; i < h0.size(); i += 4u) e += static_cast<f64>(h0[i]) * h0[i] + static_cast<f64>(h0[i + 1u]) * h0[i + 1u];
    return e;
}

/// World Y of the displaced water surface written into the depth buffer at pixel (x, y).
f32 surface_y(const water_test::Frame& f, const render::PbrCameraData& cam, u32 x, u32 y) {
    const Mat4 inv = glm::make_mat4(cam.inv_view_proj.data());
    const f32 nx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(cam.width) * 2.0f - 1.0f;
    const f32 ny = 1.0f - (static_cast<f32>(y) + 0.5f) / static_cast<f32>(cam.height) * 2.0f;
    const Vec4 p = inv * Vec4(nx, ny, f.depth_at(x, y), 1.0f);
    return p.y / p.w;
}

/// Pearson correlation of surface heights along image rows at a horizontal lag of `lag_px` pixels.
f64 row_lag_correlation(const water_test::Frame& f, const render::PbrCameraData& cam, u32 lag_px) {
    f64 sa = 0.0, sb = 0.0, saa = 0.0, sbb = 0.0, sab = 0.0;
    f64 n = 0.0;
    for (u32 y = 4; y + 4u < cam.height; ++y) {
        for (u32 x = 4; x + lag_px + 4u < cam.width; ++x) {
            const f64 a = surface_y(f, cam, x, y);
            const f64 b = surface_y(f, cam, x + lag_px, y);
            sa += a;
            sb += b;
            saa += a * a;
            sbb += b * b;
            sab += a * b;
            n += 1.0;
        }
    }
    const f64 cov = sab / n - (sa / n) * (sb / n);
    const f64 va = saa / n - (sa / n) * (sa / n);
    const f64 vb = sbb / n - (sb / n) * (sb / n);
    return cov / std::sqrt(std::max(va * vb, 1e-30));
}

f64 height_rms(const water_test::Frame& f, const render::PbrCameraData& cam) {
    f64 s = 0.0, ss = 0.0, n = 0.0;
    for (u32 y = 4; y + 4u < cam.height; ++y) {
        for (u32 x = 4; x + 4u < cam.width; ++x) {
            const f64 h = surface_y(f, cam, x, y);
            s += h;
            ss += h * h;
            n += 1.0;
        }
    }
    return std::sqrt(std::max(ss / n - (s / n) * (s / n), 0.0));
}

/// 64 m seabed (sample 0 at world -32): +0.5 m shore at world x <= -16, ramping to -10.5 m at x >= +16.
f32 ramp_height(f32 local_x, f32) {
    return std::clamp(0.5f - 11.0f * ((local_x - 16.0f) / 32.0f), -10.5f, 0.5f);
}

} // namespace

TEST_CASE("Sea state: manual keeps its inputs, JONSWAP grows with wind and fetch up to Pierson-Moskowitz",
          "[pbr][water][ocean][cpu]") {
    render::PbrWaterData w{.wave_height_m = 0.6f, .wave_length_m = 40.0f, .wind_speed_mps = 8.0f};
    auto s = render::water::sea_state(w);
    CHECK(s.wavelength_m == 40.0f);
    CHECK(s.hs_m == 0.6f);

    // Hasselmann 1973 at U = 8 m/s, F = 100 km: omega_p ~ 1.09 rad/s (lambda ~ 52 m), Hs ~ 1.29 m.
    w.wave_spectrum = render::WaterSpectrum::Jonswap;
    w.fetch_km = 100.0f;
    s = render::water::sea_state(w);
    CHECK(std::abs(s.wavelength_m - 52.2f) < 1.5f);
    CHECK(std::abs(s.hs_m - 1.29f) < 0.05f);
    const auto mid = s;
    w.fetch_km = 10.0f;
    s = render::water::sea_state(w);
    CHECK(s.wavelength_m < mid.wavelength_m);
    CHECK(s.hs_m < mid.hs_m);
    w.fetch_km = 100.0f;
    w.wind_speed_mps = 14.0f;
    s = render::water::sea_state(w);
    CHECK(s.wavelength_m > mid.wavelength_m);
    CHECK(s.hs_m > mid.hs_m);
    // Unlimited fetch saturates at the fully developed sea: Hs = 0.21 U^2 / g.
    w.fetch_km = 1.0e6f;
    s = render::water::sea_state(w);
    CHECK(std::abs(s.hs_m - 0.21f * 14.0f * 14.0f / 9.81f) < 0.01f);
    CHECK(std::abs(s.wavelength_m - kTwoPi * 9.81f / std::pow(0.855f * 9.81f / 14.0f, 2.0f)) < 0.5f);
    // Calm and garbage input: no waves, finite wavelength.
    w.wind_speed_mps = 0.0f;
    s = render::water::sea_state(w);
    CHECK(s.hs_m == 0.0f);
    CHECK(std::isfinite(s.wavelength_m));
    w.wind_speed_mps = std::numeric_limits<f32>::quiet_NaN();
    w.fetch_km = -3.0f;
    s = render::water::sea_state(w);
    CHECK(std::isfinite(s.hs_m));
    CHECK(std::isfinite(s.wavelength_m));

    // Phillips: fully developed, peak at k = 1 / (sqrt 2 U^2 / g).
    w.wave_spectrum = render::WaterSpectrum::Phillips;
    w.wind_speed_mps = 8.0f;
    s = render::water::sea_state(w);
    CHECK(std::abs(s.wavelength_m - kTwoPi * std::sqrt(2.0f) * 64.0f / 9.81f) < 0.1f);
    CHECK(std::abs(s.hs_m - 0.21f * 64.0f / 9.81f) < 0.01f);
}

TEST_CASE("Wind speed and fetch drive the FFT spectrum, Gerstner set and shore swell only when opted in",
          "[pbr][water][ocean][fft][cpu]") {
    render::PbrWaterData w{.wave_height_m = 0.6f, .wave_length_m = 40.0f, .wind_speed_mps = 8.0f};
    const auto manual = render::water::build_fft_h0(w);
    w.wind_speed_mps = 15.0f;
    CHECK((render::water::build_fft_h0(w) == manual)); // manual: wind speed unused, as before
    w.fetch_km = 5.0f;
    CHECK((render::water::build_fft_h0(w) == manual));

    w.wave_spectrum = render::WaterSpectrum::Jonswap;
    w.wind_speed_mps = 8.0f;
    w.fetch_km = 100.0f;
    const auto j8 = render::water::build_fft_h0(w);
    const auto state = render::water::sea_state(w);
    // Normalized to the derived Hs (time-averaged variance 2 sum |h0|^2).
    CHECK(std::abs(4.0 * std::sqrt(2.0 * h0_energy(j8)) - state.hs_m) < 1e-3 * state.hs_m + 1e-4);
    CHECK(render::water::fft_cascade_lengths(w)[0] == std::clamp(4.0f * state.wavelength_m, 16.0f, 4000.0f));
    CHECK(std::abs(glm::length(render::water::shore_wave_vector(w)) - kTwoPi / state.wavelength_m) < 1e-4f);
    w.wind_speed_mps = 12.0f;
    CHECK((render::water::build_fft_h0(w) != j8));
    w.wind_speed_mps = 8.0f;
    w.fetch_km = 30.0f;
    CHECK((render::water::build_fft_h0(w) != j8));

    w.wave_spectrum = render::WaterSpectrum::Phillips;
    const auto ph = render::water::build_fft_h0(w);
    CHECK((ph != j8));
    const auto ps = render::water::sea_state(w);
    CHECK(std::abs(4.0 * std::sqrt(2.0 * h0_energy(ph)) - ps.hs_m) < 1e-3 * ps.hs_m + 1e-4);
    // Hermitian partner stays exact.
    constexpr u32 n = render::water::kFftSize;
    f32 max_herm = 0.0f;
    for (u32 y = 0; y < n; ++y) {
        for (u32 x = 0; x < n; ++x) {
            const f32* t = &ph[(static_cast<usize>(y) * n + x) * 4u];
            const f32* m = &ph[(static_cast<usize>((n - y) & (n - 1u)) * n + ((n - x) & (n - 1u))) * 4u];
            max_herm = std::max({max_herm, std::abs(t[2] - m[0]), std::abs(t[3] + m[1])});
        }
    }
    CHECK(max_herm == 0.0f);
}

TEST_CASE("Detiling breaks the FFT tile repetition but keeps the wave height and the 240 s loop",
          "[pbr][water][ocean][fft][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true, 192, 96)) return;
    // Top-down over open water: the dominant 4 m waves live in cascade 0 (16 m tile, 4 cycles).
    // Fine clipmap cells keep the 4 m waves unfaded across the whole view (+-18 m).
    const auto cam = water_test::camera(Vec3(0.0f, 15.6f, 0.0f), Vec3(0.0f, 0.0f, -0.001f), rig.width, rig.height, true,
                                        60.0f, 500.0f);
    render::PbrWaterData w{.time_seconds = 7.0f,
                           .wave_mode = render::WaterWaveMode::Fft,
                           .wave_height_m = 0.5f,
                           .wave_length_m = 4.0f,
                           .wind_dir_deg = 10.0f,
                           .choppiness = 0.0f,
                           .clipmap_cell_m = 0.05f,
                           .reflection_mode = render::WaterReflectionMode::Ibl};
    const f32 tile = render::water::fft_cascade_lengths(w)[0];
    REQUIRE(tile == 16.0f);
    // Ground meters per pixel at the sea plane, so the lag below is exactly one tile.
    const Vec3 p0 = water_test::pixel_on_plane(cam, 0, rig.height / 2u, 0.0f);
    const Vec3 p1 = water_test::pixel_on_plane(cam, rig.width - 1u, rig.height / 2u, 0.0f);
    const f32 m_per_px = (p1.x - p0.x) / static_cast<f32>(rig.width - 1u);
    const u32 lag = static_cast<u32>(std::lround(tile / m_per_px));
    REQUIRE(lag + 16u < rig.width);

    rig.pbr.set_water(w);
    const auto plain = rig.render(cam, water_test::sun_light());
    w.detiling = 1.0f;
    rig.pbr.set_water(w);
    const auto detiled = rig.render(cam, water_test::sun_light());
    const auto again = rig.render(cam, water_test::sun_light());
    w.time_seconds += render::water::kRepeatSeconds;
    rig.pbr.set_water(w);
    const auto looped = rig.render(cam, water_test::sun_light());

    const f64 c_plain = row_lag_correlation(plain, cam, lag);
    const f64 c_detiled = row_lag_correlation(detiled, cam, lag);
    INFO("lag px " << lag << ", correlation plain " << c_plain << ", detiled " << c_detiled);
    CHECK(c_plain > 0.9);     // one tile apart the surface repeats
    CHECK(c_detiled < 0.6);   // ... and no longer does
    const f64 rms_plain = height_rms(plain, cam);
    const f64 rms_detiled = height_rms(detiled, cam);
    INFO("height rms plain " << rms_plain << ", detiled " << rms_detiled);
    CHECK(rms_plain > 0.05);
    CHECK(std::abs(rms_detiled / rms_plain - 1.0) < 0.3); // variance-preserving blend
    CHECK((detiled.hdr != plain.hdr));
    CHECK((again.hdr == detiled.hdr));
    CHECK((looped.hdr == detiled.hdr));
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Shallow water fades the waves toward the shore and leaves deep water untouched",
          "[pbr][water][ocean][vulkan]") {
    const bool rz = GENERATE(false, true);
    const auto mode = GENERATE(render::WaterWaveMode::Fft, render::WaterWaveMode::Gerstner);
    water_test::Rig rig;
    if (!rig.init(rz, 192, 96)) return;
    rig.seabed(257, 0.25f, Vec3(-32.0f, 0.0f, -32.0f), ramp_height);
    // Looking straight down at the ramp: shore (depth 0) at x = -14.5, 10.5 m deep from x = +16.
    const auto cam = water_test::camera(Vec3(0.0f, 40.0f, 0.0f), Vec3(0.0f, 0.0f, -0.001f), rig.width, rig.height, rz,
                                        70.0f, 500.0f);
    render::PbrWaterData w{.time_seconds = 5.0f,
                           .wave_mode = mode,
                           .wave_height_m = 0.8f,
                           .wave_length_m = 6.0f,
                           .choppiness = 0.0f,
                           .shore_foam_depth_m = 0.0f,
                           .crest_foam_intensity = 0.0f,
                           .clipmap_cell_m = 0.25f,
                           .reflection_mode = render::WaterReflectionMode::Ibl,
                           .caustics_intensity = 0.0f};
    rig.pbr.set_water(w);
    const auto off = rig.render(cam, water_test::sun_light());
    w.shallow_depth_m = 6.0f;
    rig.pbr.set_water(w);
    const auto on = rig.render(cam, water_test::sun_light());

    // Mean |surface y| over pixel columns whose seabed depth lies in [lo, hi) meters.
    const auto band = [&](const water_test::Frame& f, f32 lo, f32 hi) {
        f64 s = 0.0, n = 0.0;
        for (u32 x = 2; x + 2u < rig.width; ++x) {
            const f32 wx = water_test::pixel_on_plane(cam, x, rig.height / 2u, 0.0f).x;
            const f32 depth = -ramp_height(wx + 32.0f, 0.0f);
            if (depth < lo || depth >= hi) continue;
            for (u32 y = 8; y + 8u < rig.height; ++y) {
                const f32 sy = surface_y(f, cam, x, y);
                if (sy < -0.5f * depth) continue; // seabed, not water
                s += std::abs(sy);
                n += 1.0;
            }
        }
        return n > 0.0 ? s / n : -1.0;
    };
    const f64 shallow_off = band(off, 0.3f, 1.5f);
    const f64 shallow_on = band(on, 0.3f, 1.5f);
    const f64 deep_off = band(off, 10.4f, 20.0f);
    const f64 deep_on = band(on, 10.4f, 20.0f);
    INFO("shallow " << shallow_off << " -> " << shallow_on << ", deep " << deep_off << " -> " << deep_on);
    REQUIRE(shallow_off > 0.0);
    REQUIRE(deep_off > 0.0);
    CHECK(shallow_on < 0.5 * shallow_off);
    CHECK(std::abs(deep_on - deep_off) < 0.02 * deep_off + 1e-4);
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Weather wind scales the sea state without rebuilding h0 (item 181)", "[pbr][water][ocean][weather][cpu]") {
    render::PbrWaterData w{.wave_height_m = 0.6f, .wave_length_m = 40.0f, .wind_speed_mps = 6.0f};
    // No weather wind, or a calmer one: the authored sea exactly.
    CHECK(render::water::weather_amplitude_scale(w, 0.0f) == 1.0f);
    CHECK(render::water::weather_amplitude_scale(w, 4.0f) == 1.0f);
    CHECK(render::water::weather_amplitude_scale(w, std::numeric_limits<float>::quiet_NaN()) == 1.0f);
    // Manual sea: wind ratio, clamped to 3x.
    CHECK(render::water::weather_amplitude_scale(w, 9.0f) == 1.5f);
    CHECK(render::water::weather_amplitude_scale(w, 60.0f) == 3.0f);
    // JONSWAP: the Hs ratio of the fetch-limited growth law.
    w.wave_spectrum = render::WaterSpectrum::Jonswap;
    w.wind_speed_mps = 8.0f;
    auto storm = w;
    storm.wind_speed_mps = 12.0f;
    const float expect = render::water::sea_state(storm).hs_m / render::water::sea_state(w).hs_m;
    CHECK(std::abs(render::water::weather_amplitude_scale(w, 12.0f) - std::clamp(expect, 1.0f, 3.0f)) < 1e-6f);
}

// Evidence for docs/experiments/phase_b3/IMPOSSIBLE.md: what a per-step h0 rebuild (weather wind
// driving wind_speed_mps directly) would cost on the CPU, before its 3 MB upload. Run explicitly:
//   yr_test_pbr "[.weather_h0_bench]"
TEST_CASE("Weather h0 rebuild cost (benchmark)", "[.weather_h0_bench]") {
    render::PbrWaterData w{.wind_speed_mps = 8.0f};
    w.wave_spectrum = render::WaterSpectrum::Jonswap;
    std::vector<double> ms;
    for (int i = 0; i < 12; ++i) {
        w.wind_speed_mps = 8.0f + 0.5f * static_cast<float>(i);
        const auto t0 = std::chrono::steady_clock::now();
        const auto h0 = render::water::build_fft_h0(w);
        ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        REQUIRE_FALSE(h0.empty());
    }
    std::sort(ms.begin(), ms.end());
    WARN("build_fft_h0 ms: min " << ms.front() << " median " << ms[ms.size() / 2] << " max " << ms.back());
}
