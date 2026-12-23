#include "yunreal/anim/blend_space.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

namespace yr::anim {

namespace {

[[nodiscard]] f32 blended_duration(const BlendSpaceEval& ev, std::span<const f32> durations) noexcept {
    f32 acc = 0.0f;
    for (u32 i = 0; i < ev.count; ++i) {
        acc += ev.weights[i].weight * durations[i];
    }
    return acc > 1e-4f ? acc : 1.0f;
}

[[nodiscard]] f32 cross2(Vec2 a, Vec2 b) noexcept { return a.x * b.y - a.y * b.x; }

[[nodiscard]] bool point_in_circumcircle(Vec2 p, Vec2 a, Vec2 b, Vec2 c) noexcept {
    const f64 ax = static_cast<f64>(a.x) - static_cast<f64>(p.x);
    const f64 ay = static_cast<f64>(a.y) - static_cast<f64>(p.y);
    const f64 bx = static_cast<f64>(b.x) - static_cast<f64>(p.x);
    const f64 by = static_cast<f64>(b.y) - static_cast<f64>(p.y);
    const f64 cx = static_cast<f64>(c.x) - static_cast<f64>(p.x);
    const f64 cy = static_cast<f64>(c.y) - static_cast<f64>(p.y);
    const f64 det = (ax * ax + ay * ay) * (bx * cy - cx * by) -
                    (bx * bx + by * by) * (ax * cy - cx * ay) +
                    (cx * cx + cy * cy) * (ax * by - bx * ay);
    const f64 orient = (static_cast<f64>(b.x) - static_cast<f64>(a.x)) *
                           (static_cast<f64>(c.y) - static_cast<f64>(a.y)) -
                       (static_cast<f64>(b.y) - static_cast<f64>(a.y)) *
                           (static_cast<f64>(c.x) - static_cast<f64>(a.x));
    return orient > 0.0 ? det > 1e-12 : det < -1e-12;
}

[[nodiscard]] bool barycentric(Vec2 p, Vec2 a, Vec2 b, Vec2 c, f32& u, f32& v, f32& w) noexcept {
    const Vec2 v0 = b - a;
    const Vec2 v1 = c - a;
    const Vec2 v2 = p - a;
    const f32 denom = cross2(v0, v1);
    if (std::abs(denom) < 1e-8f) return false;
    const f32 inv = 1.0f / denom;
    v = cross2(v2, v1) * inv;
    w = cross2(v0, v2) * inv;
    u = 1.0f - v - w;
    return true;
}

[[nodiscard]] f32 project_segment(Vec2 p, Vec2 a, Vec2 b, f32& out_t) noexcept {
    const Vec2 ab = b - a;
    const f32 l2 = glm::dot(ab, ab);
    out_t = l2 > 1e-10f ? std::clamp(glm::dot(p - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
    const Vec2 d = p - (a + ab * out_t);
    return glm::dot(d, d);
}

} // namespace

Result<BlendSpace1D> BlendSpace1D::create(std::span<const Entry> entries, bool sync_phase) {
    if (entries.empty()) {
        return make_error(ErrorCode::InvalidArgument, "BlendSpace1D requires at least one sample.");
    }
    BlendSpace1D bs;
    bs.sync_phase_ = sync_phase;
    bs.entries_.assign(entries.begin(), entries.end());
    for (const Entry& e : bs.entries_) {
        if (!std::isfinite(e.coord) || !std::isfinite(e.rate_scale) || !(e.duration_sec > 0.0f)) {
            return make_error(ErrorCode::InvalidArgument, "BlendSpace1D sample has invalid values.");
        }
    }
    std::stable_sort(bs.entries_.begin(), bs.entries_.end(),
                     [](const Entry& a, const Entry& b) { return a.coord < b.coord; });
    return bs;
}

BlendSpaceEval BlendSpace1D::evaluate(f32 param) const noexcept {
    BlendSpaceEval ev{};
    if (entries_.empty()) return ev;
    if (!std::isfinite(param)) param = entries_.front().coord;
    if (entries_.size() == 1u || param <= entries_.front().coord) {
        ev.count = 1;
        ev.weights[0] = {entries_.front().clip_index, 1.0f, entries_.front().rate_scale};
        ev.effective_duration_sec = entries_.front().duration_sec;
        return ev;
    }
    if (param >= entries_.back().coord) {
        ev.count = 1;
        ev.weights[0] = {entries_.back().clip_index, 1.0f, entries_.back().rate_scale};
        ev.effective_duration_sec = entries_.back().duration_sec;
        return ev;
    }
    usize hi = 1;
    while (hi + 1u < entries_.size() && entries_[hi].coord < param) ++hi;
    const Entry& a = entries_[hi - 1u];
    const Entry& b = entries_[hi];
    const f32 span = b.coord - a.coord;
    const f32 t = span > 1e-6f ? std::clamp((param - a.coord) / span, 0.0f, 1.0f) : 0.0f;
    if (t <= 1e-6f) {
        ev.count = 1;
        ev.weights[0] = {a.clip_index, 1.0f, a.rate_scale};
        ev.effective_duration_sec = a.duration_sec;
    } else if (t >= 1.0f - 1e-6f) {
        ev.count = 1;
        ev.weights[0] = {b.clip_index, 1.0f, b.rate_scale};
        ev.effective_duration_sec = b.duration_sec;
    } else {
        ev.count = 2;
        ev.weights[0] = {a.clip_index, 1.0f - t, a.rate_scale};
        ev.weights[1] = {b.clip_index, t, b.rate_scale};
        const f32 durs[2] = {a.duration_sec, b.duration_sec};
        ev.effective_duration_sec = blended_duration(ev, durs);
    }
    return ev;
}

Result<BlendSpace2D> BlendSpace2D::create(std::span<const Entry> entries, bool sync_phase) {
    if (entries.empty()) {
        return make_error(ErrorCode::InvalidArgument, "BlendSpace2D requires at least one sample.");
    }
    BlendSpace2D bs;
    bs.sync_phase_ = sync_phase;
    bs.entries_.assign(entries.begin(), entries.end());
    for (const Entry& e : bs.entries_) {
        if (!std::isfinite(e.coord.x) || !std::isfinite(e.coord.y) || !std::isfinite(e.rate_scale) ||
            !(e.duration_sec > 0.0f)) {
            return make_error(ErrorCode::InvalidArgument, "BlendSpace2D sample has invalid values.");
        }
    }
    const u32 n = static_cast<u32>(bs.entries_.size());
    if (n < 3u) {
        if (n == 2u) bs.hull_edges_.push_back({0u, 1u});
        return bs;
    }

    // Bowyer-Watson Delaunay triangulation with a bounding super-triangle.
    Vec2 lo = bs.entries_[0].coord;
    Vec2 hi = lo;
    for (const Entry& e : bs.entries_) {
        lo = glm::min(lo, e.coord);
        hi = glm::max(hi, e.coord);
    }
    const Vec2 extent = hi - lo;
    const f32 dmax = (std::max)((std::max)(extent.x, extent.y), 1.0f);
    const Vec2 mid = 0.5f * (lo + hi);

    std::vector<Vec2> pts;
    pts.reserve(n + 3u);
    for (const Entry& e : bs.entries_) pts.push_back(e.coord);
    const u32 s0 = n;
    const u32 s1 = n + 1u;
    const u32 s2 = n + 2u;
    pts.push_back(Vec2(mid.x - 20.0f * dmax, mid.y - 10.0f * dmax));
    pts.push_back(Vec2(mid.x, mid.y + 20.0f * dmax));
    pts.push_back(Vec2(mid.x + 20.0f * dmax, mid.y - 10.0f * dmax));

    std::vector<BlendTriangle2D> tris;
    tris.push_back({s0, s1, s2});

    for (u32 pi = 0; pi < n; ++pi) {
        const Vec2 p = pts[pi];
        std::vector<BlendTriangle2D> bad;
        std::vector<BlendTriangle2D> keep;
        for (const BlendTriangle2D& t : tris) {
            if (point_in_circumcircle(p, pts[t.i0], pts[t.i1], pts[t.i2])) {
                bad.push_back(t);
            } else {
                keep.push_back(t);
            }
        }
        std::map<std::pair<u32, u32>, u32> edge_count;
        const auto add_edge = [&](u32 a, u32 b) {
            const auto key = a < b ? std::pair{a, b} : std::pair{b, a};
            ++edge_count[key];
        };
        for (const BlendTriangle2D& t : bad) {
            add_edge(t.i0, t.i1);
            add_edge(t.i1, t.i2);
            add_edge(t.i2, t.i0);
        }
        for (const auto& [edge, count] : edge_count) {
            if (count != 1u) continue;
            u32 a = edge.first;
            u32 b = edge.second;
            // Enforce positive (CCW) winding.
            if (cross2(pts[b] - pts[a], p - pts[a]) < 0.0f) std::swap(a, b);
            keep.push_back({a, b, pi});
        }
        tris = std::move(keep);
    }

    // Remove super-triangle vertices and degenerate zero-area triangles.
    std::map<std::pair<u32, u32>, u32> final_edges;
    for (const BlendTriangle2D& t : tris) {
        if (t.i0 >= n || t.i1 >= n || t.i2 >= n) continue;
        const f32 area2 = std::abs(cross2(pts[t.i1] - pts[t.i0], pts[t.i2] - pts[t.i0]));
        if (area2 < 1e-6f) continue;
        bs.triangles_.push_back(t);
        const auto reg = [&](u32 a, u32 b) {
            const auto key = a < b ? std::pair{a, b} : std::pair{b, a};
            ++final_edges[key];
        };
        reg(t.i0, t.i1);
        reg(t.i1, t.i2);
        reg(t.i2, t.i0);
    }
    for (const auto& [edge, count] : final_edges) {
        if (count == 1u) bs.hull_edges_.push_back({edge.first, edge.second});
    }
    // Collinear point set fallback: connect consecutive points along the principal axis.
    if (bs.triangles_.empty()) {
        std::vector<u32> order(n);
        for (u32 i = 0; i < n; ++i) order[i] = i;
        const Vec2 dir = glm::length(extent) > 1e-6f ? glm::normalize(extent) : Vec2(1.0f, 0.0f);
        std::sort(order.begin(), order.end(), [&](u32 a, u32 b) {
            return glm::dot(bs.entries_[a].coord, dir) < glm::dot(bs.entries_[b].coord, dir);
        });
        for (u32 i = 0; i + 1u < n; ++i) bs.hull_edges_.push_back({order[i], order[i + 1u]});
    }
    return bs;
}

BlendSpaceEval BlendSpace2D::evaluate(Vec2 param) const noexcept {
    BlendSpaceEval ev{};
    if (entries_.empty()) return ev;
    if (!std::isfinite(param.x) || !std::isfinite(param.y)) param = entries_.front().coord;
    if (entries_.size() == 1u) {
        ev.count = 1;
        ev.weights[0] = {entries_[0].clip_index, 1.0f, entries_[0].rate_scale};
        ev.effective_duration_sec = entries_[0].duration_sec;
        return ev;
    }

    // 1. Check all Delaunay triangles for exact barycentric containment.
    constexpr f32 kEps = -1e-4f;
    for (const BlendTriangle2D& tri : triangles_) {
        f32 u = 0.0f, v = 0.0f, w = 0.0f;
        if (!barycentric(param, entries_[tri.i0].coord, entries_[tri.i1].coord, entries_[tri.i2].coord, u, v, w)) {
            continue;
        }
        if (u >= kEps && v >= kEps && w >= kEps) {
            const u32 idx[3] = {tri.i0, tri.i1, tri.i2};
            const f32 raw[3] = {(std::max)(u, 0.0f), (std::max)(v, 0.0f), (std::max)(w, 0.0f)};
            const f32 sum = raw[0] + raw[1] + raw[2];
            const f32 inv = sum > 1e-6f ? 1.0f / sum : 1.0f;
            f32 durs[3]{};
            for (u32 k = 0; k < 3u; ++k) {
                const f32 wk = raw[k] * inv;
                if (wk <= 1e-5f) continue;
                const Entry& e = entries_[idx[k]];
                durs[ev.count] = e.duration_sec;
                ev.weights[ev.count++] = {e.clip_index, wk, e.rate_scale};
            }
            if (ev.count == 0u) {
                ev.count = 1u;
                ev.weights[0] = {entries_[tri.i0].clip_index, 1.0f, entries_[tri.i0].rate_scale};
                ev.effective_duration_sec = entries_[tri.i0].duration_sec;
            } else {
                // Re-normalize after dropping tiny weights.
                f32 renorm = 0.0f;
                for (u32 k = 0; k < ev.count; ++k) renorm += ev.weights[k].weight;
                for (u32 k = 0; k < ev.count; ++k) ev.weights[k].weight /= renorm;
                ev.effective_duration_sec = blended_duration(ev, {durs, ev.count});
            }
            return ev;
        }
    }

    // 2. Outside the convex hull (or collinear): project onto the closest boundary edge.
    f32 best_d2 = std::numeric_limits<f32>::max();
    u32 best_a = 0, best_b = 0;
    f32 best_t = 0.0f;
    for (const auto& edge : hull_edges_) {
        f32 t = 0.0f;
        const f32 d2 = project_segment(param, entries_[edge[0]].coord, entries_[edge[1]].coord, t);
        if (d2 < best_d2) {
            best_d2 = d2;
            best_a = edge[0];
            best_b = edge[1];
            best_t = t;
        }
    }
    const Entry& ea = entries_[best_a];
    const Entry& eb = entries_[best_b];
    if (best_t <= 1e-5f || best_a == best_b) {
        ev.count = 1;
        ev.weights[0] = {ea.clip_index, 1.0f, ea.rate_scale};
        ev.effective_duration_sec = ea.duration_sec;
    } else if (best_t >= 1.0f - 1e-5f) {
        ev.count = 1;
        ev.weights[0] = {eb.clip_index, 1.0f, eb.rate_scale};
        ev.effective_duration_sec = eb.duration_sec;
    } else {
        ev.count = 2;
        ev.weights[0] = {ea.clip_index, 1.0f - best_t, ea.rate_scale};
        ev.weights[1] = {eb.clip_index, best_t, eb.rate_scale};
        const f32 durs[2] = {ea.duration_sec, eb.duration_sec};
        ev.effective_duration_sec = blended_duration(ev, durs);
    }
    return ev;
}

} // namespace yr::anim
