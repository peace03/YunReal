// 2.5-B3 waterfall path resampling: Catmull-Rom centre line -> equal arc-length rows carrying the
// gravity speed, the travel-time flow coordinate and the sheet frame (waterfall.slang reads them).
#include "yunreal/render/pbr_passes.hpp"

#include <algorithm>
#include <cmath>

namespace yr::render::waterfall {

namespace {

[[nodiscard]] Vec3 catmull_rom(Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3, f32 t) noexcept {
    const f32 t2 = t * t;
    const f32 t3 = t2 * t;
    return 0.5f * ((2.0f * p1) + (-p0 + p2) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t2 +
                   (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * t3);
}

[[nodiscard]] f32 finite_or(f32 v, f32 fallback) noexcept {
    return std::isfinite(v) ? v : fallback;
}

} // namespace

std::vector<Row> build_rows(const PbrWaterfallData& w, u32 rows) {
    rows = std::max(rows, 2u);
    std::vector<Vec3> pts;
    for (const auto& p : w.path) {
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return {};
        const Vec3 v(p[0], p[1], p[2]);
        if (pts.empty() || glm::length(v - pts.back()) > 1e-4f) pts.push_back(v);
        if (pts.size() == 16u) break;
    }
    if (pts.size() < 2u) return {};

    // Dense polyline (16 samples per segment, end points mirrored for the outer tangents).
    constexpr u32 kSub = 16;
    std::vector<Vec3> dense;
    const usize n = pts.size();
    for (usize i = 0; i + 1u < n; ++i) {
        const Vec3 p0 = i == 0u ? 2.0f * pts[0] - pts[1] : pts[i - 1u];
        const Vec3 p3 = i + 2u < n ? pts[i + 2u] : 2.0f * pts[n - 1u] - pts[n - 2u];
        for (u32 k = 0; k < kSub; ++k) {
            dense.push_back(catmull_rom(p0, pts[i], pts[i + 1u], p3, static_cast<f32>(k) / kSub));
        }
    }
    dense.push_back(pts.back());
    std::vector<f32> arc(dense.size(), 0.0f);
    for (usize i = 1; i < dense.size(); ++i) arc[i] = arc[i - 1u] + glm::length(dense[i] - dense[i - 1u]);
    const f32 total = arc.back();
    if (!(total > 1e-3f)) return {};

    const f32 v0 = std::max(finite_or(w.lip_speed_mps, 1.5f), 0.05f);
    const f32 stretch = std::clamp(finite_or(w.stretch, 1.0f), 0.0f, 1.0f);
    const f32 width = std::max(finite_or(w.width_m, 3.0f), 0.01f);
    const f32 spread = std::max(finite_or(w.spread, 1.5f), 0.01f);
    Vec3 side_in(w.side[0], w.side[1], w.side[2]);
    if (!std::isfinite(side_in.x) || !std::isfinite(side_in.y) || !std::isfinite(side_in.z)) side_in = Vec3(1.0f, 0.0f, 0.0f);
    const f32 top_y = dense.front().y;

    std::vector<Row> out(rows);
    usize seg = 0;
    for (u32 r = 0; r < rows; ++r) {
        const f32 s = total * static_cast<f32>(r) / static_cast<f32>(rows - 1u);
        while (seg + 2u < dense.size() && arc[seg + 1u] < s) ++seg;
        const f32 len = std::max(arc[seg + 1u] - arc[seg], 1e-6f);
        const f32 t = std::clamp((s - arc[seg]) / len, 0.0f, 1.0f);
        Row& row = out[r];
        row.position = glm::mix(dense[seg], dense[seg + 1u], t);
        row.tangent = glm::normalize(dense[seg + 1u] - dense[seg]);
        Vec3 side = side_in - row.tangent * glm::dot(side_in, row.tangent);
        if (glm::length(side) < 1e-3f) {
            side = glm::cross(row.tangent, Vec3(0.0f, 0.0f, 1.0f));
            if (glm::length(side) < 1e-3f) side = Vec3(1.0f, 0.0f, 0.0f);
        }
        row.side = glm::normalize(side);
        row.normal = glm::normalize(glm::cross(row.tangent, row.side));
        row.arc_m = s;
        row.drop_m = std::max(top_y - row.position.y, 0.0f);
        const f32 v = std::sqrt(v0 * v0 + 2.0f * water::kGravity * row.drop_m);
        row.speed_mps = v0 * std::pow(v / v0, stretch);
        row.half_width_m = 0.5f * width * (1.0f + (spread - 1.0f) * (s / total));
    }
    // Travel time in pattern meters: Y(s) = v0 * integral ds / speed (trapezoid over the rows).
    for (u32 r = 1; r < rows; ++r) {
        const f32 ds = out[r].arc_m - out[r - 1u].arc_m;
        out[r].flow_y = out[r - 1u].flow_y + v0 * ds * 0.5f * (1.0f / out[r].speed_mps + 1.0f / out[r - 1u].speed_mps);
    }
    return out;
}

} // namespace yr::render::waterfall
