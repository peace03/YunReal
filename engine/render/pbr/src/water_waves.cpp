// ECR-G05 CPU mirror of the Gerstner waves and the shore swell in shaders/common/water_common.slang.
#include "yunreal/render/pbr_passes.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace yr::render::water {

namespace {

constexpr f32 kTwoPi = 2.0f * std::numbers::pi_v<f32>;
// Wavelength of wave i relative to the dominant one (jittered per seed below).
constexpr std::array<f32, kMaxWaves> kLengthRatio{1.0f, 0.62f, 0.41f, 0.27f, 0.19f, 0.13f, 0.09f, 0.06f};

[[nodiscard]] f32 hash01(u32 x) noexcept {
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return static_cast<f32>(x >> 8u) * (1.0f / 16777216.0f);
}

[[nodiscard]] f32 finite_or(f32 v, f32 fallback) noexcept {
    return std::isfinite(v) ? v : fallback;
}

/// sqrt(g k) snapped to a multiple of 2 pi / kRepeatSeconds (at least one step unless frozen).
[[nodiscard]] f32 quantized_omega(f32 k, f32 speed_scale) noexcept {
    const f32 step = kTwoPi / kRepeatSeconds;
    const f32 omega = std::sqrt(kGravity * k) * std::max(finite_or(speed_scale, 1.0f), 0.0f);
    if (!(omega > 0.0f)) {
        return 0.0f;
    }
    return std::max(std::round(omega / step), 1.0f) * step;
}

[[nodiscard]] f32 smoothstep(f32 e0, f32 e1, f32 x) noexcept {
    const f32 t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

SeaState sea_state(const PbrWaterData& w) noexcept {
    if (w.wave_spectrum == WaterSpectrum::Manual) {
        return SeaState{.wavelength_m = w.wave_length_m, .hs_m = w.wave_height_m};
    }
    const f32 u = std::clamp(finite_or(w.wind_speed_mps, 0.0f), 0.0f, 60.0f);
    if (!(u > 0.0f)) {
        return SeaState{.wavelength_m = std::max(finite_or(w.wave_length_m, 40.0f), 0.1f), .hs_m = 0.0f};
    }
    // omega_p -> deep-water peak wavelength 2 pi g / omega_p^2.
    const auto wavelength = [](f32 omega_p) { return kTwoPi * kGravity / (omega_p * omega_p); };
    const f32 u2g = u * u / kGravity;
    constexpr f32 kPmHs = 0.21f;      // fully developed Hs * g / U^2 (Pierson-Moskowitz)
    constexpr f32 kPmOmega = 0.855f;  // fully developed omega_p * U / g
    if (w.wave_spectrum == WaterSpectrum::Phillips) {
        // Peak of exp(-1 / (k L)^2) / k^4 at k = 1 / (sqrt 2 L), L = U^2 / g.
        return SeaState{.wavelength_m = kTwoPi * std::numbers::sqrt2_v<f32> * u2g, .hs_m = kPmHs * u2g};
    }
    const f32 fetch_m = std::clamp(finite_or(w.fetch_km, 100.0f), 0.01f, 1.0e5f) * 1000.0f;
    const f32 fetch_nd = kGravity * fetch_m / (u * u); // dimensionless fetch g F / U^2
    const f32 omega_p = std::max(22.0f * (kGravity / u) * std::pow(fetch_nd, -1.0f / 3.0f), kPmOmega * kGravity / u);
    const f32 hs = std::min(0.0016f * std::sqrt(fetch_nd) * u2g, kPmHs * u2g);
    return SeaState{.wavelength_m = wavelength(omega_p), .hs_m = hs};
}

std::array<GerstnerWave, kMaxWaves> build_gerstner_waves(const PbrWaterData& w) noexcept {
    const SeaState state = sea_state(w);
    const f32 length = std::max(finite_or(state.wavelength_m, 40.0f), 0.1f);
    const f32 hs = std::max(finite_or(state.hs_m, 0.0f), 0.0f);
    const f32 spread = std::clamp(finite_or(w.wind_spread, 0.7f), 0.0f, 1.0f);
    const f32 wind = finite_or(w.wind_dir_deg, 0.0f) * (std::numbers::pi_v<f32> / 180.0f);
    std::array<GerstnerWave, kMaxWaves> waves{};
    f32 sum_sq = 0.0f;
    for (u32 i = 0; i < kMaxWaves; ++i) {
        const u32 seed = w.wave_seed * 9781u + i * 6271u;
        const f32 jitter = i == 0u ? 1.0f : 0.9f + 0.2f * hash01(seed);
        const f32 lambda = length * kLengthRatio[i] * jitter;
        const f32 angle = wind + (i == 0u ? 0.0f : (hash01(seed + 1u) * 2.0f - 1.0f) * spread * 1.4f);
        GerstnerWave& g = waves[i];
        g.dir = Vec2(std::cos(angle), std::sin(angle));
        g.k = kTwoPi / lambda;
        g.amplitude = lambda; // constant steepness spectrum, normalized to Hs below
        g.omega = quantized_omega(g.k, w.wave_speed_scale);
        g.phase = i == 0u ? 0.0f : hash01(seed + 2u) * kTwoPi;
        sum_sq += lambda * lambda;
    }
    // Hs = 4 * RMS height; a sum of sines has variance sum(A^2) / 2.
    f32 scale = hs > 0.0f ? (0.25f * hs) / std::sqrt(0.5f * sum_sq) : 0.0f;
    if (w.amplitude_scale != 1.0f && std::isfinite(w.amplitude_scale)) {
        scale *= std::clamp(w.amplitude_scale, 0.0f, 4.0f); // item 181 weather
    }
    // sum(Q k A) = choppiness <= 1 (no loops), shared in proportion to wavelength: the long waves,
    // which never fade with distance, carry most of the horizontal sharpening.
    const f32 chop = std::clamp(finite_or(w.choppiness, 0.0f), 0.0f, 1.0f);
    f32 sum_length = 0.0f;
    for (const GerstnerWave& g : waves) sum_length += kTwoPi / g.k;
    for (GerstnerWave& g : waves) {
        g.amplitude *= scale;
        const f32 ka = g.k * g.amplitude;
        g.steepness = ka > 0.0f ? chop * (kTwoPi / g.k / sum_length) / ka : 0.0f;
    }
    return waves;
}

WaveSample sample_gerstner(std::span<const GerstnerWave> waves, Vec2 xz, f32 t, f32 fade_cell_m) noexcept {
    Vec3 d(0.0f);
    f32 dxdx = 1.0f, dzdz = 1.0f, dxdz = 0.0f, dydx = 0.0f, dydz = 0.0f;
    for (const GerstnerWave& g : waves) {
        // Waves shorter than 4 cells fade out (continuous across clipmap levels).
        const f32 fade = fade_cell_m > 0.0f ? std::clamp(kTwoPi / g.k / (4.0f * fade_cell_m) - 1.0f, 0.0f, 1.0f)
                                            : 1.0f;
        const f32 a = g.amplitude * fade;
        if (!(a > 0.0f)) {
            continue;
        }
        const f32 theta = g.k * glm::dot(g.dir, xz) - g.omega * t + g.phase;
        const f32 s = std::sin(theta);
        const f32 c = std::cos(theta);
        const f32 qa = g.steepness * a;
        d += Vec3(qa * g.dir.x * c, a * s, qa * g.dir.y * c);
        const f32 qak = qa * g.k * s;
        dxdx -= qak * g.dir.x * g.dir.x;
        dzdz -= qak * g.dir.y * g.dir.y;
        dxdz -= qak * g.dir.x * g.dir.y;
        dydx += a * g.k * g.dir.x * c;
        dydz += a * g.k * g.dir.y * c;
    }
    const Vec3 tx(dxdx, dydx, dxdz);
    const Vec3 tz(dxdz, dydz, dzdz);
    return WaveSample{.displacement = d,
                      .normal = glm::normalize(glm::cross(tz, tx)),
                      .jacobian = dxdx * dzdz - dxdz * dxdz};
}

Vec2 shore_wave_vector(const PbrWaterData& w) noexcept {
    const GerstnerWave g = build_gerstner_waves(w)[0];
    return g.dir * g.k;
}

f32 shore_period(const PbrWaterData& w) noexcept {
    const f32 omega = build_gerstner_waves(w)[0].omega;
    return omega > 0.0f ? kTwoPi / omega : kRepeatSeconds;
}

f32 shore_phase(const PbrWaterData& w, Vec2 xz, f32 t) noexcept {
    const GerstnerWave g = build_gerstner_waves(w)[0];
    const f64 omega_t = std::fmod(static_cast<f64>(g.omega) * static_cast<f64>(t), 2.0 * std::numbers::pi);
    const f32 cycles = (g.k * glm::dot(g.dir, xz) - static_cast<f32>(omega_t)) / kTwoPi;
    return cycles - std::floor(cycles);
}

f32 shore_runup(f32 phase) noexcept {
    return phase < 0.3f ? smoothstep(0.0f, 0.3f, phase) : 1.0f - smoothstep(0.3f, 1.0f, phase);
}

f32 shore_wetness(const PbrWaterData& w, Vec2 xz, f32 y, f32 t) noexcept {
    const f32 top = w.sea_level_y + std::max(w.wet_band_m, 0.0f) +
                    std::max(w.wet_runup_m, 0.0f) * shore_runup(shore_phase(w, xz, t)) + 1e-3f;
    return 1.0f - smoothstep(w.sea_level_y, top, y);
}

f32 whitecap_threshold_shift(const PbrWaterData& w) noexcept {
    if (w.weather_wind_mps > 0.0f && std::isfinite(w.weather_wind_mps)) {
        // Item 181 weather: coverage grows from the authored sea state by the same law, also where
        // whitecaps_from_wind is off (then relative to the authored threshold).
        const f32 base = std::isfinite(w.wind_speed_mps) ? std::clamp(w.wind_speed_mps, 0.5f, 40.0f) : 8.0f;
        const f32 u = std::clamp(w.weather_wind_mps, 0.5f, 40.0f);
        const f32 ref = w.whitecaps_from_wind ? 8.0f : base;
        return std::clamp(0.0625f * 3.41f * std::log2(u / ref), -0.4f, 0.4f);
    }
    if (!w.whitecaps_from_wind) return 0.0f;
    // Monahan & O'Muircheartaigh (1980): whitecap coverage W = 3.84e-6 U^3.41 (U at 10 m, m/s).
    // Relative to W(8 m/s), each doubling of the coverage moves the Jacobian threshold 0.0625 up.
    // Calibrated on the fft_ocean scene (JONSWAP, choppiness 0.8): there the crest foam grows about
    // linearly once the threshold passes its onset, so +0.15 gives the ~5x coverage of 13 m/s. The
    // clamp keeps storms from turning the whole sea milky (threshold +0.6 did).
    const f32 u = std::isfinite(w.wind_speed_mps) ? std::clamp(w.wind_speed_mps, 0.5f, 40.0f) : 8.0f;
    const f32 log2_ratio = 3.41f * std::log2(u / 8.0f);
    return std::clamp(0.0625f * log2_ratio, -0.4f, 0.4f);
}

f32 weather_amplitude_scale(const PbrWaterData& w, f32 wind_mps) noexcept {
    const f32 base_u = std::isfinite(w.wind_speed_mps) ? (std::max)(w.wind_speed_mps, 0.0f) : 0.0f;
    if (!std::isfinite(wind_mps) || !(wind_mps > base_u)) return 1.0f;
    f32 ratio = 1.0f;
    if (w.wave_spectrum == WaterSpectrum::Manual) {
        ratio = wind_mps / (std::max)(base_u, 1.0f);
    } else {
        PbrWaterData stormy = w;
        stormy.wind_speed_mps = wind_mps;
        const f32 hs0 = sea_state(w).hs_m;
        const f32 hs1 = sea_state(stormy).hs_m;
        ratio = hs0 > 1e-4f && std::isfinite(hs1) ? hs1 / hs0 : 3.0f;
    }
    return std::clamp(ratio, 1.0f, 3.0f);
}

Vec2 clipmap_frame_origin(Vec2 camera_xz, f32 base_cell, u32 levels) noexcept {
    const f32 coarse = base_cell * static_cast<f32>(1u << (std::clamp(levels, 1u, 12u) - 1u));
    return glm::floor(camera_xz / (2.0f * coarse)) * (2.0f * coarse) - Vec2(128.0f * coarse);
}

} // namespace yr::render::water
