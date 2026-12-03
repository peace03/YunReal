// CPU mirror of shaders/pbr/foliage_wind.slang (culling margins, tests): same hash, noise,
// constants and operation order; only sin() may differ in the last bits.
#include "yunreal/render/foliage.hpp"

#include <algorithm>
#include <cmath>

namespace yr::render::foliage {

namespace {

constexpr f32 kTwoPi = 6.28318530718f;

[[nodiscard]] u32 pcg(u32 v) noexcept {
    const u32 state = v * 747796405u + 2891336453u;
    const u32 word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

[[nodiscard]] f32 lattice(i32 x, i32 y) noexcept {
    return static_cast<f32>(pcg(static_cast<u32>(x) + pcg(static_cast<u32>(y))) >> 8u) * (1.0f / 16777216.0f);
}

[[nodiscard]] f32 value_noise(Vec2 p) noexcept {
    const Vec2 i = glm::floor(p);
    const Vec2 f = p - i;
    const Vec2 u = f * f * (3.0f - 2.0f * f);
    const auto cx = static_cast<i32>(i.x);
    const auto cy = static_cast<i32>(i.y);
    const f32 a = lattice(cx, cy);
    const f32 b = lattice(cx + 1, cy);
    const f32 d = lattice(cx, cy + 1);
    const f32 e = lattice(cx + 1, cy + 1);
    return glm::mix(glm::mix(a, b, u.x), glm::mix(d, e, u.x), u.y);
}

/// The values foliage_pass.cpp uploads (wind_gpu): normalized direction, clamped parameters.
struct WindParams {
    Vec2 dir{1.0f, 0.0f};
    f32 strength = 0.0f;
    f32 gust = 0.0f;
    f32 turbulence = 24.0f;
    f32 istr = 0.0f;
};

[[nodiscard]] WindParams params_of(const FoliageWindState& w) noexcept {
    const f32 len = std::sqrt(w.direction[0] * w.direction[0] + w.direction[1] * w.direction[1]);
    const bool ok = std::isfinite(len) && len > 1e-4f;
    return {.dir = ok ? Vec2(w.direction[0] / len, w.direction[1] / len) : Vec2(1.0f, 0.0f),
            .strength = std::max(w.strength, 0.0f), .gust = std::max(w.gust_strength, 0.0f),
            .turbulence = std::max(w.turbulence_scale_m, 0.01f), .istr = std::max(w.interaction_strength, 0.0f)};
}

[[nodiscard]] f32 unorm8(u32 c, u32 shift) noexcept {
    return static_cast<f32>((c >> shift) & 0xFFu) / 255.0f;
}

} // namespace

Vec3 instance_local_to_world(const FoliageInstance& instance, Vec3 local) noexcept {
    // Same yaw convention as foliage_rotate_yaw (foliage_common.slang).
    const f32 s = std::sin(instance.yaw);
    const f32 c = std::cos(instance.yaw);
    const Vec3 v = local * instance.scale;
    return Vec3{c * v.x + s * v.z, v.y, -s * v.x + c * v.z};
}

Vec3 wind_displacement(const FoliageWindState& wind, std::span<const FoliageInteractor> interactors,
                       const FoliageInstance& instance, const WindSpecies& species, const WindVertex& vertex) noexcept {
    const WindParams w = params_of(wind);
    const Vec3 base(instance.position[0], instance.position[1], instance.position[2]);
    const Vec3 rel = instance_local_to_world(instance, vertex.local_position);
    const f32 H = std::max(species.height * instance.scale, 1e-3f);
    const f32 h = std::clamp(rel.y / H, 0.0f, 1.0f);
    Vec3 disp(0.0f);
    if (w.strength > 0.0f) {
        const Vec3 normal = glm::normalize(instance_local_to_world(FoliageInstance{.yaw = instance.yaw}, vertex.local_normal));
        const f32 n = value_noise((Vec2(base.x, base.z) - Vec2(wind.scroll_offset[0], wind.scroll_offset[1])) / w.turbulence);
        const f32 s = w.strength * std::max(1.0f + w.gust * (2.0f * n - 1.0f), 0.0f);
        const f32 t = wind.time_s;
        const f32 phase = static_cast<f32>(instance.seed & 0xFFFFu) * (kTwoPi / 65536.0f);
        const Vec3 dir(w.dir.x, 0.0f, w.dir.y);
        const f32 wb = vertex.has_color ? unorm8(vertex.color, 0u)
                                        : std::clamp(glm::length(Vec2(rel.x, rel.z)) / (0.5f * H), 0.0f, 1.0f) * h;
        const f32 pb = vertex.has_color ? unorm8(vertex.color, 16u) * kTwoPi : glm::dot(rel, Vec3(1.3f, 0.7f, 1.1f));
        const f32 wl = vertex.has_color ? unorm8(vertex.color, 8u) : h;
        disp += dir * (s * species.trunk_sway * 0.04f * H * h * h * (0.75f + 0.25f * std::sin(1.7f * t + phase)));
        disp += (dir + Vec3(0.0f, 0.5f, 0.0f)) *
                (s * species.branch_flutter * 0.03f * H * wb * std::sin(4.3f * t + phase + pb));
        disp += normal * (s * species.leaf_jitter * 0.01f * H * wl * std::sin(11.0f * t + phase + 3.0f * pb));
    }
    for (usize i = 0; i < std::min<usize>(interactors.size(), kMaxFoliageInteractors); ++i) {
        const f32 r = std::max(interactors[i].radius, 0.0f);
        const Vec2 delta(base.x - interactors[i].position[0], base.z - interactors[i].position[2]);
        const f32 dist = glm::length(delta);
        if (r <= 0.0f || dist >= r || dist < 1e-4f) continue;
        const f32 f = (1.0f - dist / r) * (1.0f - dist / r) * w.istr;
        const Vec2 away = delta / dist;
        disp += Vec3(away.x, 0.0f, away.y) * (f * 0.5f * r * h) - Vec3(0.0f, f * 0.25f * rel.y, 0.0f);
    }
    return disp;
}

f32 wind_max_displacement(const FoliageWindState& wind, std::span<const FoliageInteractor> interactors,
                          const WindSpecies& species, f32 scale) noexcept {
    const WindParams w = params_of(wind);
    const f32 H = std::max(species.height * scale, 1e-3f);
    const f32 s = w.strength * (1.0f + w.gust);
    f32 m = s * H * (0.04f * std::abs(species.trunk_sway) + 0.03f * std::sqrt(1.25f) * std::abs(species.branch_flutter) +
                     0.01f * std::abs(species.leaf_jitter));
    f32 push = 0.0f;
    for (const FoliageInteractor& it : interactors) push = std::max(push, it.radius);
    if (push > 0.0f) m += w.istr * (0.5f * push + 0.25f * H);
    return std::max(m, 0.0f);
}

} // namespace yr::render::foliage
