// SPDX-License-Identifier: Apache-2.0
// Adapted from GroomLab v0.55.0, Copyright 2026 Nick Rutlinh. Origin and changes: hair_curl.hpp.

#include "hair_curl.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace yr::animation::hair_detail {

namespace {

constexpr f32 kTwoPi = 6.28318530718f;
constexpr usize kMaxAxis = 64;

// Two noise layers with cells of 2 and 1.25 turns; the weights sum to 1, so |noise| < 1.
constexpr std::array<f32, 2> kLayerTurns{2.0f, 1.25f};
constexpr std::array<f32, 2> kLayerWeight{0.6f, 0.4f};
constexpr std::array<u32, 2> kLayerSalt{0x9E3779B9u, 0x85EBCA6Bu};

constexpr u32 kSaltHand = 0x1EF7A5Du;
constexpr u32 kSaltFlip = 0x51F7C4A1u;
constexpr u32 kSaltFlipAt = 0x2C6B9E37u;
constexpr u32 kSaltLock = 0x3F8A6C25u;

/// Turns a switchback takes to change hand.
constexpr f32 kFlipWidth = 0.75f;
/// Gravito-bending length of human hair (m) and GroomLab's stretch constant: e = 1.3 L R^2 / l^3.
constexpr f32 kWeightScale = 1.3f / (0.046f * 0.046f * 0.046f);

[[nodiscard]] f32 smooth01(f32 x) noexcept {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

[[nodiscard]] f32 lattice(u32 key, u32 i) noexcept {
    return static_cast<f32>(curl_hash(key ^ curl_hash(i)) >> 8u) * (2.0f / 16777216.0f) - 1.0f;
}

/// Integral from 0 of the spacing noise 8 (v1 - v0) u^2 (1 - u)^2, in closed form: whole cells telescope.
[[nodiscard]] f32 spacing_integral(u32 key, f32 x) noexcept {
    const f32 cell = std::floor(x);
    const f32 u = x - cell;
    const u32 i = static_cast<u32>(cell);
    const f32 v0 = lattice(key, i);
    const f32 v1 = lattice(key, i + 1u);
    const f32 s5 = u * u * u * (u * (u * 6.0f - 15.0f) + 10.0f);
    return (4.0f / 15.0f) * (v0 + (v1 - v0) * s5 - lattice(key, 0u));
}

/// Turns the spacing noise has added by `turns`, per unit of spacing_random.
[[nodiscard]] f32 spacing_turns(u32 key, f32 turns) noexcept {
    f32 total = 0.0f;
    for (usize l = 0; l < 2; ++l) {
        total += kLayerWeight[l] * kLayerTurns[l] * spacing_integral(key ^ kLayerSalt[l], turns / kLayerTurns[l]);
    }
    return total;
}

/// The hand goes from +1 to -1 by smoothstep over kFlipWidth turns from `at`; this is its integral.
[[nodiscard]] f32 switchback_turns(f32 turns, f32 at) noexcept {
    const f32 x = turns - at;
    if (x <= 0.0f) return turns;
    const f32 u = x / kFlipWidth;
    const f32 flipped = x >= kFlipWidth ? x - 0.5f * kFlipWidth : kFlipWidth * u * u * u * (1.0f - 0.5f * u);
    return turns - 2.0f * flipped;
}

/// Share of its radius a curl keeps where its pitch stretches q-fold at `frequency`, a turn's wire length
/// kept; below a quarter it eases to 0 (the curl opens out).
[[nodiscard]] f32 stretched_share(f32 radius, f32 q, f32 frequency) noexcept {
    const f32 turn = kTwoPi * frequency * radius;
    if (q <= 1.0f || turn <= 0.0f) return 1.0f;
    const f32 u = 1.0f - (q * q - 1.0f) / (turn * turn);
    if (u >= 0.25f) return std::sqrt(u);
    if (u <= 0.0f) return 0.0f;
    const f32 x = 4.0f * u;
    return x * x * (1.25f - 0.75f * x);
}

[[nodiscard]] Vec3 unit_or(const Vec3& v, const Vec3& fallback) noexcept {
    const f32 l = glm::length(v);
    return l > 1e-9f ? v / l : fallback;
}

struct Frame {
    Vec3 t{0.0f, 0.0f, 1.0f}, n{1.0f, 0.0f, 0.0f}, b{0.0f, 1.0f, 0.0f};
};

struct Plan {
    f32 phase = 0.0f, vary = 1.0f, frequency = 0.0f, plane = 0.0f, flip_at = -1.0f, hand = 1.0f;
    u32 key = 0;

    [[nodiscard]] f32 turns(f32 arc, f32 spacing) const noexcept {
        const f32 t = frequency * arc;
        return spacing > 0.0f ? t + spacing * spacing_turns(key, t) : t;
    }
    [[nodiscard]] f32 angle(f32 arc, f32 spacing) const noexcept {
        f32 t = turns(arc, spacing);
        if (flip_at >= 0.0f) t = switchback_turns(t, flip_at);
        return phase + kTwoPi * hand * t;
    }
};

[[nodiscard]] Plan plan_of(const HairCurlRecipe& r, const CurlDraw& u, f32 axis_frequency, f32 axis_length) noexcept {
    Plan p;
    p.phase = kTwoPi * u[0];
    p.vary = 1.0f + r.randomness * (2.0f * u[1] - 1.0f);
    p.frequency = axis_frequency * (1.0f + 0.5f * r.randomness * (2.0f * u[2] - 1.0f));
    p.plane = kTwoPi * u[3];
    p.key = curl_hash(std::bit_cast<u32>(u[0]) ^
                      curl_hash(std::bit_cast<u32>(u[1]) ^ curl_hash(std::bit_cast<u32>(u[2]) ^ curl_hash(std::bit_cast<u32>(u[3]) ^ 0x5BAC1E5u))));
    p.hand = curl_unit(p.key, kSaltHand) < r.left_handed ? -1.0f : 1.0f;
    if (curl_unit(p.key, kSaltFlip) < r.switchbacks) {
        p.flip_at = p.turns(axis_length * (0.35f + 0.4f * curl_unit(p.key, kSaltFlipAt)), r.spacing_random);
    }
    return p;
}

} // namespace

u32 curl_hash(u32 x) noexcept {
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

f32 curl_unit(u32 key, u32 salt) noexcept { return static_cast<f32>(curl_hash(key ^ salt) >> 8u) * (1.0f / 16777216.0f); }

f32 curl_reach(f32 turns_per_m, f32& radius_m) noexcept {
    // Per metre of hair the axis advances c and the hair circles 2 pi f r: c^2 + (2 pi f r)^2 = 1.
    constexpr f32 kMostSideways = 0.94f;
    f32 across = kTwoPi * turns_per_m * radius_m;
    if (across > kMostSideways) {
        radius_m *= kMostSideways / across;
        across = kMostSideways;
    }
    return std::sqrt(1.0f - across * across);
}

f32 apply_curl(const HairCurlRecipe& r, std::span<const Vec3> axis, const Vec3& root_normal, const CurlDraw& own,
               const CurlDraw* lock, std::span<Vec3> points) {
    const usize k = (std::min)(axis.size(), kMaxAxis);
    if (r.shape == "none" || k < 3 || points.size() < 2) return 0.0f;

    // Axis: arc length and rotation-minimizing frames (double reflection, Wang et al. 2008).
    std::array<f32, kMaxAxis> arc{};
    std::array<Frame, kMaxAxis> frames{};
    for (usize i = 1; i < k; ++i) arc[i] = arc[i - 1] + glm::length(axis[i] - axis[i - 1]);
    const f32 length = arc[k - 1];
    if (length < 1e-4f) return 0.0f;
    const auto tangent = [&](usize i, const Vec3& before) {
        return unit_or(axis[(std::min)(i + 1, k - 1)] - axis[i > 0 ? i - 1 : 0], before);
    };
    Frame f;
    f.t = tangent(0, Vec3(0.0f, -1.0f, 0.0f));
    const Vec3 perp = std::abs(f.t.y) < 0.9f ? glm::cross(f.t, Vec3(0.0f, 1.0f, 0.0f)) : glm::cross(f.t, Vec3(1.0f, 0.0f, 0.0f));
    const Vec3 across = root_normal - f.t * glm::dot(root_normal, f.t);
    f.n = glm::dot(across, across) > 1e-6f ? glm::normalize(across) : glm::normalize(perp);
    f.b = glm::cross(f.t, f.n);
    frames[0] = f;
    for (usize i = 1; i < k; ++i) {
        const Vec3 v1 = axis[i] - axis[i - 1];
        const f32 c1 = glm::dot(v1, v1);
        const Vec3 t1 = tangent(i, f.t);
        if (c1 > 1e-14f) {
            const Vec3 nl = f.n - v1 * (2.0f / c1 * glm::dot(v1, f.n));
            const Vec3 tl = f.t - v1 * (2.0f / c1 * glm::dot(v1, f.t));
            const Vec3 v2 = t1 - tl;
            const f32 c2 = glm::dot(v2, v2);
            f.n = c2 > 1e-14f ? nl - v2 * (2.0f / c2 * glm::dot(v2, nl)) : nl;
        }
        f.t = t1;
        f.n = unit_or(f.n - f.t * glm::dot(f.n, f.t), frames[i - 1].n);
        f.b = glm::cross(f.t, f.n);
        frames[i] = f;
    }

    // The recipe counts turns along the hair; along the axis they come closer by the reach.
    f32 radius = r.radius_m;
    const f32 reach = curl_reach(r.turns_per_m, radius);
    const f32 axis_frequency = r.turns_per_m / reach;
    const Plan curl = plan_of(r, lock ? *lock : own, axis_frequency, length);
    Plan mine = plan_of(r, own, axis_frequency, length);
    f32 lock_at = 0.0f, whole_turns = 0.0f;
    if (lock && r.lock_at > 0.0f) {
        // Near the root the strand has its own phase and pitch; its radius follows the lock's at the lock's
        // pitch so both reach as far. By lock_at it has joined the lock less than half a turn away.
        mine.vary = curl.vary * std::clamp(curl.frequency / (std::max)(mine.frequency, 1e-6f), 0.5f, 2.0f);
        lock_at = std::clamp(r.lock_at * (1.0f + 0.3f * (2.0f * curl_unit(mine.key, kSaltLock) - 1.0f)), 0.0f, 1.0f);
        const f32 there = lock_at * length;
        whole_turns = std::round((mine.angle(there, r.spacing_random) - curl.angle(there, r.spacing_random)) / kTwoPi);
    }

    // Weighted curls: the pitch at a point stretches by the hair hanging below it.
    std::array<f32, kMaxAxis> stretch{};
    std::array<f32, kMaxAxis> warped{}; // arc weighted by 1 / stretch: what the angle runs on
    stretch.fill(1.0f);
    const f32 turn = kTwoPi * curl.frequency * radius * curl.vary;
    const f32 load = r.weight > 0.0f && curl.frequency > 0.0f
                         ? r.weight * kWeightScale * radius * radius * curl.vary * curl.vary * std::sqrt(1.0f + turn * turn) / curl.frequency
                         : 0.0f;
    if (load > 0.0f) {
        std::array<f32, kMaxAxis> hang{};
        for (usize i = 0; i < k; ++i) hang[i] = (std::max)(0.0f, -frames[i].t.y);
        for (int pass = 0; pass < 2; ++pass) {
            f32 before = hang[0];
            for (usize i = 0; i < k; ++i) {
                const f32 here = hang[i];
                hang[i] = 0.25f * (before + 2.0f * here + hang[(std::min)(i + 1, k - 1)]);
                before = here;
            }
        }
        for (usize i = 0; i < k; ++i) stretch[i] = 1.0f + load * hang[i] * curl.frequency * (length - arc[i]);
    }
    for (usize i = 1; i < k; ++i) warped[i] = warped[i - 1] + (arc[i] - arc[i - 1]) * 0.5f * (1.0f / stretch[i - 1] + 1.0f / stretch[i]);

    const f32 cos_plane = std::cos(curl.plane), sin_plane = std::sin(curl.plane);
    const bool wave = r.shape == "wave";
    const f32 flat = wave ? 0.0f : 1.0f - std::clamp(r.flatness, 0.0f, 1.0f);
    usize seg = 0;
    for (usize i = 0; i < points.size(); ++i) {
        const f32 t = static_cast<f32>(i) / static_cast<f32>(points.size() - 1);
        const f32 s = t * length;
        while (seg + 2 < k && arc[seg + 1] < s) ++seg;
        const f32 span = arc[seg + 1] - arc[seg];
        const f32 u = span > 0.0f ? std::clamp((s - arc[seg]) / span, 0.0f, 1.0f) : 0.0f;
        const f32 w = glm::mix(warped[seg], warped[seg + 1], u);
        const f32 q = glm::mix(stretch[seg], stretch[seg + 1], u);

        const f32 profile = smooth01(t / (std::max)(r.start, 1e-3f)) * glm::mix(1.0f, r.tip, t);
        const f32 ease_x = (std::min)(1.0f, (std::max)(4.0f * curl.frequency * s, 4.0f * t)); // first quarter turn
        const f32 ease = ease_x * ease_x * (3.0f - 2.0f * ease_x);
        f32 rad = radius * curl.vary * stretched_share(radius * curl.vary, q, curl.frequency / q);
        f32 angle = curl.angle(w, r.spacing_random);
        if (lock_at > 0.0f) {
            const f32 blend = (std::max)(r.lock_blend, 1e-3f);
            const f32 free = 1.0f - smooth01((t - (lock_at - blend)) / blend);
            if (free > 0.0f) {
                rad += free * (radius * mine.vary - rad);
                angle += free * (mine.angle(w, r.spacing_random) - angle - kTwoPi * whole_turns);
            }
        }
        rad *= profile * ease;
        const f32 x = std::cos(angle) * rad;
        const f32 y = std::sin(angle) * rad * flat;
        const Vec3 n = unit_or(glm::mix(frames[seg].n, frames[seg + 1].n, u), frames[seg].n);
        const Vec3 b = unit_or(glm::mix(frames[seg].b, frames[seg + 1].b, u), frames[seg].b);
        points[i] += n * (x * cos_plane - y * sin_plane) + b * (x * sin_plane + y * cos_plane);
    }
    return curl.turns(warped[k - 1], r.spacing_random);
}

} // namespace yr::animation::hair_detail
