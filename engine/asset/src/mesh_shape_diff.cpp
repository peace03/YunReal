// Mesh silhouette vs reference mask (mesh_shape_diff.hpp).
//
// 1. The reference is box-downsampled (majority) to the working resolution and padded by a quarter
//    of its longer side so a misaligned mesh is not clipped.
// 2. Isotropic alignment: one scale + offset per candidate (fit height centered; fit width anchored
//    bottom / top / center). Fitting the height wins unless a width fit raises the IoU by more than
//    kPreferHeight: a stretched mesh then reads as "too wide everywhere" instead of a blend, and a
//    mesh with a cut-off top stays aligned at its intact part instead of being stretched to fit.
// 3. IoU, symmetric mean contour distance (exact Euclidean distance transform of the boundaries),
//    aspect ratio of the projected bounds vs the reference's full-resolution bounds, and per-slice
//    mean widths / centers over the union of both silhouettes' rows.

#include "mesh_shape_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace yr::asset {

namespace {

using shape_detail::count;
using shape_detail::Projected;

struct Box {
    i64 x0 = 0, y0 = 0, x1 = 0, y1 = 0; ///< exclusive max
    [[nodiscard]] f64 w() const { return static_cast<f64>(x1 - x0); }
    [[nodiscard]] f64 h() const { return static_cast<f64>(y1 - y0); }
};

[[nodiscard]] Box bounds(const SilhouetteMask& m) {
    Box b{static_cast<i64>(m.width), static_cast<i64>(m.height), 0, 0};
    for (u32 y = 0; y < m.height; ++y) {
        for (u32 x = 0; x < m.width; ++x) {
            if (m.pixels[static_cast<std::size_t>(y) * m.width + x]) {
                b.x0 = std::min<i64>(b.x0, x);
                b.y0 = std::min<i64>(b.y0, y);
                b.x1 = std::max<i64>(b.x1, x + 1);
                b.y1 = std::max<i64>(b.y1, y + 1);
            }
        }
    }
    return b;
}

/// Majority box filter to `w` x `h`, placed at (pad, pad) of a (w + 2 pad) x (h + 2 pad) frame.
[[nodiscard]] SilhouetteMask working_reference(const SilhouetteMask& src, u32 w, u32 h, u32 pad) {
    std::vector<u32> integral(static_cast<std::size_t>(src.width + 1) * (src.height + 1), 0);
    for (u32 y = 0; y < src.height; ++y) {
        u32 row = 0;
        for (u32 x = 0; x < src.width; ++x) {
            row += src.pixels[static_cast<std::size_t>(y) * src.width + x];
            integral[static_cast<std::size_t>(y + 1) * (src.width + 1) + x + 1] =
                integral[static_cast<std::size_t>(y) * (src.width + 1) + x + 1] + row;
        }
    }
    const auto sum = [&](u32 x0, u32 y0, u32 x1, u32 y1) {
        const auto at = [&](u32 x, u32 y) { return integral[static_cast<std::size_t>(y) * (src.width + 1) + x]; };
        return at(x1, y1) + at(x0, y0) - at(x0, y1) - at(x1, y0);
    };
    SilhouetteMask out{.width = w + 2 * pad, .height = h + 2 * pad};
    out.pixels.assign(static_cast<std::size_t>(out.width) * out.height, 0);
    for (u32 y = 0; y < h; ++y) {
        const u32 sy0 = static_cast<u32>(static_cast<u64>(y) * src.height / h);
        const u32 sy1 = std::max(sy0 + 1, static_cast<u32>(static_cast<u64>(y + 1) * src.height / h));
        for (u32 x = 0; x < w; ++x) {
            const u32 sx0 = static_cast<u32>(static_cast<u64>(x) * src.width / w);
            const u32 sx1 = std::max(sx0 + 1, static_cast<u32>(static_cast<u64>(x + 1) * src.width / w));
            const u32 area = (sx1 - sx0) * (sy1 - sy0);
            out.pixels[static_cast<std::size_t>(y + pad) * out.width + x + pad] = 2 * sum(sx0, sy0, sx1, sy1) >= area ? 1 : 0;
        }
    }
    return out;
}

[[nodiscard]] f64 iou(const SilhouetteMask& a, const SilhouetteMask& b) {
    u64 inter = 0, uni = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) {
        inter += (a.pixels[i] & b.pixels[i]) ? 1u : 0u;
        uni += (a.pixels[i] | b.pixels[i]) ? 1u : 0u;
    }
    return uni ? static_cast<f64>(inter) / static_cast<f64>(uni) : 0.0;
}

