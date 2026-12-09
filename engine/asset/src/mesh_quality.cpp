// Render-quality metrics (see mesh_quality.hpp): topology metrics on the welded mesh here, UV
// metrics and the asset-wide verdict in mesh_quality_uv.cpp.
//
// - razor edge: an edge shared by exactly two triangles, convex (the second triangle bends below
//   the first one's plane), whose face normals turn by more than razor_angle_deg. Measured by
//   length so the ratio does not depend on the tessellation.
// - shading pinch: a vertex with pinch_min_narrow or more corners narrower than pinch_angle_deg
//   whose normals spread more than pinch_curvature_deg (a cone apex / UV sphere pole; a flat cap
//   fan is not a pinch because the shading does not change across it).
// - sliver: longest edge^2 / (2 * area) above sliver_aspect, degenerate triangles included.

#include "yunreal/asset/mesh_quality.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <unordered_map>

namespace yr::asset {

namespace {

struct V3 {
    f64 x = 0.0, y = 0.0, z = 0.0;
};

[[nodiscard]] V3 to_v3(const std::array<f32, 3>& p) { return {p[0], p[1], p[2]}; }
[[nodiscard]] V3 sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
[[nodiscard]] V3 add(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
[[nodiscard]] f64 dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
[[nodiscard]] V3 cross(V3 a, V3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
[[nodiscard]] f64 length(V3 a) { return std::sqrt(dot(a, a)); }
[[nodiscard]] V3 normalized(V3 a) {
    const f64 l = length(a);
    return l > 0.0 ? V3{a.x / l, a.y / l, a.z / l} : V3{};
}

[[nodiscard]] f64 angle_between(V3 a, V3 b) {
    return std::acos(std::clamp(dot(a, b), -1.0, 1.0)) * 180.0 / std::numbers::pi;
}

struct EdgeUse {
    u32 count = 0;
    u32 tri[2]{0, 0};
};

} // namespace

namespace quality_detail {

MeshQualityMetrics geometry_metrics(const QualityMesh& mesh, const MeshQualityOptions& o,
                                    f64& razor_length, f64& edge_length) {
    MeshQualityMetrics m;
    razor_length = 0.0;
    edge_length = 0.0;
    const PartMesh welded = weld_part(mesh.name, mesh.positions, mesh.indices);
    const std::size_t tri_count = welded.indices.size() / 3;
    m.triangle_count = tri_count;
    if (tri_count == 0) {
        return m;
    }
    const auto at = [&](u32 v) { return to_v3(welded.positions[v]); };
    std::vector<V3> normals(tri_count);
    std::vector<bool> degenerate(tri_count, false);
    std::unordered_map<u64, EdgeUse> edges;
    edges.reserve(tri_count * 2);
    // Narrow corners per vertex: count and their face normals' sum (for the spread test).
    std::vector<u32> narrow_count(welded.positions.size(), 0);
    const f64 pinch_rad = o.pinch_angle_deg * std::numbers::pi / 180.0;

    for (std::size_t t = 0; t < tri_count; ++t) {
        const u32 i[3] = {welded.indices[t * 3], welded.indices[t * 3 + 1], welded.indices[t * 3 + 2]};
        const V3 p[3] = {at(i[0]), at(i[1]), at(i[2])};
        const V3 n = cross(sub(p[1], p[0]), sub(p[2], p[0]));
        const f64 area2 = length(n);
        f64 longest2 = 0.0;
        for (int k = 0; k < 3; ++k) {
            const V3 e = sub(p[(k + 1) % 3], p[k]);
            longest2 = std::max(longest2, dot(e, e));
        }
        const bool repeated = i[0] == i[1] || i[1] == i[2] || i[0] == i[2];
        if (repeated || !(area2 > 0.0) || longest2 / area2 > o.sliver_aspect) {
            ++m.sliver_count;
        }
        if (repeated || !(area2 > 1e-18)) {
            degenerate[t] = true;
            continue;
        }
        normals[t] = V3{n.x / area2, n.y / area2, n.z / area2};
        for (int k = 0; k < 3; ++k) {
            const u32 a = i[k];
            const u32 b = i[(k + 1) % 3];
            const u64 key = (static_cast<u64>(std::min(a, b)) << 32) | std::max(a, b);
            EdgeUse& use = edges[key];
            if (use.count < 2) {
                use.tri[use.count] = static_cast<u32>(t);
            }
            ++use.count;
            // Corner angle at vertex i[k].
            const V3 e1 = sub(p[(k + 1) % 3], p[k]);
            const V3 e2 = sub(p[(k + 2) % 3], p[k]);
            const f64 corner = std::atan2(length(cross(e1, e2)), dot(e1, e2));
            if (corner < pinch_rad) {
                ++narrow_count[a];
            }
        }
    }
    m.sliver_ratio = static_cast<f64>(m.sliver_count) / static_cast<f64>(tri_count);

    for (const auto& [key, use] : edges) {
        const u32 a = static_cast<u32>(key >> 32);
        const u32 b = static_cast<u32>(key & 0xffffffffu);
        const f64 len = length(sub(at(a), at(b)));
        edge_length += len;
        ++m.edge_count;
        if (use.count != 2) {
            continue; // open / non-manifold edges belong to the mechanical lint
        }
        const V3 na = normals[use.tri[0]];
        const V3 nb = normals[use.tri[1]];
        if (angle_between(na, nb) <= o.razor_angle_deg) {
            continue;
        }
        // Convex when the second triangle's far vertex lies below the first triangle's plane.
        const u32* tb = &welded.indices[static_cast<std::size_t>(use.tri[1]) * 3];
        u32 far = tb[0];
        for (int k = 0; k < 3; ++k) {
            if (tb[k] != a && tb[k] != b) {
                far = tb[k];
            }
        }
        if (dot(na, sub(at(far), at(a))) < 0.0) {
            ++m.razor_edge_count;
            razor_length += len;
        }
    }
    m.razor_edge_ratio = edge_length > 0.0 ? razor_length / edge_length : 0.0;

    // Pinches: only vertices with enough narrow corners pay for the spread test.
    std::vector<std::vector<u32>> narrow_tris;
    std::unordered_map<u32, std::size_t> slot;
    for (u32 v = 0; v < narrow_count.size(); ++v) {
        if (narrow_count[v] >= std::max(o.pinch_min_narrow, 1u)) {
            slot.emplace(v, narrow_tris.size());
            narrow_tris.emplace_back();
        }
    }
    if (!slot.empty()) {
        for (std::size_t t = 0; t < tri_count; ++t) {
            if (degenerate[t]) {
                continue;
            }
            for (int k = 0; k < 3; ++k) {
                const u32 v = welded.indices[t * 3 + k];
                const auto it = slot.find(v);
                if (it == slot.end()) {
                    continue;
                }
                const V3 p0 = at(v);
                const V3 e1 = sub(at(welded.indices[t * 3 + (k + 1) % 3]), p0);
                const V3 e2 = sub(at(welded.indices[t * 3 + (k + 2) % 3]), p0);
                if (std::atan2(length(cross(e1, e2)), dot(e1, e2)) < pinch_rad) {
                    narrow_tris[it->second].push_back(static_cast<u32>(t));
                }
            }
        }
        for (const auto& tris : narrow_tris) {
            V3 mean{};
            for (const u32 t : tris) {
                mean = add(mean, normals[t]);
            }
            mean = normalized(mean);
            f64 spread = 0.0;
            for (const u32 t : tris) {
                spread = std::max(spread, angle_between(mean, normals[t]));
            }
            if (length(mean) == 0.0 || spread > o.pinch_curvature_deg) {
                ++m.shading_pinch_count;
            }
        }
    }
    return m;
}

} // namespace quality_detail

} // namespace yr::asset
