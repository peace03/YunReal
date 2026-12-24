#include "yunreal/render/soft_ray_scene.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>

namespace yr::render {

namespace {

constexpr u32 kBins = 12;

struct Box {
    std::array<f32, 3> lo{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max()};
    std::array<f32, 3> hi{std::numeric_limits<f32>::lowest(), std::numeric_limits<f32>::lowest(),
                          std::numeric_limits<f32>::lowest()};
    void grow(const std::array<f32, 6>& b) noexcept {
        for (usize a = 0; a < 3; ++a) {
            lo[a] = (std::min)(lo[a], b[a]);
            hi[a] = (std::max)(hi[a], b[a + 3]);
        }
    }
    void grow(const Box& b) noexcept {
        for (usize a = 0; a < 3; ++a) {
            lo[a] = (std::min)(lo[a], b.lo[a]);
            hi[a] = (std::max)(hi[a], b.hi[a]);
        }
    }
    [[nodiscard]] f32 half_area() const noexcept {
        const f32 x = (std::max)(hi[0] - lo[0], 0.0f);
        const f32 y = (std::max)(hi[1] - lo[1], 0.0f);
        const f32 z = (std::max)(hi[2] - lo[2], 0.0f);
        return x * y + y * z + z * x;
    }
};

struct Builder {
    std::span<const std::array<f32, 6>> boxes;
    std::vector<u32>& order;
    std::vector<SoftBvhNode>& nodes;
    u32 max_leaf;

    [[nodiscard]] f32 center(u32 item, usize axis) const noexcept {
        return 0.5f * (boxes[item][axis] + boxes[item][axis + 3]);
    }

