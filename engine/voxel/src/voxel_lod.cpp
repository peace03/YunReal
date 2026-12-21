// Item 213: distance-based chunk octree with 2:1 balancing and transition masks.
#include "yunreal/voxel/voxel_lod.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace yr::voxel {

namespace {

using KeySet = std::unordered_set<ChunkKey, ChunkKeyHash>;

/// floor(v / 2) for negative chunk coordinates too.
[[nodiscard]] constexpr i32 half_floor(i32 v) noexcept { return v >= 0 ? v / 2 : -((-v + 1) / 2); }

[[nodiscard]] ChunkKey parent_of(const ChunkKey& k) noexcept {
    return {half_floor(k.x), half_floor(k.y), half_floor(k.z), k.lod + 1u};
}

/// Leaf LOD covering chunk cell `k` (at k.lod) or a coarser one; -1 = none at k.lod or coarser.
[[nodiscard]] i32 covering_lod(const KeySet& leaves, ChunkKey k, u32 max_lod) {
    for (;;) {
        if (leaves.contains(k)) return static_cast<i32>(k.lod);
        if (k.lod >= max_lod) return -1;
        k = parent_of(k);
    }
}

constexpr std::array<std::array<i32, 3>, 6> kFaceDirs{{{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}}};

[[nodiscard]] f32 box_distance(const std::array<f32, 3>& p, const std::array<f32, 3>& lo, f32 size) {
    f32 d2 = 0.0f;
    for (int a = 0; a < 3; ++a) {
        const f32 d = std::max({lo[a] - p[a], 0.0f, p[a] - (lo[a] + size)});
        d2 += d * d;
    }
    return std::sqrt(d2);
}

} // namespace

std::vector<u8> transition_masks(const std::vector<ChunkKey>& leaves) {
    KeySet set(leaves.begin(), leaves.end());
    u32 max_lod = 0;
    for (const auto& k : leaves) max_lod = std::max(max_lod, k.lod);
    std::vector<u8> masks(leaves.size(), 0);
    for (usize i = 0; i < leaves.size(); ++i) {
        const ChunkKey& k = leaves[i];
        for (usize f = 0; f < kFaceDirs.size(); ++f) {
            const ChunkKey n{k.x + kFaceDirs[f][0], k.y + kFaceDirs[f][1], k.z + kFaceDirs[f][2], k.lod};
            if (covering_lod(set, n, max_lod) == static_cast<i32>(k.lod) + 1) masks[i] |= static_cast<u8>(1u << f);
        }
    }
    return masks;
}

LeafSet select_leaves(const LodSettings& s, const std::array<f32, 3>& camera) {
    LeafSet out;
    const u32 lods = std::clamp(s.lod_count, 1u, kMaxLods);
    const u32 top = lods - 1u;
    const f32 root_size = chunk_size_m(top, s.voxel_size_m);
    const auto cell = [&](f32 v) { return static_cast<i32>(std::floor(v / root_size)); };
    const i32 x0 = cell(camera[0] - s.view_distance_m), x1 = cell(camera[0] + s.view_distance_m);
    const i32 z0 = cell(camera[2] - s.view_distance_m), z1 = cell(camera[2] + s.view_distance_m);
    const i32 y0 = cell(s.min_y_m), y1 = cell(std::max(s.max_y_m - 1e-3f, s.min_y_m));
    out.region = {static_cast<f32>(x0) * root_size, static_cast<f32>(y0) * root_size, static_cast<f32>(z0) * root_size,
                  static_cast<f32>(x1 + 1) * root_size, static_cast<f32>(y1 + 1) * root_size,
                  static_cast<f32>(z1 + 1) * root_size};
    KeySet leaves;
    std::vector<ChunkKey> stack;
    for (i32 z = z0; z <= z1; ++z)
        for (i32 y = y0; y <= y1; ++y)
            for (i32 x = x0; x <= x1; ++x) stack.push_back({x, y, z, top});
    while (!stack.empty()) {
        const ChunkKey k = stack.back();
        stack.pop_back();
        const f32 size = chunk_size_m(k.lod, s.voxel_size_m);
        const std::array<f32, 3> lo{static_cast<f32>(k.x) * size, static_cast<f32>(k.y) * size, static_cast<f32>(k.z) * size};
        if (k.lod > 0u && box_distance(camera, lo, size) < s.split_factor * size) {
            for (i32 c = 0; c < 8; ++c) {
                stack.push_back({k.x * 2 + (c & 1), k.y * 2 + ((c >> 1) & 1), k.z * 2 + ((c >> 2) & 1), k.lod - 1u});
            }
        } else {
            leaves.insert(k);
        }
    }
    // 2:1 balance: split leaves two or more LODs coarser than a face neighbor until none remain.
    for (bool changed = true; changed;) {
        changed = false;
        std::vector<ChunkKey> split;
        for (const ChunkKey& k : leaves) {
            for (const auto& d : kFaceDirs) {
                ChunkKey n{k.x + d[0], k.y + d[1], k.z + d[2], k.lod};
                const i32 lod = covering_lod(leaves, n, top);
                if (lod >= static_cast<i32>(k.lod) + 2) {
                    while (n.lod < static_cast<u32>(lod)) n = parent_of(n);
                    split.push_back(n);
                }
            }
        }
        for (const ChunkKey& k : split) {
            if (!leaves.erase(k)) continue;
            ++out.balance_splits;
            changed = true;
            for (i32 c = 0; c < 8; ++c) {
                leaves.insert({k.x * 2 + (c & 1), k.y * 2 + ((c >> 1) & 1), k.z * 2 + ((c >> 2) & 1), k.lod - 1u});
            }
        }
    }
    out.leaves.assign(leaves.begin(), leaves.end());
    // Deterministic order: coarse first, then by position.
    std::ranges::sort(out.leaves, [](const ChunkKey& a, const ChunkKey& b) {
        if (a.lod != b.lod) return a.lod > b.lod;
        if (a.z != b.z) return a.z < b.z;
        if (a.y != b.y) return a.y < b.y;
        return a.x < b.x;
    });
    out.masks = transition_masks(out.leaves);
    return out;
}

} // namespace yr::voxel