[[nodiscard]] std::vector<u8> boundary(const SilhouetteMask& m) {
    std::vector<u8> out(m.pixels.size(), 0);
    const i64 w = m.width, h = m.height;
    const auto inside = [&](i64 x, i64 y) {
        return x >= 0 && y >= 0 && x < w && y < h && m.pixels[static_cast<std::size_t>(y * w + x)];
    };
    for (i64 y = 0; y < h; ++y) {
        for (i64 x = 0; x < w; ++x) {
            if (inside(x, y) && (!inside(x - 1, y) || !inside(x + 1, y) || !inside(x, y - 1) || !inside(x, y + 1))) {
                out[static_cast<std::size_t>(y * w + x)] = 1;
            }
        }
    }
    return out;
}

/// "No seed" in the distance transform: finite so the parabola intersections stay defined.
constexpr f64 kFar = 1e20;

/// Exact squared Euclidean distance transform of one row / column (lower envelope of parabolas,
/// Felzenszwalb & Huttenlocher).
void edt_1d(const std::vector<f64>& f, std::vector<f64>& d, std::vector<i64>& v, std::vector<f64>& z) {
    const i64 n = static_cast<i64>(f.size());
    constexpr f64 inf = std::numeric_limits<f64>::infinity();
    const auto meet = [&](i64 q, i64 p) {
        return ((f[static_cast<std::size_t>(q)] + static_cast<f64>(q * q)) -
                (f[static_cast<std::size_t>(p)] + static_cast<f64>(p * p))) / (2.0 * static_cast<f64>(q - p));
    };
    i64 k = 0;
    v[0] = 0;
    z[0] = -inf;
    z[1] = inf;
    for (i64 q = 1; q < n; ++q) {
        f64 s = meet(q, v[static_cast<std::size_t>(k)]);
        while (s <= z[static_cast<std::size_t>(k)]) {
            --k;
            s = meet(q, v[static_cast<std::size_t>(k)]);
        }
        ++k;
        v[static_cast<std::size_t>(k)] = q;
        z[static_cast<std::size_t>(k)] = s;
        z[static_cast<std::size_t>(k + 1)] = inf;
    }
    k = 0;
    for (i64 q = 0; q < n; ++q) {
        while (z[static_cast<std::size_t>(k + 1)] < static_cast<f64>(q)) {
            ++k;
        }
        const i64 p = v[static_cast<std::size_t>(k)];
        d[static_cast<std::size_t>(q)] = static_cast<f64>((q - p) * (q - p)) + f[static_cast<std::size_t>(p)];
    }
}

/// Distance of every pixel to the nearest seed pixel (infinity without seeds).
[[nodiscard]] std::vector<f64> distance_to(const std::vector<u8>& seeds, u32 w, u32 h) {
    std::vector<f64> grid(seeds.size());
    for (std::size_t i = 0; i < seeds.size(); ++i) {
        grid[i] = seeds[i] ? 0.0 : kFar;
    }
    const u32 n = std::max(w, h);
    std::vector<f64> f, d;
    std::vector<f64> z(n + 1);
    std::vector<i64> v(n);
    f.resize(h);
    d.resize(h);
    for (u32 x = 0; x < w; ++x) {
        for (u32 y = 0; y < h; ++y) f[y] = grid[static_cast<std::size_t>(y) * w + x];
        edt_1d(f, d, v, z);
        for (u32 y = 0; y < h; ++y) grid[static_cast<std::size_t>(y) * w + x] = d[y];
    }
    f.resize(w);
    d.resize(w);
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) f[x] = grid[static_cast<std::size_t>(y) * w + x];
        edt_1d(f, d, v, z);
        for (u32 x = 0; x < w; ++x) {
            grid[static_cast<std::size_t>(y) * w + x] =
                d[x] >= kFar * 0.5 ? std::numeric_limits<f64>::infinity() : std::sqrt(d[x]);
        }
    }
    return grid;
}

