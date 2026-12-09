// Orthographic silhouettes, reference foreground masks and the diff overlay
// (mesh_shape_diff.hpp).

#include "mesh_shape_internal.hpp"

#include <algorithm>
#include <cmath>

namespace yr::asset {

namespace shape_detail {

Result<Projected> project(std::span<const PartMesh> parts, ShapeView view) {
    Projected out;
    out.u_min = out.v_min = HUGE_VAL;
    out.u_max = out.v_max = -HUGE_VAL;
    for (const PartMesh& part : parts) {
        if (part.indices.size() % 3 != 0 ||
            std::ranges::any_of(part.indices, [&](u32 i) { return i >= part.positions.size(); })) {
            return make_error(ErrorCode::InvalidArgument, "Part has invalid triangle indices: " + part.name);
        }
        const u32 base = static_cast<u32>(out.points.size());
        for (const auto& p : part.positions) {
            std::array<f64, 2> q{};
            switch (view) {
            case ShapeView::front: q = {p[0], p[1]}; break;
            case ShapeView::side: q = {-static_cast<f64>(p[2]), p[1]}; break;
            case ShapeView::top: q = {p[0], -static_cast<f64>(p[2])}; break;
            }
            if (!std::isfinite(q[0]) || !std::isfinite(q[1])) {
                return make_error(ErrorCode::InvalidArgument, "Part has non-finite positions: " + part.name);
            }
            out.points.push_back(q);
        }
        for (const u32 i : part.indices) {
            out.indices.push_back(base + i);
        }
    }
    for (const u32 i : out.indices) {
        out.u_min = std::min(out.u_min, out.points[i][0]);
        out.u_max = std::max(out.u_max, out.points[i][0]);
        out.v_min = std::min(out.v_min, out.points[i][1]);
        out.v_max = std::max(out.v_max, out.points[i][1]);
    }
    if (out.indices.empty() || !(out.width() > 0.0) || !(out.height() > 0.0)) {
        return make_error(ErrorCode::InvalidArgument, "The mesh has no area in this view.");
    }
    return out;
}

void rasterize(const Projected& p, f64 s, f64 ox, f64 oy, SilhouetteMask& mask) {
    std::ranges::fill(mask.pixels, u8{0});
    const i64 w = mask.width;
    const i64 h = mask.height;
    const auto to_px = [&](const std::array<f64, 2>& q) {
        return std::array<f64, 2>{ox + (q[0] - p.u_min) * s, oy + (p.v_max - q[1]) * s};
    };
    for (std::size_t t = 0; t + 2 < p.indices.size(); t += 3) {
        const auto a = to_px(p.points[p.indices[t]]);
        const auto b = to_px(p.points[p.indices[t + 1]]);
        const auto c = to_px(p.points[p.indices[t + 2]]);
        const f64 area = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
        if (area == 0.0) {
            continue; // edge-on in this view; its neighbours cover the silhouette
        }
        const f64 sign = area > 0.0 ? 1.0 : -1.0;
        const i64 x0 = std::max<i64>(0, static_cast<i64>(std::floor(std::min({a[0], b[0], c[0]}) - 0.5)));
        const i64 x1 = std::min<i64>(w - 1, static_cast<i64>(std::ceil(std::max({a[0], b[0], c[0]}) - 0.5)));
        const i64 y0 = std::max<i64>(0, static_cast<i64>(std::floor(std::min({a[1], b[1], c[1]}) - 0.5)));
        const i64 y1 = std::min<i64>(h - 1, static_cast<i64>(std::ceil(std::max({a[1], b[1], c[1]}) - 0.5)));
        for (i64 y = y0; y <= y1; ++y) {
            const f64 cy = static_cast<f64>(y) + 0.5;
            for (i64 x = x0; x <= x1; ++x) {
                const f64 cx = static_cast<f64>(x) + 0.5;
                const f64 w0 = ((c[0] - b[0]) * (cy - b[1]) - (c[1] - b[1]) * (cx - b[0])) * sign;
                const f64 w1 = ((a[0] - c[0]) * (cy - c[1]) - (a[1] - c[1]) * (cx - c[0])) * sign;
                const f64 w2 = ((b[0] - a[0]) * (cy - a[1]) - (b[1] - a[1]) * (cx - a[0])) * sign;
                if (w0 >= 0.0 && w1 >= 0.0 && w2 >= 0.0) {
                    mask.pixels[static_cast<std::size_t>(y * w + x)] = 1;
                }
            }
        }
    }
}

u64 count(const SilhouetteMask& m) {
    return static_cast<u64>(std::ranges::count(m.pixels, u8{1}));
}

} // namespace shape_detail

Result<ShapeView> parse_shape_view(std::string_view name) {
    if (name.empty() || name == "front") {
        return ShapeView::front;
    }
    if (name == "side") {
        return ShapeView::side;
    }
    if (name == "top") {
        return ShapeView::top;
    }
    return make_error(ErrorCode::InvalidArgument, "view must be \"front\", \"side\" or \"top\".");
}

Result<BackgroundMode> parse_background_mode(std::string_view name) {
    if (name.empty() || name == "alpha") {
        return BackgroundMode::alpha;
    }
    if (name == "corner_color") {
        return BackgroundMode::corner_color;
    }
    return make_error(ErrorCode::InvalidArgument, "bg_mode must be \"alpha\" or \"corner_color\".");
}

Result<SilhouetteMask> reference_mask(const ImageRgba8& image, BackgroundMode mode, u8 tolerance) {
    const std::size_t n = static_cast<std::size_t>(image.width) * image.height;
    if (n == 0 || image.pixels.size() != n * 4) {
        return make_error(ErrorCode::InvalidArgument, "The reference image is empty or malformed.");
    }
    SilhouetteMask mask{.width = image.width, .height = image.height, .pixels = std::vector<u8>(n, 0)};
    f64 bg[3] = {0.0, 0.0, 0.0};
    if (mode == BackgroundMode::corner_color) {
        const std::size_t corners[4] = {0, image.width - 1u, n - image.width, n - 1};
        for (const std::size_t c : corners) {
            for (int k = 0; k < 3; ++k) {
                bg[k] += image.pixels[c * 4 + static_cast<std::size_t>(k)] / 4.0;
            }
        }
    }
    for (std::size_t i = 0; i < n; ++i) {
        const u8* px = &image.pixels[i * 4];
        bool inside = false;
        if (mode == BackgroundMode::alpha) {
            inside = px[3] >= 128;
        } else {
            for (int k = 0; k < 3 && !inside; ++k) {
                inside = std::abs(static_cast<f64>(px[k]) - bg[k]) > tolerance;
            }
        }
        mask.pixels[i] = inside ? 1 : 0;
    }
    if (shape_detail::count(mask) == 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "The reference image has no foreground (check bg_mode / bg_tolerance).");
    }
    return mask;
}

