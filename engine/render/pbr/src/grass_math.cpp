// CPU mirror of shaders/pbr/grass_common.slang (placement grid, hashes, clump/patch noise, blade
// curve, interaction RT update): same constants and operation order; transcendental functions may
// differ in the last bits.
#include "yunreal/render/grass.hpp"

#include <algorithm>
#include <cmath>

namespace yr::render::grass {

namespace {

[[nodiscard]] f32 smooth01(f32 x) noexcept {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

[[nodiscard]] f32 smoothstep(f32 a, f32 b, f32 x) noexcept {
    return b > a ? smooth01((x - a) / (b - a)) : (x >= b ? 1.0f : 0.0f);
}

[[nodiscard]] f32 lattice(i32 x, i32 y, u32 seed) noexcept {
    return static_cast<f32>(pcg(static_cast<u32>(x) + pcg(static_cast<u32>(y) + seed)) >> 8u) * (1.0f / 16777216.0f);
}

[[nodiscard]] f32 value_noise(Vec2 p, u32 seed) noexcept {
    const Vec2 i = glm::floor(p);
    const Vec2 f = p - i;
    const Vec2 u = f * f * (3.0f - 2.0f * f);
    const auto cx = static_cast<i32>(i.x);
    const auto cy = static_cast<i32>(i.y);
    const f32 a = lattice(cx, cy, seed);
    const f32 b = lattice(cx + 1, cy, seed);
    const f32 d = lattice(cx, cy + 1, seed);
    const f32 e = lattice(cx + 1, cy + 1, seed);
    return glm::mix(glm::mix(a, b, u.x), glm::mix(d, e, u.x), u.y);
}

} // namespace

u32 pcg(u32 v) noexcept {
    const u32 state = v * 747796405u + 2891336453u;
    const u32 word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

f32 cell_random(i32 x, i32 z, u32 seed, u32 salt) noexcept {
    const u32 h = pcg(static_cast<u32>(x) + pcg(static_cast<u32>(z) + pcg(seed + salt * 0x9E3779B9u)));
    return static_cast<f32>(h >> 8u) * (1.0f / 16777216.0f);
}

Grid placement_grid(const ecs::GrassField& field, f32 camera_x, f32 camera_z) noexcept {
    const f32 density = std::isfinite(field.density_per_m2) ? std::max(field.density_per_m2, 1e-3f) : 1e-3f;
    const f32 radius = std::isfinite(field.radius_m) ? std::clamp(field.radius_m, 0.1f, 200.0f) : 0.1f;
    f32 spacing = 1.0f / std::sqrt(density);
    f32 cells = std::ceil(2.0f * radius / spacing) + 1.0f;
    if (cells > static_cast<f32>(kGrassMaxGridDim)) {
        spacing = 2.0f * radius / static_cast<f32>(kGrassMaxGridDim - 1u);
        cells = static_cast<f32>(kGrassMaxGridDim);
    }
    return {.spacing_m = spacing,
            .origin = {static_cast<i32>(std::floor((camera_x - radius) / spacing)),
                       static_cast<i32>(std::floor((camera_z - radius) / spacing))},
            .dim = static_cast<u32>(cells)};
}

f32 distance_keep(const ecs::GrassField& field, f32 d) noexcept {
    const f32 far_keep = std::clamp(field.far_keep, 0.01f, 1.0f);
    return glm::mix(1.0f, far_keep, smoothstep(field.lod_distance_m, field.radius_m, d));
}

f32 distance_height_scale(const ecs::GrassField& field, f32 d) noexcept {
    return smooth01((field.radius_m - d) / std::max(field.fade_m, 1e-3f));
}

Vec2 cell_position(i32 x, i32 z, f32 spacing_m, u32 seed) noexcept {
    return Vec2(static_cast<f32>(x) + cell_random(x, z, seed, 1u), static_cast<f32>(z) + cell_random(x, z, seed, 2u)) *
           spacing_m;
}

f32 patch_density(const ecs::GrassField& field, Vec2 p) noexcept {
    const f32 cov = std::clamp(field.patch_coverage, 0.0f, 1.0f);
    if (cov >= 1.0f) return 1.0f;
    if (cov <= 0.0f) return 0.0f;
    const f32 size = std::max(field.patch_size_m, 0.01f);
    const f32 n = 0.65f * value_noise(p / size, field.seed * 7u + 11u) +
                  0.35f * value_noise(p / (size * 0.37f), field.seed * 7u + 23u);
    const f32 edge = 1.0f - cov;
    return smoothstep(edge - 0.12f, edge + 0.12f, n);
}

Clump nearest_clump(const ecs::GrassField& field, Vec2 p) noexcept {
    const f32 cs = std::max(field.clump_size_m, 0.01f);
    const Vec2 g = glm::floor(p / cs);
    Clump best{};
    f32 best_d2 = 1e30f;
    for (i32 dz = -1; dz <= 1; ++dz) {
        for (i32 dx = -1; dx <= 1; ++dx) {
            const i32 cx = static_cast<i32>(g.x) + dx;
            const i32 cz = static_cast<i32>(g.y) + dz;
            const Vec2 c = (Vec2(static_cast<f32>(cx), static_cast<f32>(cz)) +
                            Vec2(0.15f + 0.7f * cell_random(cx, cz, field.seed, 7u),
                                 0.15f + 0.7f * cell_random(cx, cz, field.seed, 8u))) *
                           cs;
            const Vec2 dv = p - c;
            const f32 d2 = glm::dot(dv, dv);
            if (d2 < best_d2) {
                best_d2 = d2;
                best = {.center = c, .id = cell_random(cx, cz, field.seed, 9u)};
            }
        }
    }
    return best;
}

Vec2 tighten_to_clump(Vec2 p, Vec2 center, f32 tightness) noexcept {
    return center + (p - center) * (1.0f - 0.8f * std::clamp(tightness, 0.0f, 1.0f));
}

f32 macro_weight(const ecs::GrassField& field, Vec2 p) noexcept {
    const f32 size = std::max(field.macro_scale_m, 0.1f);
    const f32 n = 0.7f * value_noise(p / size, field.seed * 7u + 37u) +
                  0.3f * value_noise(p / (size * 0.31f), field.seed * 7u + 41u);
    return smoothstep(0.32f, 0.68f, n);
}

f32 width_profile(f32 t, f32 tip_taper) noexcept { return std::pow(std::max(1.0f - t, 0.0f), tip_taper); }

BladeCurve blade_curve(Vec3 root, f32 h, Vec2 facing, f32 lean, f32 bend, Vec2 push) noexcept {
    const Vec3 up(0.0f, 1.0f, 0.0f);
    // Tilt: the rest lean toward `facing` plus the push, as an angle (radians) capped just above
    // the ground; the tip swings on a circle of radius h.
    const Vec2 tilt = facing * lean + push;
    const f32 amount = glm::length(tilt);
    const f32 phi = std::min(amount, 1.45f);
    const Vec2 dir = amount > 1e-6f ? tilt / amount : Vec2(0.0f);
    const Vec3 nd = up * std::cos(phi) + Vec3(dir.x, 0.0f, dir.y) * std::sin(phi);
    const f32 b = std::clamp(bend, 0.0f, 1.0f);
    BladeCurve c{};
    c.p[0] = root;
    c.p[1] = root + glm::normalize(glm::mix(nd, up, b)) * (h * 0.36f);
    c.p[2] = root + glm::normalize(glm::mix(nd, up, 0.5f * b)) * (h * 0.7f);
    c.p[3] = root + nd * h;
    // Keep the arc length near h: scale about the root by h / (chord + polygon) / 2.
    const f32 poly = glm::length(c.p[1] - c.p[0]) + glm::length(c.p[2] - c.p[1]) + glm::length(c.p[3] - c.p[2]);
    const f32 est = 0.5f * (poly + glm::length(c.p[3] - c.p[0]));
    const f32 s = est > 1e-6f ? h / est : 1.0f;
    for (u32 i = 1; i < 4u; ++i) c.p[i] = root + (c.p[i] - root) * s;
    return c;
}

Vec3 bezier(const BladeCurve& c, f32 t) noexcept {
    const f32 u = 1.0f - t;
    return c.p[0] * (u * u * u) + c.p[1] * (3.0f * u * u * t) + c.p[2] * (3.0f * u * t * t) + c.p[3] * (t * t * t);
}

Vec3 bezier_tangent(const BladeCurve& c, f32 t) noexcept {
    const f32 u = 1.0f - t;
    return (c.p[1] - c.p[0]) * (3.0f * u * u) + (c.p[2] - c.p[1]) * (6.0f * u * t) + (c.p[3] - c.p[2]) * (3.0f * t * t);
}

f32 curve_length(const BladeCurve& c, u32 steps) noexcept {
    f32 len = 0.0f;
    Vec3 prev = c.p[0];
    for (u32 i = 1; i <= std::max(steps, 1u); ++i) {
        const Vec3 p = bezier(c, static_cast<f32>(i) / static_cast<f32>(std::max(steps, 1u)));
        len += glm::length(p - prev);
        prev = p;
    }
    return len;
}

std::array<u32, 2> interaction_texel(i32 cell_x, i32 cell_z) noexcept {
    const i32 r = static_cast<i32>(kGrassInteractionRes);
    return {static_cast<u32>(((cell_x % r) + r) % r), static_cast<u32>(((cell_z % r) + r) % r)};
}

Vec2 interaction_update(Vec2 prev, Vec2 texel_center, f32 dt, f32 recover_time_s, f32 strength,
                        std::span<const FoliageInteractor> interactors) noexcept {
    Vec2 v = prev * std::exp(-std::max(dt, 0.0f) / std::max(recover_time_s, 1e-3f));
    const usize count = std::min<usize>(interactors.size(), kMaxFoliageInteractors);
    for (usize i = 0; i < count; ++i) {
        const FoliageInteractor& it = interactors[i];
        const Vec2 delta = texel_center - Vec2(it.position[0], it.position[2]);
        const f32 d = glm::length(delta);
        if (!(it.radius > 0.0f) || d >= it.radius) continue;
        const f32 amount = std::min(std::max(strength, 0.0f) * smooth01(1.25f * (1.0f - d / it.radius)), 1.0f);
        const Vec2 dir = d > 1e-4f ? delta / d : Vec2(1.0f, 0.0f);
        const Vec2 cand = dir * amount;
        if (glm::dot(cand, cand) > glm::dot(v, v)) v = cand;
    }
    return v;
}

} // namespace yr::render::grass
