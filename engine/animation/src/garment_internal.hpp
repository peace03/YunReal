#pragma once

// Item 212 (Phase E2): grid links and cuts shared by the XPBD and ThreadFit garment solvers.

#include "yunreal/animation/garment.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <vector>

namespace yr::animation::garment_detail {

/// garment_common.cpp: body skin weights around `p`, then the four largest.
void nearest_weights(const SkinnedMeshData& body, std::span<const u8> use, const Vec3& p, std::map<u32, f32>& out);
void top4(const std::map<u32, f32>& m, std::array<u32, 4>& joints, Vec4& weights);

/// garment_sewn_display.cpp: refinement stencils of one welded layer.
[[nodiscard]] SewnDisplay refine_sewn_layer(const SewnPattern& pattern, std::span<const u32> node_of, const GarmentLayerDesc& layer);

enum class LinkFamily : u8 { Warp = 0, Weft = 1, Shear = 2, Bend = 3 };

struct GridLink {
    u32 i = 0;
    u32 j = 0;
    LinkFamily family = LinkFamily::Warp;
    Vec2 a{0.0f}; ///< grid coordinates (row, col) of i
    Vec2 b{0.0f}; ///< of j, columns unwrapped across a closed seam
};

/// ThreadFit codec.grid order: warp (1,0), weft (0,1), shear (1,1) (1,-1), bend (2,0) (0,2).
[[nodiscard]] inline std::vector<GridLink> grid_links(const GarmentLayerDesc& l) {
    std::vector<GridLink> out;
    const i32 R = static_cast<i32>(l.rows), C = static_cast<i32>(l.cols);
    const auto add = [&](i32 di, i32 dj, LinkFamily f) {
        for (i32 r = 0; r + di < R; ++r) {
            for (i32 c = 0; c < C; ++c) {
                const i32 c2 = c + dj;
                if (!l.closed && (c2 < 0 || c2 >= C)) continue;
                if (l.closed && dj != 0 && C <= 2 * std::abs(dj)) continue;
                const u32 i = static_cast<u32>(r * C + c), j = static_cast<u32>((r + di) * C + ((c2 % C) + C) % C);
                out.push_back({i, j, f, Vec2(static_cast<f32>(r), static_cast<f32>(c)),
                               Vec2(static_cast<f32>(r + di), static_cast<f32>(c2))});
            }
        }
    };
    add(1, 0, LinkFamily::Warp);
    add(0, 1, LinkFamily::Weft);
    add(1, 1, LinkFamily::Shear);
    add(1, -1, LinkFamily::Shear);
    add(2, 0, LinkFamily::Bend);
    add(0, 2, LinkFamily::Bend);
    return out;
}

[[nodiscard]] inline bool segments_cross(Vec2 p, Vec2 p2, Vec2 q, Vec2 q2) noexcept {
    const auto orient = [](Vec2 a, Vec2 b, Vec2 c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); };
    const f32 d1 = orient(q, q2, p), d2 = orient(q, q2, p2), d3 = orient(p, p2, q), d4 = orient(p, p2, q2);
    return ((d1 > 0.0f) != (d2 > 0.0f)) && ((d3 > 0.0f) != (d4 > 0.0f));
}

/// True when the link crosses the cut a -> b (also across the closed seam, shifted by +-cols).
[[nodiscard]] inline bool link_cut(const GridLink& k, Vec2 a, Vec2 b, const GarmentLayerDesc& l) noexcept {
    for (const f32 s : {0.0f, static_cast<f32>(l.cols), -static_cast<f32>(l.cols)}) {
        if (!l.closed && s != 0.0f) continue;
        if (segments_cross(k.a + Vec2(0.0f, s), k.b + Vec2(0.0f, s), a, b)) return true;
    }
    return false;
}

/// Outward grid normal of node i from its row / column neighbours.
[[nodiscard]] inline Vec3 grid_normal(const GarmentLayerDesc& l, std::span<const Vec3> x, u32 i) noexcept {
    const u32 C = l.cols, r = i / C, c = i % C;
    const u32 cl = l.closed ? (c + C - 1) % C : (c == 0 ? c : c - 1);
    const u32 cr = l.closed ? (c + 1) % C : (std::min)(c + 1, C - 1);
    const u32 ru = r == 0 ? r : r - 1, rd = (std::min)(r + 1, l.rows - 1);
    const Vec3 n = glm::cross(x[r * C + cr] - x[r * C + cl], x[rd * C + c] - x[ru * C + c]) * l.cover;
    const f32 len = glm::length(n);
    return len > 1e-12f ? n / len : Vec3(0.0f, 0.0f, 1.0f);
}

[[nodiscard]] inline Vec3 cap_len(const Vec3& a, f32 r) noexcept {
    const f32 s = glm::dot(a, a);
    return s > r * r ? a * (r / std::sqrt(s)) : a;
}

/// ThreadFit SweepBounds.inl: box of two capsule poses, expanded by the largest radius + pad.
struct SweepBox {
    Vec3 lo{0.0f}, hi{0.0f};
    SweepBox(const GarmentCapsule& a, const GarmentCapsule& b, f32 pad) noexcept {
        lo = glm::min(glm::min(a.a, a.b), glm::min(b.a, b.b));
        hi = glm::max(glm::max(a.a, a.b), glm::max(b.a, b.b));
        const f32 r = (std::max)((std::max)(a.ra, b.ra), (std::max)(a.rb, b.rb)) + pad;
        const f32 guard = (1.0f + r + glm::dot(glm::abs(lo), Vec3(1.0f)) + glm::dot(glm::abs(hi), Vec3(1.0f))) * 1e-5f;
        lo -= Vec3(r + guard);
        hi += Vec3(r + guard);
    }
    [[nodiscard]] bool possible(const Vec3& x, const Vec3& y) const noexcept {
        return !((x.z > hi.z && y.z > hi.z) || (x.z < lo.z && y.z < lo.z) || (x.y > hi.y && y.y > hi.y) ||
                 (x.y < lo.y && y.y < lo.y) || (x.x > hi.x && y.x > hi.x) || (x.x < lo.x && y.x < lo.x));
    }
};

[[nodiscard]] inline f64 ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

/// Rotation (unit quaternion) of a rigid root matrix.
[[nodiscard]] inline Quat root_rotation(const Mat4& m) noexcept { return glm::normalize(glm::quat_cast(Mat3(m))); }

} // namespace yr::animation::garment_detail