Result<SilhouetteMask> render_silhouette(std::span<const PartMesh> parts, ShapeView view, u32 width,
                                         u32 height, u32 margin) {
    if (width == 0 || height == 0 || width > 8192 || height > 8192 || 2 * margin >= std::min(width, height)) {
        return make_error(ErrorCode::InvalidArgument, "Silhouette size must be 1..8192 with a margin below half.");
    }
    auto p = shape_detail::project(parts, view);
    if (!p) {
        return std::unexpected(p.error());
    }
    const f64 s = std::min((width - 2.0 * margin) / p->width(), (height - 2.0 * margin) / p->height());
    SilhouetteMask mask{.width = width, .height = height,
                        .pixels = std::vector<u8>(static_cast<std::size_t>(width) * height, 0)};
    shape_detail::rasterize(*p, s, (width - p->width() * s) / 2.0, (height - p->height() * s) / 2.0, mask);
    return mask;
}

ImageRgba8 shape_diff_overlay(const ShapeDiffResult& result) {
    const SilhouetteMask& m = result.mesh_mask;
    const SilhouetteMask& r = result.reference_mask;
    ImageRgba8 out{.width = m.width, .height = m.height,
                   .pixels = std::vector<u8>(static_cast<std::size_t>(m.width) * m.height * 4, 255)};
    for (std::size_t i = 0; i < m.pixels.size() && i < r.pixels.size(); ++i) {
        const bool a = m.pixels[i] != 0;
        const bool b = r.pixels[i] != 0;
        const u8 rgb[4][3] = {{24, 24, 28}, {72, 120, 235}, {230, 70, 60}, {80, 200, 100}};
        const int k = (a ? 2 : 0) + (b ? 1 : 0); // 0 bg, 1 reference only, 2 mesh only, 3 match
        out.pixels[i * 4] = rgb[k][0];
        out.pixels[i * 4 + 1] = rgb[k][1];
        out.pixels[i * 4 + 2] = rgb[k][2];
    }
    return out;
}

} // namespace yr::asset
