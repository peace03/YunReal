// Phase J-4b: a procedural denture for heads whose mesh has none. Every crown is a superquadric (a rounded box) set on a
// dental arch, the gums a ridge behind their necks. Sizes are average adult crowns (mm), scaled by the head.

#include "yunreal/animation/skin_look.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace yr::animation {

namespace {

struct Crown {
    f32 width, height, depth; ///< mm
};
// Middle to back: central and lateral incisor, canine, two premolars, two molars.
constexpr std::array<Crown, 7> kUpper{{{8.4f, 9.6f, 5.0f}, {6.6f, 8.5f, 4.6f}, {7.5f, 9.3f, 5.6f}, {7.0f, 8.0f, 7.5f}, {6.8f, 7.4f, 7.5f}, {9.8f, 6.8f, 9.0f}, {9.0f, 6.4f, 9.0f}}};
constexpr std::array<Crown, 7> kLower{{{5.3f, 8.2f, 4.6f}, {5.9f, 8.2f, 4.8f}, {6.8f, 9.0f, 5.4f}, {7.0f, 8.0f, 6.8f}, {7.1f, 7.6f, 7.2f}, {10.6f, 7.0f, 9.0f}, {10.0f, 6.6f, 9.0f}}};

struct Arch {
    f32 a, b; ///< half width and depth of the ellipse (mm)
    [[nodiscard]] Vec3 at(f32 t) const { return {a * std::sin(t), 0.0f, b * (std::cos(t) - 1.0f)}; }
    [[nodiscard]] Vec3 out(f32 t) const { return glm::normalize(Vec3(std::sin(t) / a, 0.0f, std::cos(t) / b)); }
    /// Angle after `length` millimetres of the arch from `t`.
    [[nodiscard]] f32 walk(f32 t, f32 length) const {
        for (u32 i = 0; i < 16u; ++i) t += length / 16.0f / std::sqrt(a * a * std::cos(t) * std::cos(t) + b * b * std::sin(t) * std::sin(t));
        return t;
    }
};

[[nodiscard]] f32 spow(f32 v, f32 e) { return std::copysign(std::pow(std::abs(v), e), v); }

/// Closed grid of rows x sides quads; `fn(row 0 .. rows, side)` gives position and outward normal.
template <typename Fn> void grid(EyeMesh& m, u32 rows, u32 sides, bool around, Fn&& fn) {
    const u32 base = static_cast<u32>(m.positions.size()), across = around ? sides : sides + 1u;
    for (u32 r = 0; r <= rows; ++r) {
        for (u32 s = 0; s < across; ++s) {
            const auto [p, n] = fn(r, s);
            m.positions.push_back(p);
            m.normals.push_back(n);
        }
    }
    for (u32 r = 0; r < rows; ++r) {
        for (u32 s = 0; s < sides; ++s) {
            const u32 i = base + r * across + s, j = base + r * across + (s + 1u) % across;
            const std::array<u32, 6> v{i, j, i + across, j, j + across, i + across};
            // Outward winding whatever the direction of the parameters.
            const Vec3 face = glm::cross(m.positions[v[1]] - m.positions[v[0]], m.positions[v[2]] - m.positions[v[0]]) +
                              glm::cross(m.positions[v[4]] - m.positions[v[3]], m.positions[v[5]] - m.positions[v[3]]);
            const bool flip = glm::dot(face, m.normals[i] + m.normals[j] + m.normals[i + across] + m.normals[j + across]) < 0.0f;
            for (u32 k = 0; k < 6u; ++k) m.indices.push_back(v[flip ? 5u - k : k]);
        }
    }
}

void add_row(EyeMesh& m, const Vec3& edge, f32 mm, bool upper) {
    const std::array<Crown, 7>& crowns = upper ? kUpper : kLower;
    const Arch arch = upper ? Arch{25.0f, 34.0f} : Arch{22.5f, 31.0f};
    const f32 up = upper ? 1.0f : -1.0f; // from the biting edge to the gum
    for (const f32 side : {1.0f, -1.0f}) {
        f32 t = 0.0f;
        for (usize k = 0; k < crowns.size(); ++k) {
            const Crown& c = crowns[k];
            const f32 mid = arch.walk(t, 0.5f * c.width);
            t = arch.walk(t, c.width);
            const Vec3 out = arch.out(side * mid), along(out.z, 0.0f, -out.x);
            const f32 lateral = k == 1 && upper ? 0.7f : 0.0f; // lateral incisors are a little shorter
            const Vec3 centre = arch.at(side * mid) - out * (0.5f * c.depth) + Vec3(0.0f, up * (0.5f * c.height + lateral + 0.06f * static_cast<f32>(k * k)), 0.0f);
            const f32 box = k >= 3 ? 0.55f : 0.42f; // 0 = brick, 1 = ellipsoid
            constexpr u32 kRows = 14, kSides = 20;
            grid(m, kRows, kSides, true, [&](u32 r, u32 s) {
                const f32 v = std::numbers::pi_v<f32> * (static_cast<f32>(r) / kRows - 0.5f), u = 2.0f * std::numbers::pi_v<f32> * static_cast<f32>(s) / kSides;
                const f32 flat = (std::max)(std::cos(v), 0.0f), cv = spow(flat, box), sv = spow(std::sin(v), box);
                const f32 taper = 1.0f - 0.13f * (0.5f + 0.5f * sv * up); // narrower at the neck
                const Vec3 q(0.5f * c.width * cv * spow(std::cos(u), box) * taper * 1.01f, 0.5f * c.height * sv, 0.5f * c.depth * cv * spow(std::sin(u), 0.8f));
                const f32 nv = spow(flat, 2.0f - box);
                const Vec3 n(nv * spow(std::cos(u), 2.0f - box) / c.width, spow(std::sin(v), 2.0f - box) / c.height, nv * spow(std::sin(u), 1.2f) / c.depth);
                const f32 lean = 0.10f * (0.5f * c.height - up * q.y); // the crowns lean out a little towards the edge
                return std::pair{edge + mm * (centre + along * q.x + Vec3(0.0f, q.y, 0.0f) + out * (q.z + lean * 0.5f)),
                                 glm::normalize(along * n.x + Vec3(0.0f, n.y, 0.0f) + out * n.z + Vec3(0.0f, 1e-6f, 0.0f))};
            });
        }
    }
    // Gums: half a tube along the arch, its lower edge at the necks.
    constexpr u32 kAlong = 48, kRound = 10;
    grid(m, kAlong, kRound, false, [&](u32 r, u32 s) {
        const f32 t = arch.walk(0.0f, 50.0f) * (2.0f * static_cast<f32>(r) / kAlong - 1.0f);
        const f32 a = std::numbers::pi_v<f32> * (static_cast<f32>(s) / kRound - 0.5f); // edge .. fold
        const Vec3 out = arch.out(t);
        const f32 y = 12.0f + 5.0f * std::sin(a), z = -3.2f + 3.6f * std::cos(a);
        return std::pair{edge + mm * (arch.at(t) + Vec3(0.0f, up * y, 0.0f) + out * z), glm::normalize(out * std::cos(a) / 3.6f + Vec3(0.0f, up * std::sin(a) / 5.0f, 0.0f))};
    });
}

} // namespace

TeethMesh make_teeth(const Vec3& mouth, f32 head_height) {
    const f32 mm = 0.001f * head_height / 0.25f;
    TeethMesh t;
    add_row(t.upper, mouth + Vec3(0.0f, -1.0f, -6.5f) * mm, mm, true);
    add_row(t.lower, mouth + Vec3(0.0f, -1.6f, -8.6f) * mm, mm, false); // bites behind the upper row
    return t;
}

} // namespace yr::animation
