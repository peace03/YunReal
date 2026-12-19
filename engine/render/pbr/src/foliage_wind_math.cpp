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

/// Rodrigues rotation of v around the unit axis k (foliage_rotate_axis).
[[nodiscard]] Vec3 rotate_axis(Vec3 v, Vec3 k, f32 a) noexcept {
    const f32 c = std::cos(a);
    const f32 s = std::sin(a);
    return v * c + glm::cross(k, v) * s + k * (glm::dot(k, v) * (1.0f - c));
}

[[nodiscard]] Vec3 yaw_rotate(Vec3 v, f32 yaw) noexcept {
    const f32 s = std::sin(yaw);
    const f32 c = std::cos(yaw);
    return Vec3{c * v.x + s * v.z, v.y, -s * v.x + c * v.z};
}

// Pivot Painter motion constants (foliage_wind.slang): bend amplitude per unit wind (rad) of a
// branch (element with children) and of a leaf element, leaf twist around its own axis.
constexpr f32 kBranchBend = 0.08f;
constexpr f32 kLeafBend = 0.2f;
constexpr f32 kLeafTwist = 0.3f;

constexpr f32 kDeg = 0.0174532925f;

/// One wind state at an instance (foliage_wind_state): strength, clock, direction, phase, gust front.
struct StateCtx {
    f32 s = 0.0f;
    f32 t = 0.0f;
    Vec3 dir{1.0f, 0.0f, 0.0f};
    Vec2 off{0.0f};
    f32 gust = 0.0f;
    f32 lambda = 1.0f;
    f32 rate = 1.0f;
    bool hierarchy = false;
};

/// foliage_wind_response: linear up to 1, then compressed.
[[nodiscard]] f32 response(f32 s) noexcept {
    return s / (1.0f + 0.3f * std::max(s - 1.0f, 0.0f));
}

/// Bend (x) and twist (y) angles of one element (foliage_element_angles).
[[nodiscard]] Vec2 element_angles(const StateCtx& st, const WindSpecies& sp, bool leaf, u32 hsh, f32 ext,
                                  Vec3 pivot_world) noexcept {
    const f32 ph = static_cast<f32>(hsh & 0xFFFFu) * (kTwoPi / 65536.0f);
    const f32 jit = static_cast<f32>((hsh >> 16u) & 0xFFu) / 255.0f;
    if (!st.hierarchy) {
        const f32 amp = leaf ? sp.leaf_jitter * kLeafBend : sp.branch_flutter * kBranchBend;
        const f32 freq = (leaf ? 3.2f : 1.4f) * (0.8f + 0.4f * jit) * std::clamp(std::sqrt(2.0f / ext), 0.6f, 1.6f);
        const f32 twist = leaf ? st.s * sp.leaf_jitter * kLeafTwist * std::sin(1.7f * freq * st.t + 2.0f * ph) : 0.0f;
        return {st.s * amp * (0.3f + 0.7f * std::sin(freq * st.t + ph)), twist};
    }
    const f32 jit2 = static_cast<f32>(hsh >> 24u) / 255.0f;
    const f32 front = glm::dot(Vec2(pivot_world.x, pivot_world.z) - st.off, Vec2(st.dir.x, st.dir.z)) / st.lambda;
    const f32 sc = response(st.s * (1.0f + 0.5f * st.gust * std::sin(kTwoPi * front)));
    const f32 amp = leaf ? sp.leaf_jitter * glm::mix(15.0f, 30.0f, jit) * kDeg : sp.branch_flutter * glm::mix(5.0f, 10.0f, jit) * kDeg;
    const f32 w = kTwoPi * (leaf ? glm::mix(4.0f, 8.0f, jit2) : glm::mix(1.0f, 2.0f, jit2)) * st.rate;
    const f32 bias = leaf ? 0.15f : 0.35f;
    const f32 bend = sc * amp * (bias + (1.0f - bias) * std::sin(w * st.t + ph));
    return {bend, leaf ? sc * amp * 0.5f * std::sin(1.3f * w * st.t + 2.0f * ph) : 0.0f};
}