[[nodiscard]] f64 chamfer(const SilhouetteMask& a, const SilhouetteMask& b) {
    const auto ba = boundary(a);
    const auto bb = boundary(b);
    const auto da = distance_to(ba, a.width, a.height);
    const auto db = distance_to(bb, b.width, b.height);
    f64 sum_ab = 0.0, sum_ba = 0.0;
    u64 na = 0, nb = 0;
    for (std::size_t i = 0; i < ba.size(); ++i) {
        if (ba[i] && std::isfinite(db[i])) { sum_ab += db[i]; ++na; }
        if (bb[i] && std::isfinite(da[i])) { sum_ba += da[i]; ++nb; }
    }
    if (!na || !nb) {
        return static_cast<f64>(std::max(a.width, a.height));
    }
    return 0.5 * (sum_ab / static_cast<f64>(na) + sum_ba / static_cast<f64>(nb));
}

/// IoU a width fit must gain over the height fit to be chosen.
constexpr f64 kPreferHeight = 0.02;

struct Candidate {
    const char* mode;
    f64 s, ox, oy;
};

} // namespace

Result<ShapeDiffResult> diff_shape(std::span<const PartMesh> parts, const SilhouetteMask& reference,
                                   const ShapeDiffOptions& o) {
    const auto start = std::chrono::steady_clock::now();
    if (o.slices < 1 || o.slices > 64 || o.resolution < 32 || o.resolution > 2048 ||
        !(o.slice_tolerance_pct > 0.0) || !std::isfinite(o.slice_tolerance_pct)) {
        return make_error(ErrorCode::InvalidArgument, "slices must be 1..64, resolution 32..2048, slice tolerance > 0.");
    }
    if (reference.width == 0 || reference.height == 0 ||
        reference.pixels.size() != static_cast<std::size_t>(reference.width) * reference.height) {
        return make_error(ErrorCode::InvalidArgument, "The reference mask is empty or malformed.");
    }
    auto projected = shape_detail::project(parts, o.view);
    if (!projected) {
        return std::unexpected(projected.error());
    }
    const Projected& p = *projected;
    const Box full = bounds(reference);
    if (full.x1 <= full.x0) {
        return make_error(ErrorCode::InvalidArgument, "The reference mask has no foreground.");
    }

    ShapeDiffResult result;
    ShapeDiffReport& r = result.report;
    r.view = o.view == ShapeView::front ? "front" : o.view == ShapeView::side ? "side" : "top";
    const f64 f = std::min(1.0, static_cast<f64>(o.resolution) / std::max(reference.width, reference.height));
    const u32 ww = std::max(1u, static_cast<u32>(std::lround(reference.width * f)));
    const u32 wh = std::max(1u, static_cast<u32>(std::lround(reference.height * f)));
    const u32 pad = std::max(ww, wh) / 4;
    result.reference_mask = working_reference(reference, ww, wh, pad);
    const SilhouetteMask& ref = result.reference_mask;
    r.work_width = ref.width;
    r.work_height = ref.height;
    const Box rb = bounds(ref);
    if (rb.x1 <= rb.x0) {
        return make_error(ErrorCode::InvalidArgument, "The reference foreground vanishes at this resolution.");
    }
    r.mesh_aspect = p.width() / p.height();
    r.ref_aspect = full.w() / full.h();
    r.aspect_ratio_err_pct = std::abs(r.mesh_aspect / r.ref_aspect - 1.0) * 100.0;

    SilhouetteMask mask{.width = ref.width, .height = ref.height,
                        .pixels = std::vector<u8>(ref.pixels.size(), 0)};
    const f64 cx = 0.5 * static_cast<f64>(rb.x0 + rb.x1);
    const f64 cy = 0.5 * static_cast<f64>(rb.y0 + rb.y1);
    const f64 s_h = rb.h() / p.height();
    const f64 s_w = rb.w() / p.width();
    std::vector<Candidate> candidates = {
        {"fit_height", s_h, cx - 0.5 * p.width() * s_h, static_cast<f64>(rb.y0)},
        {"fit_width_bottom", s_w, static_cast<f64>(rb.x0), static_cast<f64>(rb.y1) - p.height() * s_w},
        {"fit_width_top", s_w, static_cast<f64>(rb.x0), static_cast<f64>(rb.y0)},
        {"fit_width_center", s_w, static_cast<f64>(rb.x0), cy - 0.5 * p.height() * s_w},
    };
    f64 best = -1.0;
    for (const Candidate& c : candidates) {
        shape_detail::rasterize(p, c.s, c.ox, c.oy, mask);
        const f64 score = iou(mask, ref);
        if (score > best + (best < 0.0 ? 0.0 : kPreferHeight)) {
            best = score;
            r.align = {.mode = c.mode, .px_per_m = c.s, .offset_x_px = c.ox, .offset_y_px = c.oy};
        }
    }
    shape_detail::rasterize(p, r.align.px_per_m, r.align.offset_x_px, r.align.offset_y_px, mask);
    r.silhouette_iou = iou(mask, ref);
    r.contour_chamfer_px = chamfer(mask, ref);

    // Slices over the rows either silhouette covers.
    const Box mb = bounds(mask);
    const i64 y0 = mb.x1 > mb.x0 ? std::min(mb.y0, rb.y0) : rb.y0;
    const i64 y1 = mb.x1 > mb.x0 ? std::max(mb.y1, rb.y1) : rb.y1;
    const f64 rows = static_cast<f64>(y1 - y0);
    f64 hint_sum = 0.0;
    u32 hint_n = 0;
    for (u32 k = 0; k < o.slices; ++k) {
        const i64 a = y0 + static_cast<i64>(std::floor(rows * k / o.slices));
        const i64 b = std::max(a + 1, y0 + static_cast<i64>(std::floor(rows * (k + 1) / o.slices)));
        f64 rn = 0.0, mn = 0.0, rx = 0.0, mx = 0.0;
        for (i64 y = a; y < b && y < static_cast<i64>(ref.height); ++y) {
            for (u32 x = 0; x < ref.width; ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * ref.width + x;
                if (ref.pixels[i]) { rn += 1.0; rx += x; }
                if (mask.pixels[i]) { mn += 1.0; mx += x; }
            }
        }
        const f64 band = static_cast<f64>(b - a);
        ShapeSlice s{.index = k, .y_top = static_cast<f64>(a - y0) / rows, .y_bottom = static_cast<f64>(b - y0) / rows,
                     .ref_width_px = rn / band, .mesh_width_px = mn / band};
        if (rn == 0.0 && mn == 0.0) {
            s.status = "empty";
        } else if (rn == 0.0) {
            s.status = "extra";
            s.width_err_pct = 100.0;
            s.scale_x_hint = 0.0;
        } else if (mn == 0.0) {
            s.status = "missing";
            s.width_err_pct = -100.0;
        } else {
            s.width_err_pct = (mn - rn) / rn * 100.0;
            s.scale_x_hint = rn / mn;
            s.offset_x_m = (rx / rn - mx / mn) / r.align.px_per_m;
            s.status = std::abs(s.width_err_pct) <= o.slice_tolerance_pct ? "ok"
                       : s.width_err_pct > 0.0                            ? "too_wide"
                                                                          : "too_narrow";
            hint_sum += s.scale_x_hint;
            ++hint_n;
        }
        r.slice_errors.push_back(std::move(s));
    }
    // A whole-mesh stretch: every measured slice wants about the same x scale, and it is off.
    if (hint_n > 0) {
        const f64 mean = hint_sum / hint_n;
        const bool agree = std::ranges::all_of(r.slice_errors, [&](const ShapeSlice& s) {
            return s.mesh_width_px == 0.0 || s.ref_width_px == 0.0 ||
                   std::abs(s.scale_x_hint / mean - 1.0) * 100.0 <= o.slice_tolerance_pct;
        });
        if (agree && std::abs(1.0 / mean - 1.0) * 100.0 > o.slice_tolerance_pct) {
            r.global_scale_x_hint = mean;
        }
    }
    result.mesh_mask = std::move(mask);
    r.diff_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
    return result;
}

} // namespace yr::asset
