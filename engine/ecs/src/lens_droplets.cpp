#include "yunreal/ecs/lens_droplets.hpp"

#include <algorithm>
#include <cmath>

namespace yr::ecs {

namespace {

constexpr f32 kWetSeconds = 1.5f;      ///< time constant of a dry lens getting wet
constexpr f32 kGone = 0.004f;          ///< coverage that snaps to 0 (nothing visible is left)
constexpr f32 kDustDrySlowdown = 4.0f; ///< dust stays this much longer than water
constexpr f32 kDustWashRate = 0.6f;    ///< 1/s at full water coverage

[[nodiscard]] f32 unit(f32 v) noexcept { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; }

/// Exponential approach; decays that end near 0 snap to it.
[[nodiscard]] f32 relax(f32 v, f32 target, f32 dt, f32 tau) noexcept {
    const f32 r = target + (v - target) * std::exp(-dt / std::max(tau, 1e-3f));
    return target <= 0.0f && r < kGone ? 0.0f : r;
}

} // namespace

f32 lens_rain_exposure(f32 forward_y) noexcept {
    const f32 t = unit(((std::isfinite(forward_y) ? forward_y : 0.0f) + 0.7f) / 1.3f);
    return 0.1f + 0.9f * t * t * (3.0f - 2.0f * t);
}

void advance_lens(LensState& s, const PostProcessVolume& vol, const LensInput& in, f32 dt) noexcept {
    if (!vol.lens_droplets_enabled) {
        s = {};
        return;
    }
    if (!(dt > 0.0f) || !std::isfinite(dt)) return;
    const f32 amount = std::isfinite(vol.lens_droplets_amount) ? std::clamp(vol.lens_droplets_amount, 0.0f, 2.0f) : 1.0f;
    const f32 dry_s = std::isfinite(vol.lens_droplets_evaporation_s) ? std::max(vol.lens_droplets_evaporation_s, 0.1f) : 6.0f;
    const f32 dry_tau = dry_s / 3.0f; // 5 % is left after evaporation_s
    const f32 target = unit(unit(in.rain) * lens_rain_exposure(in.forward_y) * (1.0f - unit(in.indoor)) * amount);
    s.wet = relax(s.wet, target, dt, target > s.wet ? kWetSeconds : dry_tau);
    s.splash = relax(s.splash, 0.0f, dt, dry_tau);
    s.dust = relax(s.dust, 0.0f, dt, dry_tau * kDustDrySlowdown);
    const f32 water = std::max(s.wet, s.splash);
    s.dust = std::max(0.0f, s.dust - s.dust * kDustWashRate * water * dt);
    // New drops land only while rain reaches the lens; a drying lens keeps its pattern and shrinks it.
    if (target > 0.0f) s.life_s += dt;
    // Gravity along the lens plane: nothing runs when the lens looks straight up or down.
    const f32 fy = std::isfinite(in.forward_y) ? std::clamp(in.forward_y, -1.0f, 1.0f) : 0.0f;
    const f32 speed = std::isfinite(vol.lens_droplets_trickle) ? std::clamp(vol.lens_droplets_trickle, 0.0f, 4.0f) : 1.0f;
    s.flow += dt * 0.16f * speed * std::sqrt(1.0f - fy * fy) * (0.35f + 0.65f * water);
    if (!s.active()) { // restart the clocks while nothing shows (keeps their float precision)
        s.life_s = 0.0f;
        s.flow = 0.0f;
    }
}

bool parse_lens_splash_kind(std::string_view name, LensSplashKind& out) noexcept {
    if (name == "water") {
        out = LensSplashKind::Water;
        return true;
    }
    if (name == "dust") {
        out = LensSplashKind::Dust;
        return true;
    }
    return false;
}

void splash_lens(LensState& s, LensSplashKind kind, f32 intensity, std::array<f32, 2> uv) noexcept {
    const f32 k = unit(intensity);
    if (k <= 0.0f) return;
    for (usize i = 0; i < 2u; ++i) s.splash_uv[i] = std::isfinite(uv[i]) ? std::clamp(uv[i], 0.0f, 1.0f) : 0.5f;
    if (kind == LensSplashKind::Water) {
        s.splash = std::max(s.splash, k);
        s.splash_count += 1u;
    } else {
        s.dust = std::max(s.dust, k);
        s.dust_count += 1u;
    }
}

} // namespace yr::ecs