/// Rest-relative position after the element chain of `element` (child first).
[[nodiscard]] Vec3 pivot_motion(Vec3 p, const StateCtx& st, Vec3 base, const FoliageInstance& inst,
                                const WindSpecies& sp, u32 element) noexcept {
    for (u32 i = 0; i < kMaxFoliagePivotDepth && element != kNoFoliagePivot && element < sp.pivots.size(); ++i) {
        const FoliagePivotElement& el = sp.pivots[element];
        const Vec3 pv = yaw_rotate(Vec3(el.pivot[0], el.pivot[1], el.pivot[2]) * inst.scale, inst.yaw);
        const Vec3 ax = yaw_rotate(Vec3(el.axis[0], el.axis[1], el.axis[2]), inst.yaw);
        const u32 hsh = pcg((element * 2654435769u) ^ inst.seed);
        const bool leaf = foliage_pivot_leaf(el.parent_flags);
        const f32 ext = std::max(el.extent * inst.scale, 0.05f);
        const Vec2 g = element_angles(st, sp, leaf, hsh, ext, base + pv);
        Vec3 k = glm::cross(ax, st.dir);
        if (glm::dot(k, k) < 0.04f) k = glm::cross(Vec3(0.0f, 1.0f, 0.0f), st.dir);
        k = glm::normalize(k);
        Vec3 q = p - pv;
        if (leaf) q = rotate_axis(q, ax, g.y);
        p = pv + rotate_axis(q, k, g.x);
        element = foliage_pivot_parent(el.parent_flags);
    }
    return p;
}

} // namespace

std::array<f32, 2> wind_lod_band(f32 lod1_end, f32 impostor_end, f32 fade_width, bool has_impostor) noexcept {
    // Static from the start of the LOD1 -> impostor cross-fade; fades over the last 40 % of the LOD1
    // range before it, at least a quarter of the distance (a cross-fade wider than the impostor
    // range starts before LOD1: no hard stop).
    const f32 stop = impostor_end - std::max(fade_width, 0.0f);
    if (!has_impostor || !std::isfinite(stop) || stop <= 0.0f) return {0.0f, 0.0f};
    const f32 width = std::max(0.4f * std::max(stop - std::max(lod1_end, 0.0f), 0.0f), 0.25f * stop);
    const f32 start = std::max(stop - width, 0.0f);
    return {std::min(start, stop - 1e-3f), stop};
}

f32 wind_lod_fade(std::array<f32, 2> band, f32 distance) noexcept {
    if (band[1] <= band[0]) return 1.0f;
    const f32 x = std::clamp((distance - band[0]) / (band[1] - band[0]), 0.0f, 1.0f);
    return 1.0f - x * x * (3.0f - 2.0f * x);
}

Vec3 instance_local_to_world(const FoliageInstance& instance, Vec3 local) noexcept {
    // Same yaw convention as foliage_rotate_yaw (foliage_common.slang).
    const f32 s = std::sin(instance.yaw);
    const f32 c = std::cos(instance.yaw);
    const Vec3 v = local * instance.scale;
    return Vec3{c * v.x + s * v.z, v.y, -s * v.x + c * v.z};
}

