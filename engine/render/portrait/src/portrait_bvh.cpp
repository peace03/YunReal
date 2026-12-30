// Two-wide SAH tree of the "Nobody" renderer (EddizEge/nobody, MIT), 16 bins, leaves of at most 4 triangles.
#include "portrait_mesh.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace yr::render::portrait {
namespace {

constexpr u32 kBins = 16;
constexpr u32 kLeaf = 4;

template <typename T>
struct Box {
    std::array<T, 3> lo{T(1e9), T(1e9), T(1e9)};
    std::array<T, 3> hi{T(-1e9), T(-1e9), T(-1e9)};

    template <typename U>
    void add(const Box<U>& o) {
        for (usize k = 0; k < 3; ++k) {
            lo[k] = std::min<T>(lo[k], o.lo[k]);
            hi[k] = std::max<T>(hi[k], o.hi[k]);
        }
    }
    [[nodiscard]] f64 half_area() const {
        const f64 x = hi[0] - lo[0], y = hi[1] - lo[1], z = hi[2] - lo[2];
        return x < 0.0 ? 0.0 : x * y + y * z + z * x;
    }
};

struct Splitter {
    std::vector<Box<f32>> boxes;
    std::vector<u32> order;

    [[nodiscard]] f64 centre2(u32 t, usize k) const { return f64{boxes[t].lo[k]} + boxes[t].hi[k]; }

    /// Partitions order[a, b); returns the start of the second half.
    u32 split(u32 a, u32 b) {
        const u32 middle = (a + b) / 2;
        if (b - a <= kLeaf) return middle;
        std::array<f64, 3> lo{1e9, 1e9, 1e9}, hi{-1e9, -1e9, -1e9};
        for (u32 i = a; i < b; ++i) {
            for (usize k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], centre2(order[i], k));
                hi[k] = std::max(hi[k], centre2(order[i], k));
            }
        }
        f64 best = std::numeric_limits<f64>::infinity();
        usize axis = 3;
        i32 cut = 0;
        for (usize k = 0; k < 3; ++k) {
            const f64 q = kBins * 0.9999 / (hi[k] - lo[k]);
            if (!std::isfinite(q)) continue;
            std::array<Box<f64>, kBins> bins{};
            std::array<u32, kBins> count{};
            for (u32 i = a; i < b; ++i) {
                const auto c = static_cast<usize>((centre2(order[i], k) - lo[k]) * q);
                ++count[c];
                bins[c].add(boxes[order[i]]);
            }
            std::array<f64, kBins> right{};
            Box<f64> g;
            u32 c = 0;
            for (usize i = kBins - 1; i > 0; --i) {
                g.add(bins[i]);
                c += count[i];
                right[i] = g.half_area() * c;
            }
            g = {};
            c = 0;
            for (usize i = 0; i + 1 < kBins; ++i) {
                g.add(bins[i]);
                c += count[i];
                const f64 cost = g.half_area() * c + right[i + 1];
                if (c != 0 && c < b - a && cost < best) {
                    best = cost;
                    axis = k;
                    cut = static_cast<i32>(i);
                }
            }
        }
        if (axis == 3) return middle;
        const f64 q = kBins * 0.9999 / (hi[axis] - lo[axis]);
        u32 r = a;
        for (u32 i = a; i < b; ++i) {
            if (static_cast<i32>((centre2(order[i], axis) - lo[axis]) * q) <= cut) std::swap(order[i], order[r++]);
        }
        return r > a && r < b ? r : middle;
    }
};

} // namespace

PortraitBvh build_portrait_bvh(const std::vector<f32>& positions, const std::vector<u32>& triangles) {
    const u32 count = static_cast<u32>(triangles.size() / 3);
    Splitter s;
    s.boxes.resize(count);
    s.order.resize(count);
    for (u32 t = 0; t < count; ++t) {
        s.order[t] = t;
        for (usize j = 0; j < 3; ++j) {
            const f32* p = &positions[usize{triangles[t * 3 + j]} * 3];
            s.boxes[t].add(Box<f32>{{p[0], p[1], p[2]}, {p[0], p[1], p[2]}});
        }
    }
    PortraitBvh out;
    out.levels.push_back(0);
    u32 next_node = 1;
    u32 nodes = 0;
    std::vector<std::array<u32, 2>> level{{0u, count}};
    while (!level.empty()) {
        std::vector<std::array<u32, 2>> children;
        for (const auto& [a, b] : level) {
            const u32 middle = s.split(a, b);
            for (const auto& [p, q] : {std::array{a, middle}, std::array{middle, b}}) {
                Box<f64> box;
                for (u32 i = p; i < q; ++i) box.add(s.boxes[s.order[i]]);
                const bool leaf = q - p <= kLeaf;
                for (usize k = 0; k < 3; ++k) out.nodes.push_back(static_cast<f32>(box.lo[k] - 1e-6));
                out.nodes.push_back(std::bit_cast<f32>(leaf ? p : next_node));
                for (usize k = 0; k < 3; ++k) out.nodes.push_back(static_cast<f32>(box.hi[k] + 1e-6));
                out.nodes.push_back(std::bit_cast<f32>(leaf ? q - p : 0u));
                if (!leaf) {
                    ++next_node;
                    children.push_back({p, q});
                }
            }
            ++nodes;
        }
        level = std::move(children);
        out.levels.push_back(nodes);
    }
    out.triangles.reserve(usize{count} * 12);
    for (const u32 t : s.order) {
        for (usize j = 0; j < 3; ++j) {
            const u32 v = triangles[t * 3 + j];
            out.triangles.insert(out.triangles.end(), {positions[v * 3], positions[v * 3 + 1], positions[v * 3 + 2], std::bit_cast<f32>(v)});
        }
    }
    return out;
}

} // namespace yr::render::portrait
