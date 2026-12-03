#include "yunreal/render/terrain_clipmap.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace yr::render::terrain {

f32 level_origin(f32 camera_local, f32 cell) noexcept {
    const f32 snap = 2.0f * cell;
    return std::floor(camera_local / snap) * snap - 0.5f * static_cast<f32>(kLevelCells) * cell;
}

namespace {

struct Chunk {
    u32 offset = 0; // cells from the level origin
    u32 size = 0;
};

/// Splits one axis of a ring level: [0, d) | hole [d, d + 64) | [d + 64, 128), the hole as two
/// 32-cell chunks so the 4 x 4 grid minus its 2 x 2 center is the ring.
[[nodiscard]] std::array<Chunk, 4> ring_chunks(u32 hole_offset) noexcept {
    const u32 half = kLevelCells / 2u;
    return {Chunk{0u, hole_offset}, Chunk{hole_offset, half / 2u}, Chunk{hole_offset + half / 2u, half / 2u},
            Chunk{hole_offset + half, kLevelCells - hole_offset - half}};
}

} // namespace

std::vector<ClipmapPatch> build_clipmap_patches(Vec2 camera_local, f32 base_cell, u32 levels) {
    std::vector<ClipmapPatch> out;
    if (levels == 0 || !(base_cell > 0.0f) || !std::isfinite(camera_local.x) || !std::isfinite(camera_local.y)) {
        return out;
    }
    levels = std::min(levels, kMaxLevels);
    out.reserve(16u + 12u * (levels - 1u));
    const u32 quarter = kLevelCells / 4u;
    f32 cell = base_cell;
    Vec2 finer_origin(level_origin(camera_local.x, cell), level_origin(camera_local.y, cell));
    for (u32 j = 0; j < 4; ++j) {
        for (u32 i = 0; i < 4; ++i) {
            out.push_back({finer_origin.x + static_cast<f32>(i * quarter) * cell,
                           finer_origin.y + static_cast<f32>(j * quarter) * cell, cell, 0u, quarter, quarter});
        }
    }
    for (u32 level = 1; level < levels; ++level) {
        cell *= 2.0f;
        const Vec2 origin(level_origin(camera_local.x, cell), level_origin(camera_local.y, cell));
        // The finer square starts 32 or 33 cells in (exact: both origins are multiples of cell).
        const auto hx = static_cast<u32>(std::lround((finer_origin.x - origin.x) / cell));
        const auto hz = static_cast<u32>(std::lround((finer_origin.y - origin.y) / cell));
        const auto cx = ring_chunks(hx);
        const auto cz = ring_chunks(hz);
        for (u32 j = 0; j < 4; ++j) {
            for (u32 i = 0; i < 4; ++i) {
                if ((i == 1 || i == 2) && (j == 1 || j == 2)) {
                    continue; // covered by the finer level
                }
                out.push_back({origin.x + static_cast<f32>(cx[i].offset) * cell,
                               origin.y + static_cast<f32>(cz[j].offset) * cell, cell, level, cx[i].size, cz[j].size});
            }
        }
        finer_origin = origin;
    }
    return out;
}

Vec2 morph_vertex(const ClipmapPatch& patch, u32 i, u32 j, Vec2 camera_local) noexcept {
    // Integer grid index (mirrors terrain_common.slang): exact parity for non power-of-two cells.
    const Vec2 g = glm::round(Vec2(patch.origin_x, patch.origin_z) / patch.cell) +
                   Vec2(static_cast<f32>(std::min(i, patch.quads_x)), static_cast<f32>(std::min(j, patch.quads_z)));
    const Vec2 p = g * patch.cell;
    const f32 dist = std::max(std::abs(p.x - camera_local.x), std::abs(p.y - camera_local.y));
    const f32 alpha = std::clamp((dist - kMorphStartCells * patch.cell) /
                                     ((kMorphEndCells - kMorphStartCells) * patch.cell),
                                 0.0f, 1.0f);
    const Vec2 odd = g - 2.0f * glm::floor(g * 0.5f);
    return (g - odd * alpha) * patch.cell;
}

std::vector<ClipmapPatch> cull_and_sort_patches(std::span<const ClipmapPatch> patches, const Mat4& view_proj,
                                                const ClipmapBounds& bounds, Vec2 camera_local) {
    std::vector<std::pair<f32, ClipmapPatch>> kept;
    kept.reserve(patches.size());
    for (const ClipmapPatch& p : patches) {
        // Morphing slides vertices up to one cell toward -x/-z; clamping keeps them on the terrain.
        const f32 x0 = std::max(p.origin_x - p.cell, 0.0f);
        const f32 z0 = std::max(p.origin_z - p.cell, 0.0f);
        const f32 x1 = std::min(p.origin_x + static_cast<f32>(p.quads_x) * p.cell, bounds.extent.x);
        const f32 z1 = std::min(p.origin_z + static_cast<f32>(p.quads_z) * p.cell, bounds.extent.y);
        if (x0 > x1 || z0 > z1) {
            continue;
        }
        bool outside[5] = {true, true, true, true, true};
        for (int c = 0; c < 8; ++c) {
            const Vec4 world(bounds.origin.x + ((c & 1) ? x1 : x0),
                             bounds.origin.y + ((c & 2) ? bounds.max_height : bounds.min_height),
                             bounds.origin.z + ((c & 4) ? z1 : z0), 1.0f);
            const Vec4 clip = view_proj * world;
            outside[0] = outside[0] && clip.x < -clip.w;
            outside[1] = outside[1] && clip.x > clip.w;
            outside[2] = outside[2] && clip.y < -clip.w;
            outside[3] = outside[3] && clip.y > clip.w;
            outside[4] = outside[4] && clip.w <= 0.0f;
        }
        if (outside[0] || outside[1] || outside[2] || outside[3] || outside[4]) {
            continue;
        }
        const Vec2 center(0.5f * (x0 + x1), 0.5f * (z0 + z1));
        const Vec2 d = center - camera_local;
        kept.emplace_back(glm::dot(d, d), p);
    }
    std::stable_sort(kept.begin(), kept.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<ClipmapPatch> out;
    out.reserve(kept.size());
    for (const auto& k : kept) {
        out.push_back(k.second);
    }
    return out;
}

f32 sample_heightfield(std::span<const f32> heights, u32 width, u32 depth, f32 spacing, f32 x, f32 z) noexcept {
    if (width < 2 || depth < 2 || heights.size() < static_cast<usize>(width) * depth || !(spacing > 0.0f)) {
        return 0.0f;
    }
    const f32 u = std::clamp(x / spacing, 0.0f, static_cast<f32>(width - 1));
    const f32 v = std::clamp(z / spacing, 0.0f, static_cast<f32>(depth - 1));
    const u32 i = std::min(static_cast<u32>(u), width - 2);
    const u32 j = std::min(static_cast<u32>(v), depth - 2);
    const f32 fx = u - static_cast<f32>(i);
    const f32 fz = v - static_cast<f32>(j);
    const auto h = [&](u32 xi, u32 zi) { return heights[static_cast<usize>(zi) * width + xi]; };
    if (fz >= fx) {
        return h(i, j) + fz * (h(i, j + 1) - h(i, j)) + fx * (h(i + 1, j + 1) - h(i, j + 1));
    }
    return h(i, j) + fx * (h(i + 1, j) - h(i, j)) + fz * (h(i + 1, j + 1) - h(i + 1, j));
}

} // namespace yr::render::terrain