Vec3 wind_displacement(const FoliageWindState& wind, std::span<const FoliageInteractor> interactors,
                       const FoliageInstance& instance, const WindSpecies& species, const WindVertex& vertex,
                       u32 vertex_element, f32 lod_fade) noexcept {
    const WindParams w = params_of(wind);
    const Vec3 base(instance.position[0], instance.position[1], instance.position[2]);
    const Vec3 rel = instance_local_to_world(instance, vertex.local_position);
    const f32 H = std::max(species.height * instance.scale, 1e-3f);
    const f32 h = std::clamp(rel.y / H, 0.0f, 1.0f);
    Vec3 disp(0.0f);
    if (w.strength > 0.0f && lod_fade > 0.0f) {
        const Vec3 normal = glm::normalize(instance_local_to_world(FoliageInstance{.yaw = instance.yaw}, vertex.local_normal));
        const f32 n = value_noise((Vec2(base.x, base.z) - Vec2(wind.scroll_offset[0], wind.scroll_offset[1])) / w.turbulence);
        const f32 s = w.strength * std::max(1.0f + w.gust * (2.0f * n - 1.0f), 0.0f) * std::min(lod_fade, 1.0f);
        const f32 t = wind.time_s;
        const f32 phase = static_cast<f32>(instance.seed & 0xFFFFu) * (kTwoPi / 65536.0f);
        const Vec3 dir(w.dir.x, 0.0f, w.dir.y);
        const f32 wb = vertex.has_color ? unorm8(vertex.color, 0u)
                                        : std::clamp(glm::length(Vec2(rel.x, rel.z)) / (0.5f * H), 0.0f, 1.0f) * h;
        const f32 pb = vertex.has_color ? unorm8(vertex.color, 16u) * kTwoPi : glm::dot(rel, Vec3(1.3f, 0.7f, 1.1f));
        const f32 wl = vertex.has_color ? unorm8(vertex.color, 8u) : h;
        if (!species.pivots.empty()) {
            // Pivot Painter: element chain, then the length-preserving trunk bend.
            const StateCtx st{.s = s, .t = t, .dir = dir, .off = Vec2(wind.scroll_offset[0], wind.scroll_offset[1]),
                              .gust = w.gust, .lambda = std::max(0.5f * w.turbulence, 1.0f),
                              .rate = 0.85f + 0.3f * static_cast<f32>((instance.seed >> 16u) & 0xFFu) / 255.0f,
                              .hierarchy = wind.hierarchy_motion};
            Vec3 p = pivot_motion(rel, st, base, instance, species, vertex_element);
            const f32 hp = std::clamp(p.y / H, 0.0f, 1.0f);
            f32 k = 0.04f;
            f32 ts = s;
            f32 tt = t;
            if (st.hierarchy) {
                k = 0.5f * glm::mix(1.0f, 3.0f, static_cast<f32>(instance.seed >> 24u) / 255.0f) * kDeg;
                ts = response(s);
                tt *= st.rate;
            }
            const Vec3 bent =
                p + dir * (ts * species.trunk_sway * k * H * hp * hp * (0.75f + 0.25f * std::sin(1.7f * tt + phase)));
            const f32 bl = glm::length(bent);
            p = bl > 1e-5f ? bent * (glm::length(p) / bl) : bent;
            disp += p - rel; // rigid pieces: no per-vertex jitter (leaves flutter by their twist)
        } else {
            disp += dir * (s * species.trunk_sway * 0.04f * H * h * h * (0.75f + 0.25f * std::sin(1.7f * t + phase)));
            disp += (dir + Vec3(0.0f, 0.5f, 0.0f)) *
                    (s * species.branch_flutter * 0.03f * H * wb * std::sin(4.3f * t + phase + pb));
            disp += normal * (s * species.leaf_jitter * 0.01f * H * wl * std::sin(11.0f * t + phase + 3.0f * pb));
        }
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
    if (!species.pivots.empty()) {
        // Rotations move a point by at most angle x its pivot distance (<= the bounds diameter): one
        // leaf element and up to three branch elements per chain; the renormalized trunk bend moves
        // a point by at most twice its offset.
        // Item 191 hierarchy: branches <= 10 deg, leaves <= 30 deg bend + 15 deg twist, at most
        // 1.5x the strength through the gust front (the response only compresses).
        const f32 trunk = H * 0.08f * std::abs(species.trunk_sway);
        if (wind.hierarchy_motion && (species.branch_reach > 0.0f || species.leaf_reach > 0.0f)) {
            // Baked reaches: each branch element of a vertex's chain moves it by <= 10 deg x its
            // distance to that pivot, its leaf element by <= 45 deg x its distance to the leaf pivot.
            // 1.25 covers the parents seeing the point already moved by the child rotations.
            const f32 reach = std::abs(species.branch_flutter) * 10.0f * kDeg * species.branch_reach +
                              std::abs(species.leaf_jitter) * 45.0f * kDeg * species.leaf_reach;
            m = s * (1.5f * 1.25f * reach * scale + trunk);
        } else {
            const f32 angle = wind.hierarchy_motion
                                  ? 1.5f * (std::abs(species.branch_flutter) * 10.0f * kDeg * 3.0f +
                                            std::abs(species.leaf_jitter) * 45.0f * kDeg)
                                  : std::abs(species.branch_flutter) * kBranchBend * 3.0f +
                                        std::abs(species.leaf_jitter) * (kLeafBend + kLeafTwist);
            m = s * (angle * 2.0f * std::max(species.radius, 0.0f) * scale + trunk);
        }
    }
    f32 push = 0.0f;
    for (const FoliageInteractor& it : interactors) push = std::max(push, it.radius);
    if (push > 0.0f) m += w.istr * (0.5f * push + 0.25f * H);
    return std::max(m, 0.0f);
}

} // namespace yr::render::foliage
