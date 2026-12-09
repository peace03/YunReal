// UV metrics, options and the asset-wide verdict of the render-quality metrics (mesh_quality.hpp).
//
// - UV overlap: each part's UV triangles are rasterized at cell centers onto a grid over its UV
//   bounds with a top-left fill rule (a center on an edge shared by two triangles counts once);
//   the ratio is cells covered twice or more / cells covered at all.
// - texel density: d = sqrt(uv area / surface area) per triangle; CV = area-weighted standard
//   deviation / mean over the whole asset.

#include "yunreal/asset/mesh_quality.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/mesh_recipe.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>

namespace yr::asset {

namespace quality_json_detail {

struct QualityOptionsJson {
    std::optional<f64> razor_angle_deg;
    std::optional<f64> max_razor_edge_ratio;
    std::optional<f64> pinch_angle_deg;
    std::optional<u32> pinch_min_narrow;
    std::optional<f64> pinch_curvature_deg;
    std::optional<u32> max_shading_pinch_count;
    std::optional<f64> sliver_aspect;
    std::optional<f64> max_sliver_ratio;
    std::optional<bool> check_uv_overlap;
    std::optional<f64> max_uv_overlap_ratio;
    std::optional<f64> max_texel_density_cv;
    std::optional<u32> uv_grid;
};

} // namespace quality_json_detail

namespace {

[[nodiscard]] f64 cross2(const std::array<f64, 2>& a, const std::array<f64, 2>& b, const std::array<f64, 2>& c) {
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}

/// Top-left rule for a counter-clockwise triangle in a y-up frame: a center exactly on an edge is
/// inside only for edges going left (top) or down (left side).
[[nodiscard]] bool top_left(const std::array<f64, 2>& a, const std::array<f64, 2>& b) {
    const f64 dx = b[0] - a[0];
    const f64 dy = b[1] - a[1];
    return dy < 0.0 || (dy == 0.0 && dx < 0.0);
}

[[nodiscard]] f64 surface_area(const QualityMesh& m, std::size_t t) {
    const auto& a = m.positions[m.indices[t * 3]];
    const auto& b = m.positions[m.indices[t * 3 + 1]];
    const auto& c = m.positions[m.indices[t * 3 + 2]];
    const f64 ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
    const f64 vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
    const f64 x = uy * vz - uz * vy, y = uz * vx - ux * vz, z = ux * vy - uy * vx;
    return 0.5 * std::sqrt(x * x + y * y + z * z);
}

[[nodiscard]] f64 uv_area(const QualityMesh& m, std::size_t t) {
    const auto& a = m.uvs[m.indices[t * 3]];
    const auto& b = m.uvs[m.indices[t * 3 + 1]];
    const auto& c = m.uvs[m.indices[t * 3 + 2]];
    return 0.5 * std::abs((f64(b[0]) - a[0]) * (f64(c[1]) - a[1]) - (f64(b[1]) - a[1]) * (f64(c[0]) - a[0]));
}

[[nodiscard]] bool in_range(const std::optional<f64>& v, f64 lo, f64 hi) {
    return !v || (std::isfinite(*v) && *v >= lo && *v <= hi);
}

struct Density {
    f64 w = 0.0, sum = 0.0, sum2 = 0.0;
    void add(f64 d, f64 weight) {
        w += weight;
        sum += d * weight;
        sum2 += d * d * weight;
    }
    [[nodiscard]] std::optional<f64> cv() const {
        if (!(w > 0.0) || !(sum > 0.0)) {
            return std::nullopt;
        }
        const f64 mean = sum / w;
        const f64 var = std::max(sum2 / w - mean * mean, 0.0);
        return std::sqrt(var) / mean;
    }
};

} // namespace

namespace quality_detail {

std::array<u64, 2> uv_overlap_cells(const QualityMesh& mesh, u32 grid) {
    const std::size_t tri_count = mesh.indices.size() / 3;
    f64 lo[2] = {HUGE_VAL, HUGE_VAL}, hi[2] = {-HUGE_VAL, -HUGE_VAL};
    for (const u32 i : mesh.indices) {
        for (int k = 0; k < 2; ++k) {
            lo[k] = std::min(lo[k], f64(mesh.uvs[i][k]));
            hi[k] = std::max(hi[k], f64(mesh.uvs[i][k]));
        }
    }
    const f64 span = std::max(hi[0] - lo[0], hi[1] - lo[1]);
    if (!(span > 0.0) || !std::isfinite(span)) {
        return {0, 0};
    }
    const f64 cell = span / grid;
    const u32 gw = std::clamp<u32>(static_cast<u32>(std::ceil((hi[0] - lo[0]) / cell)), 1u, grid);
    const u32 gh = std::clamp<u32>(static_cast<u32>(std::ceil((hi[1] - lo[1]) / cell)), 1u, grid);
    std::vector<u8> hits(static_cast<std::size_t>(gw) * gh, 0);
    for (std::size_t t = 0; t < tri_count; ++t) {
        std::array<f64, 2> p[3];
        for (int k = 0; k < 3; ++k) {
            const auto& uv = mesh.uvs[mesh.indices[t * 3 + k]];
            p[k] = {(uv[0] - lo[0]) / cell, (uv[1] - lo[1]) / cell};
        }
        f64 area = cross2(p[0], p[1], p[2]);
        if (area == 0.0 || !std::isfinite(area)) {
            continue;
        }
        if (area < 0.0) { // mirrored UV island: same coverage, flip to counter-clockwise
            std::swap(p[1], p[2]);
            area = -area;
        }
        const f64 x0 = std::min({p[0][0], p[1][0], p[2][0]}), x1 = std::max({p[0][0], p[1][0], p[2][0]});
        const f64 y0 = std::min({p[0][1], p[1][1], p[2][1]}), y1 = std::max({p[0][1], p[1][1], p[2][1]});
        const i64 cx0 = std::max<i64>(0, static_cast<i64>(std::floor(x0 - 0.5)));
        const i64 cx1 = std::min<i64>(gw - 1, static_cast<i64>(std::ceil(x1 - 0.5)));
        const i64 cy0 = std::max<i64>(0, static_cast<i64>(std::floor(y0 - 0.5)));
        const i64 cy1 = std::min<i64>(gh - 1, static_cast<i64>(std::ceil(y1 - 0.5)));
        const bool tl[3] = {top_left(p[1], p[2]), top_left(p[2], p[0]), top_left(p[0], p[1])};
        for (i64 cy = cy0; cy <= cy1; ++cy) {
            for (i64 cx = cx0; cx <= cx1; ++cx) {
                const std::array<f64, 2> c{static_cast<f64>(cx) + 0.5, static_cast<f64>(cy) + 0.5};
                const f64 w[3] = {cross2(p[1], p[2], c), cross2(p[2], p[0], c), cross2(p[0], p[1], c)};
                bool inside = true;
                for (int k = 0; k < 3 && inside; ++k) {
                    inside = w[k] > 0.0 || (w[k] == 0.0 && tl[k]);
                }
                if (inside) {
                    u8& h = hits[static_cast<std::size_t>(cy) * gw + static_cast<std::size_t>(cx)];
                    h = static_cast<u8>(std::min(h + 1, 2));
                }
            }
        }
    }
    u64 covered = 0, overlapped = 0;
    for (const u8 h : hits) {
        covered += h > 0 ? 1u : 0u;
        overlapped += h > 1 ? 1u : 0u;
    }
    return {overlapped, covered};
}

} // namespace quality_detail

Result<void> parse_mesh_quality_options(std::string_view json, MeshQualityOptions& o) {
    quality_json_detail::QualityOptionsJson in{};
    if (json.size() > 65536u) {
        return make_error(ErrorCode::InvalidArgument, "Quality options are too large.");
    }
    if (auto ec = glz::read_json(in, json); ec) {
        return make_error(ErrorCode::ParseError, "Failed to parse quality options.", glz::format_error(ec, json));
    }
    if (!in_range(in.razor_angle_deg, 0.0, 180.0) || !in_range(in.pinch_angle_deg, 0.0, 60.0) ||
        !in_range(in.pinch_curvature_deg, 0.0, 180.0) || !in_range(in.sliver_aspect, 1.0, 1e6) ||
        !in_range(in.max_razor_edge_ratio, 0.0, 1.0) || !in_range(in.max_sliver_ratio, 0.0, 1.0) ||
        !in_range(in.max_uv_overlap_ratio, 0.0, 1.0) || !in_range(in.max_texel_density_cv, 0.0, 100.0) ||
        (in.uv_grid && (*in.uv_grid < 16u || *in.uv_grid > 2048u)) ||
        (in.pinch_min_narrow && (*in.pinch_min_narrow < 3u || *in.pinch_min_narrow > 1024u))) {
        return make_error(ErrorCode::InvalidArgument,
                          "Quality options out of range (angles 0..180, pinch_angle_deg <= 60, "
                          "sliver_aspect >= 1, ratios 0..1, uv_grid 16..2048, pinch_min_narrow 3..1024).");
    }
    o.razor_angle_deg = in.razor_angle_deg.value_or(o.razor_angle_deg);
    o.max_razor_edge_ratio = in.max_razor_edge_ratio.value_or(o.max_razor_edge_ratio);
    o.pinch_angle_deg = in.pinch_angle_deg.value_or(o.pinch_angle_deg);
    o.pinch_min_narrow = in.pinch_min_narrow.value_or(o.pinch_min_narrow);
    o.pinch_curvature_deg = in.pinch_curvature_deg.value_or(o.pinch_curvature_deg);
    o.max_shading_pinch_count = in.max_shading_pinch_count.value_or(o.max_shading_pinch_count);
    o.sliver_aspect = in.sliver_aspect.value_or(o.sliver_aspect);
    o.max_sliver_ratio = in.max_sliver_ratio.value_or(o.max_sliver_ratio);
    o.check_uv_overlap = in.check_uv_overlap.value_or(o.check_uv_overlap);
    o.max_uv_overlap_ratio = in.max_uv_overlap_ratio.value_or(o.max_uv_overlap_ratio);
    o.max_texel_density_cv = in.max_texel_density_cv.value_or(o.max_texel_density_cv);
    o.uv_grid = in.uv_grid.value_or(o.uv_grid);
    return {};
}

Result<MeshQualityReport> analyze_mesh_quality(std::span<const QualityMesh> meshes,
                                               const MeshQualityOptions& o, u64 max_triangles) {
    const auto start = std::chrono::steady_clock::now();
    u64 triangles = 0;
    for (const QualityMesh& m : meshes) {
        if (m.indices.size() % 3 != 0 ||
            std::ranges::any_of(m.indices, [&](u32 i) { return i >= m.positions.size(); })) {
            return make_error(ErrorCode::InvalidArgument, "Mesh has invalid triangle indices: " + m.name);
        }
        if (!m.uvs.empty() && m.uvs.size() != m.positions.size()) {
            return make_error(ErrorCode::InvalidArgument, "Mesh UV count differs from its vertex count: " + m.name);
        }
        triangles += m.indices.size() / 3;
    }
    if (triangles > max_triangles) {
        return make_error(ErrorCode::InvalidArgument,
                          std::format("More than {} triangles for the quality metrics.", max_triangles));
    }
    MeshQualityReport report;
    f64 razor_len = 0.0, edge_len = 0.0;
    u64 overlapped = 0, covered = 0;
    Density all;
    for (const QualityMesh& mesh : meshes) {
        f64 r = 0.0, e = 0.0;
        MeshQualityPart part{.name = mesh.name, .metrics = quality_detail::geometry_metrics(mesh, o, r, e)};
        razor_len += r;
        edge_len += e;
        MeshQualityMetrics& m = part.metrics;
        report.total.razor_edge_count += m.razor_edge_count;
        report.total.shading_pinch_count += m.shading_pinch_count;
        report.total.sliver_count += m.sliver_count;
        report.total.triangle_count += m.triangle_count;
        report.total.edge_count += m.edge_count;
        const std::size_t tri_count = mesh.indices.size() / 3;
        Density own;
        bool has_uv = false;
        if (!mesh.uvs.empty()) {
            for (std::size_t t = 0; t < tri_count; ++t) {
                const f64 a3 = surface_area(mesh, t);
                const f64 a2 = uv_area(mesh, t);
                has_uv = has_uv || a2 > 1e-14;
                if (a3 > 1e-14) {
                    own.add(std::sqrt(a2 / a3), a3);
                }
            }
        }
        if (has_uv) {
            m.has_uv = true;
            report.total.has_uv = true;
            m.texel_density_cv = own.cv();
            all.w += own.w;
            all.sum += own.sum;
            all.sum2 += own.sum2;
            const auto cells = quality_detail::uv_overlap_cells(mesh, std::max(o.uv_grid, 16u));
            m.uv_overlap_ratio = cells[1] ? static_cast<f64>(cells[0]) / static_cast<f64>(cells[1]) : 0.0;
            overlapped += cells[0];
            covered += cells[1];
        }
        report.parts.push_back(std::move(part));
    }
    MeshQualityMetrics& t = report.total;
    t.razor_edge_ratio = edge_len > 0.0 ? razor_len / edge_len : 0.0;
    t.sliver_ratio = t.triangle_count ? static_cast<f64>(t.sliver_count) / static_cast<f64>(t.triangle_count) : 0.0;
    if (t.has_uv) {
        t.uv_overlap_ratio = covered ? static_cast<f64>(overlapped) / static_cast<f64>(covered) : 0.0;
        t.texel_density_cv = all.cv();
    }

    const auto worst = [&](auto&& key) {
        const MeshQualityPart* best = nullptr;
        for (const auto& p : report.parts) {
            if (!best || key(p.metrics) > key(best->metrics)) {
                best = &p;
            }
        }
        return best ? best->name : std::string();
    };
    const auto flag = [&](const char* type, const char* unit, f64 value, std::string part, std::string hint) {
        report.defects.push_back({.type = type, .part = std::move(part), .value = value, .unit = unit,
                                  .hint = std::move(hint)});
    };
    if (t.razor_edge_ratio > o.max_razor_edge_ratio) {
        flag("razor_edge", "ratio", t.razor_edge_ratio, worst([](const auto& m) { return m.razor_edge_ratio; }),
             std::format("{} convex edges sharper than {:.0f} deg ({:.1f}% of edge length); bevel or "
                         "chamfer them", t.razor_edge_count, o.razor_angle_deg, t.razor_edge_ratio * 100.0));
    }
    if (t.shading_pinch_count > o.max_shading_pinch_count) {
        flag("shading_pinch", "count", t.shading_pinch_count,
             worst([](const auto& m) { return f64(m.shading_pinch_count); }),
             std::format("{} vertices fan out narrow triangles over a curved surface (pole / apex); "
                         "lower the segments or add a cap ring", t.shading_pinch_count));
    }
    if (t.sliver_ratio > o.max_sliver_ratio) {
        flag("sliver", "ratio", t.sliver_ratio, worst([](const auto& m) { return m.sliver_ratio; }),
             std::format("{} of {} triangles are slivers (aspect > {:.0f}); retriangulate or remove "
                         "coplanar cuts", t.sliver_count, t.triangle_count, o.sliver_aspect));
    }
    if (o.check_uv_overlap && t.uv_overlap_ratio && *t.uv_overlap_ratio > o.max_uv_overlap_ratio) {
        flag("uv_overlap", "ratio", *t.uv_overlap_ratio,
             worst([](const auto& m) { return m.uv_overlap_ratio.value_or(0.0); }),
             std::format("{:.1f}% of the UV area is covered twice; separate the islands",
                         *t.uv_overlap_ratio * 100.0));
    }
    if (t.texel_density_cv && *t.texel_density_cv > o.max_texel_density_cv) {
        flag("texel_density", "cv", *t.texel_density_cv,
             worst([](const auto& m) { return m.texel_density_cv.value_or(0.0); }),
             std::format("texel density varies by CV {:.2f}; rescale the UV islands to one density",
                         *t.texel_density_cv));
    }
    report.ok = report.defects.empty();
    report.quality_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
    return report;
}

std::vector<QualityMesh> quality_meshes_from_recipe(const MeshRecipeModel& model) {
    std::vector<QualityMesh> out;
    out.reserve(model.parts.size());
    for (const PartMesh& part : model.parts) {
        const MeshAsset render = build_surface_mesh(part, model.hard_angle_deg, model.uv_scale);
        out.push_back(quality_mesh_from_asset(part.name, render, MeshInstance{}.world));
    }
    return out;
}

QualityMesh quality_mesh_from_asset(std::string name, const MeshAsset& mesh, const std::array<f32, 16>& m) {
    QualityMesh out{.name = std::move(name), .indices = mesh.indices};
    out.positions.reserve(mesh.vertices.size());
    out.uvs.reserve(mesh.vertices.size());
    for (const auto& v : mesh.vertices) {
        const auto& p = v.position;
        out.positions.push_back({m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12],
                                 m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13],
                                 m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14]});
        out.uvs.push_back(v.uv0);
    }
    return out;
}

} // namespace yr::asset
