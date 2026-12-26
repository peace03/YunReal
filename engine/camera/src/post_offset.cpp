// Phase K: see post_offset.hpp.
#include "yunreal/camera/post_offset.hpp"

#include <algorithm>
#include <array>

namespace yr::camera {

namespace {

constexpr f32 kTau = 6.283185307179586f;
constexpr f32 kNoisePeriod = 4096.0f; ///< noise repeats here; keeps the argument small enough for f32

[[nodiscard]] f32 gradient(i32 cell, u32 channel) noexcept {
    u32 h = (static_cast<u32>(cell) & 4095u) * 0x9E3779B1u ^ (channel + 1u) * 0x85EBCA77u;
    h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
    h = (h ^ (h >> 12)) * 0x297A2D39u;
    h ^= h >> 15;
    return static_cast<f32>(h & 0xFFFFu) / 32767.5f - 1.0f;
}

/// Noise at a rate, from a long-running clock.
[[nodiscard]] f32 wander(f64 time_s, f64 hz, u32 channel) noexcept {
    // The channel shift keeps the zero crossings at integers from lining up across channels.
    return perlin1(static_cast<f32>(std::fmod(time_s * hz + 0.37 * channel, static_cast<f64>(kNoisePeriod))), channel);
}

struct MoveSpec {
    std::string_view name;
    f32 hz;
    Vec3 rotation_deg;
    Vec3 position_m;
};
constexpr std::array<MoveSpec, 4> kMoves{{
    {"locked", 0.0f, Vec3(0.0f), Vec3(0.0f)},
    {"handheld", 1.0f, Vec3(0.55f, 0.55f, 0.35f), Vec3(0.012f, 0.012f, 0.006f)},
    {"steadicam", 0.25f, Vec3(0.18f, 0.25f, 0.10f), Vec3(0.02f, 0.03f, 0.0f)},
    {"crane", 0.12f, Vec3(0.06f, 0.10f, 0.0f), Vec3(0.05f, 0.08f, 0.0f)},
}};

} // namespace

f32 perlin1(f32 x, u32 channel) noexcept {
    const f32 cell = std::floor(x);
    const f32 t = x - cell;
    const auto i = static_cast<i32>(cell);
    const f32 a = gradient(i, channel) * t;
    const f32 b = gradient(i + 1, channel) * (t - 1.0f);
    const f32 s = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    return 2.0f * (a + (b - a) * s); // 1D gradient noise peaks at 0.5
}

void TraumaShake::add(f32 trauma) noexcept {
    if (std::isfinite(trauma)) trauma_ = std::clamp(trauma_ + trauma, 0.0f, 1.0f);
}

void TraumaShake::advance(f32 dt, const ShakeConfig& c) noexcept {
    if (!(dt > 0.0f)) return;
    phase_ = std::fmod(phase_ + dt * std::max(c.frequency_hz, 0.0f), kNoisePeriod);
    trauma_ = std::max(trauma_ - dt * std::max(c.decay, 0.0f), 0.0f);
}

PostOffset TraumaShake::sample(const ShakeConfig& c) const noexcept {
    if (trauma_ <= 0.0f) return {};
    const f32 k = trauma_ * trauma_ * trauma_;
    const auto n = [&](u32 channel) { return k * perlin1(phase_ + 0.37f * static_cast<f32>(channel), channel); };
    return {.position = c.max_position_m * Vec3(n(3), n(4), n(5)),
            .rotation_deg = c.max_rotation_deg * Vec3(n(0), n(1), n(2)),
            .fov_deg = 0.0f};
}

void Kick::add(const PostOffset& peak, f32 omega) noexcept {
    if (!(omega > 0.0f)) return;
    omega_ = omega;
    position_.kick(peak.position, omega);
    rotation_.kick(peak.rotation_deg, omega);
    fov_.kick(peak.fov_deg, omega);
}

void Kick::advance(f32 dt) noexcept {
    position_.step(Vec3(0.0f), omega_, dt);
    rotation_.step(Vec3(0.0f), omega_, dt);
    fov_.step(0.0f, omega_, dt);
    // Far below a pixel: end at exactly zero instead of decaying through denormals.
    const f32 rest = glm::length(position_.value) + glm::length(position_.velocity) + glm::length(rotation_.value) +
                     glm::length(rotation_.velocity) + std::abs(fov_.value) + std::abs(fov_.velocity);
    if (rest < 1.0e-5f) clear();
}

PostOffset directional_kick(const Vec3& away, f32 yaw_deg, f32 strength_deg) noexcept {
    const f32 len = glm::length(away);
    if (!(len > 1.0e-4f) || !std::isfinite(strength_deg) || !std::isfinite(len)) return {};
    const f32 y = yaw_deg / 57.29577951308232f;
    const f32 right = (away.x * std::cos(y) - away.z * std::sin(y)) / len;
    const f32 back = (away.x * std::sin(y) + away.z * std::cos(y)) / len;
    return {.position = Vec3(right, 0.0f, back) * (0.01f * strength_deg),
            .rotation_deg = Vec3(back, -right, -0.5f * right) * strength_deg,
            .fov_deg = 0.0f};
}

void HeadBob::advance(f32 ground_speed, bool grounded, f32 dt, const HeadBobConfig& c) noexcept {
    if (!(dt > 0.0f)) return;
    const f32 speed = std::isfinite(ground_speed) ? std::max(ground_speed, 0.0f) : 0.0f;
    const f32 span = std::max(c.run_speed - c.walk_speed, 0.1f);
    const bool moving = grounded && speed > 0.1f;
    weight_ = damp(weight_, moving ? std::min(speed / std::max(c.walk_speed, 0.1f), 1.0f) : 0.0f, 8.0f, dt);
    if (!moving && weight_ < 1.0e-4f) weight_ = 0.0f;
    if (!moving) return;
    run_ = damp(run_, std::clamp((speed - c.walk_speed) / span, 0.0f, 1.0f), 6.0f, dt);
    const f32 stride = std::max(c.walk_stride_m + (c.run_stride_m - c.walk_stride_m) * run_, 0.2f);
    phase_ = std::fmod(phase_ + speed * dt / stride, 1.0f);
}

PostOffset HeadBob::sample(const HeadBobConfig& c) const noexcept {
    if (weight_ <= 0.0f) return {};
    const f32 h = (c.walk_height_m + (c.run_height_m - c.walk_height_m) * run_) * weight_;
    const f32 side = std::sin(kTau * phase_);
    // Lowest at each footfall, two per cycle; sideways and roll once per cycle toward the standing foot.
    return {.position = Vec3(h * c.sway * side, -h * std::cos(2.0f * kTau * phase_), 0.0f),
            .rotation_deg = Vec3(0.0f, 0.0f, -c.roll_deg * weight_ * (1.0f + run_) * side),
            .fov_deg = 0.0f};
}

std::string_view move_name(Move m) noexcept { return kMoves[static_cast<usize>(m)].name; }

bool parse_move(std::string_view name, Move& out) noexcept {
    for (usize i = 0; i < kMoves.size(); ++i) {
        if (kMoves[i].name == name) {
            out = static_cast<Move>(i);
            return true;
        }
    }
    return false;
}

PostOffset move_offset(Move m, f64 time_s, f32 strength) noexcept {
    if (m == Move::Locked || !(strength > 0.0f)) return {};
    const MoveSpec& s = kMoves[static_cast<usize>(m)];
    // Two octaves: the base sway and its 3x tremor (handheld: 1 Hz + 3 Hz).
    const auto n = [&](u32 ch) {
        return strength * (0.75f * wander(time_s, s.hz, 16u + ch) + 0.25f * wander(time_s, 3.0 * s.hz, 32u + ch));
    };
    return {.position = s.position_m * Vec3(n(3), n(4), n(5)),
            .rotation_deg = s.rotation_deg * Vec3(n(0), n(1), n(2)),
            .fov_deg = 0.0f};
}

PostOffset vibration_offset(f64 time_s, f32 frequency_hz, f32 rotation_deg) noexcept {
    if (!(rotation_deg > 0.0f) || !(frequency_hz > 0.0f)) return {};
    const auto n = [&](u32 ch) { return rotation_deg * wander(time_s, frequency_hz, 48u + ch); };
    return {.position = Vec3(0.0f), .rotation_deg = Vec3(n(0), n(1), 0.5f * n(2)), .fov_deg = 0.0f};
}

void DynamicFov::advance(f32 offset_deg, f32 cap_deg, f32 omega, f32 dt) noexcept {
    const f32 target = cap_deg >= 0.0f ? std::min(offset_deg, cap_deg) : offset_deg;
    spring_.step(target, omega, dt);
    if (target == 0.0f && std::abs(spring_.value) + std::abs(spring_.velocity) < 1.0e-4f) spring_ = {};
}

Comfort sanitize(Comfort c) noexcept {
    const auto unit = [](f32 v, f32 fallback) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : fallback; };
    c.shake = unit(c.shake, 1.0f);
    c.head_bob = unit(c.head_bob, 1.0f);
    c.speed_vignette = unit(c.speed_vignette, 0.0f);
    c.fov_deg = std::isfinite(c.fov_deg) && c.fov_deg > 0.0f ? std::clamp(c.fov_deg, 40.0f, 110.0f) : 0.0f;
    c.fov_kick_cap_deg = std::isfinite(c.fov_kick_cap_deg) ? std::clamp(c.fov_kick_cap_deg, 0.0f, 30.0f) : 20.0f;
    return c;
}

f32 speed_vignette(f32 speed_mps, f32 turn_dps, f32 strength) noexcept {
    if (!(strength > 0.0f)) return 0.0f;
    const f32 move = std::clamp((speed_mps - 4.0f) / 8.0f, 0.0f, 1.0f);
    const f32 turn = std::clamp((turn_dps - 60.0f) / 120.0f, 0.0f, 1.0f);
    const f32 t = std::max(move, turn);
    return strength * 0.7f * t * t * (3.0f - 2.0f * t);
}

} // namespace yr::camera