    void build(u32 node, u32 first, u32 count, u32 depth) {
        Box bounds;
        Box centers;
        for (u32 i = first; i < first + count; ++i) {
            const auto& b = boxes[order[i]];
            bounds.grow(b);
            const std::array<f32, 3> c{center(order[i], 0), center(order[i], 1), center(order[i], 2)};
            centers.grow(std::array<f32, 6>{c[0], c[1], c[2], c[0], c[1], c[2]});
        }
        nodes[node].lo = bounds.lo;
        nodes[node].hi = bounds.hi;
        nodes[node].first = first;
        nodes[node].count = count;
        if (count <= 1) return;

        // Levels a halving split still needs; at the limit SAH gives way to the median, so the
        // depth bound always holds.
        const u32 levels_needed = static_cast<u32>(std::bit_width(count));
        const bool force_median = depth + levels_needed + 1u >= kSoftBvhMaxDepth;
        usize axis = 0;
        f32 split = 0.0f;
        f32 best = std::numeric_limits<f32>::max();
        if (!force_median) {
            for (usize a = 0; a < 3; ++a) {
                const f32 extent = centers.hi[a] - centers.lo[a];
                if (!(extent > 1e-9f)) continue;
                std::array<Box, kBins> bin_box{};
                std::array<u32, kBins> bin_count{};
                const f32 scale = static_cast<f32>(kBins) / extent;
                for (u32 i = first; i < first + count; ++i) {
                    const u32 b = (std::min)(static_cast<u32>((center(order[i], a) - centers.lo[a]) * scale), kBins - 1u);
                    bin_box[b].grow(boxes[order[i]]);
                    ++bin_count[b];
                }
                std::array<f32, kBins> right_cost{};
                Box acc;
                u32 n = 0;
                for (u32 b = kBins - 1; b > 0; --b) {
                    acc.grow(bin_box[b]);
                    n += bin_count[b];
                    right_cost[b] = n > 0 ? acc.half_area() * static_cast<f32>(n) : 0.0f;
                }
                acc = Box{};
                n = 0;
                for (u32 b = 0; b + 1 < kBins; ++b) {
                    acc.grow(bin_box[b]);
                    n += bin_count[b];
                    if (n == 0 || n == count) continue;
                    const f32 cost = acc.half_area() * static_cast<f32>(n) + right_cost[b + 1];
                    if (cost < best) {
                        best = cost;
                        axis = a;
                        split = static_cast<f32>(b + 1);
                    }
                }
            }
            // A box test costs about as much as a triangle test: stop when splitting does not pay.
            const f32 leaf_cost = bounds.half_area() * static_cast<f32>(count);
            if (count <= max_leaf && best + bounds.half_area() >= leaf_cost) return;
        } else if (count <= max_leaf) {
            return;
        }

        u32 mid = first + count / 2;
        if (best < std::numeric_limits<f32>::max()) {
            const f32 scale = static_cast<f32>(kBins) / (centers.hi[axis] - centers.lo[axis]);
            const auto it = std::partition(order.begin() + first, order.begin() + first + count, [&](u32 item) {
                const u32 b = (std::min)(static_cast<u32>((center(item, axis) - centers.lo[axis]) * scale), kBins - 1u);
                return b < static_cast<u32>(split);
            });
            mid = static_cast<u32>(it - order.begin());
        } else {
            for (usize a = 1; a < 3; ++a) {
                if (centers.hi[a] - centers.lo[a] > centers.hi[axis] - centers.lo[axis]) axis = a;
            }
            std::nth_element(order.begin() + first, order.begin() + mid, order.begin() + first + count, [&](u32 l, u32 r) {
                const f32 cl = center(l, axis);
                const f32 cr = center(r, axis);
                return cl < cr || (cl == cr && l < r);
            });
        }
        const u32 left = static_cast<u32>(nodes.size());
        nodes.resize(nodes.size() + 2);
        nodes[node].first = left;
        nodes[node].count = 0;
        build(left, first, mid - first, depth + 1);
        build(left + 1, mid, first + count - mid, depth + 1);
    }
};

std::vector<SoftBvhNode> build_boxes(std::span<const std::array<f32, 6>> boxes, std::vector<u32>& order, u32 max_leaf) {
    std::vector<SoftBvhNode> nodes;
    order.resize(boxes.size());
    std::iota(order.begin(), order.end(), 0u);
    if (boxes.empty()) return nodes;
    nodes.reserve(boxes.size());
    nodes.resize(1);
    Builder{.boxes = boxes, .order = order, .nodes = nodes, .max_leaf = max_leaf}.build(
        0, 0, static_cast<u32>(boxes.size()), 1);
    return nodes;
}

} // namespace

u32 SoftBvh::max_depth() const {
    if (nodes.empty()) return 0;
    u32 deepest = 0;
    std::vector<std::pair<u32, u32>> stack{{0u, 1u}};
    while (!stack.empty()) {
        const auto [n, d] = stack.back();
        stack.pop_back();
        deepest = (std::max)(deepest, d);
        if (nodes[n].count == 0) {
            stack.emplace_back(nodes[n].first, d + 1);
            stack.emplace_back(nodes[n].first + 1, d + 1);
        }
    }
    return deepest;
}

std::vector<SoftBvhNode> build_soft_bvh_boxes(std::span<const std::array<f32, 6>> boxes, std::vector<u32>& order) {
    return build_boxes(boxes, order, 1);
}

SoftBvh build_soft_bvh(const asset::MeshAsset& mesh, std::span<const u32> indices) {
    std::vector<SoftBvhTriangle> tris;
    std::vector<std::array<f32, 6>> boxes;
    tris.reserve(indices.size() / 3);
    boxes.reserve(indices.size() / 3);
    for (usize i = 0; i + 2 < indices.size(); i += 3) {
        if ((std::max)({indices[i], indices[i + 1], indices[i + 2]}) >= mesh.vertices.size()) continue;
        const auto& a = mesh.vertices[indices[i]].position;
        const auto& b = mesh.vertices[indices[i + 1]].position;
        const auto& c = mesh.vertices[indices[i + 2]].position;
        if (!std::isfinite(a[0] + a[1] + a[2] + b[0] + b[1] + b[2] + c[0] + c[1] + c[2])) continue;
        std::array<f32, 6> box{};
        SoftBvhTriangle t{};
        for (usize k = 0; k < 3; ++k) {
            box[k] = (std::min)({a[k], b[k], c[k]});
            box[k + 3] = (std::max)({a[k], b[k], c[k]});
            t.v0[k] = a[k];
            t.e1[k] = b[k] - a[k];
            t.e2[k] = c[k] - a[k];
        }
        tris.push_back(t);
        boxes.push_back(box);
    }
    SoftBvh out;
    std::vector<u32> order;
    out.nodes = build_boxes(boxes, order, 4);
    out.triangles.reserve(tris.size());
    for (const u32 i : order) out.triangles.push_back(tris[i]);
    return out;
}

} // namespace yr::render
