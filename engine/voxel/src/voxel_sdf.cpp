// Item 213: procedural SDF (yr::noise height field carved by 3D cave noise, or a closed noisy blob)
// evaluated at world grid points, and sphere CSG edits on stored chunk samples.
#include "yunreal/voxel/voxel_sdf.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace yr::voxel {

namespace {

constexpr f32 kMinMagnitude = 1e-5f;

[[nodiscard]] noise::NoiseDesc fbm(u32 seed, f32 frequency, u32 octaves) {
    return noise::NoiseDesc{.seed = static_cast<i32>(seed),
                            .frequency = frequency,
                            .type = noise::NoiseType::OpenSimplex2,
                            .fractal = noise::FractalType::FBm,
                            .octaves = static_cast<i32>(std::clamp(octaves, 1u, 8u))};
}

/// Depth (m) under the height surface at which caves have fully faded out.
[[nodiscard]] f32 cave_fade_end(const VoxelGenDesc& d) noexcept {
    return d.cave_depth_m + std::max(0.0f, 1.0f - d.cave_threshold) * 10.0f;
}

} // namespace

f32 finish_sample(f32 v, f32 clamp_m) noexcept {
    if (!std::isfinite(v)) v = clamp_m;
    v = std::clamp(v, -clamp_m, clamp_m);
    if (v >= 0.0f && v < kMinMagnitude) return kMinMagnitude;
    if (v < 0.0f && v > -kMinMagnitude) return -kMinMagnitude;
    return v;
}

std::array<f32, 6> chunk_sample_bounds(const ChunkKey& key, f32 voxel_size_m) noexcept {
    const auto o = chunk_origin(key);
    const f32 s = static_cast<f32>(lod_stride(key.lod));
    std::array<f32, 6> b{};
    for (int a = 0; a < 3; ++a) {
        b[a] = (static_cast<f32>(o[a]) - s * kPad) * voxel_size_m;
        b[a + 3] = (static_cast<f32>(o[a]) + s * (kChunkSamples - 1 + kPad)) * voxel_size_m;
    }
    return b;
}

std::array<f32, 6> edit_bounds(const VoxelEdit& edit, f32 clamp_m) noexcept {
    const f32 r = std::max(edit.radius_m, 0.0f) + clamp_m;
    return {edit.center[0] - r, edit.center[1] - r, edit.center[2] - r,
            edit.center[0] + r, edit.center[1] + r, edit.center[2] + r};
}

bool boxes_overlap(const std::array<f32, 6>& a, const std::array<f32, 6>& b) noexcept {
    return a[0] <= b[3] && b[0] <= a[3] && a[1] <= b[4] && b[1] <= a[4] && a[2] <= b[5] && b[2] <= a[5];
}

VoxelGenerator::VoxelGenerator(const VoxelGenDesc& desc, f32 clamp_m)
    : desc_(desc),
      clamp_(clamp_m > 0.0f ? clamp_m : 4.0f),
      height_(fbm(desc.seed, std::max(desc.height_frequency, 1e-6f), desc.height_octaves)),
      cave_(fbm(desc.seed + 1u, std::max(desc.cave_frequency, 1e-6f), 3u)),
      blob_(fbm(desc.seed + 2u, 0.08f, 2u)) {}

VoxelGenerator::Column VoxelGenerator::column(i32 wx, i32 wz) const {
    const f32 vs = desc_.voxel_size_m;
    const f32 x = static_cast<f32>(wx) * vs;
    const f32 z = static_cast<f32>(wz) * vs;
    const auto h = [&](f32 px, f32 pz) { return desc_.base_height_m + desc_.height_amplitude_m * height_.sample(px, pz); };
    // The slope uses a fixed LOD0 step, so every LOD sees the same value at a shared grid point.
    const f32 gx = (h(x + vs, z) - h(x - vs, z)) / (2.0f * vs);
    const f32 gz = (h(x, z + vs) - h(x, z - vs)) / (2.0f * vs);
    return {.height = h(x, z), .inv_slope = 1.0f / std::sqrt(1.0f + gx * gx + gz * gz)};
}

f32 VoxelGenerator::terrain_value(const Column& c, i32 wx, i32 wy, i32 wz) const {
    const f32 vs = desc_.voxel_size_m;
    const f32 y = static_cast<f32>(wy) * vs;
    f32 d = (y - c.height) * c.inv_slope;
    const f32 depth = c.height - y;
    if (d < clamp_ && desc_.cave_threshold < 1.0f && depth < cave_fade_end(desc_)) {
        // Caves fade out below cave_depth_m (the threshold rises 0.1 per meter).
        const f32 threshold = desc_.cave_threshold + std::max(0.0f, depth - desc_.cave_depth_m) * 0.1f;
        const f32 n = cave_.sample(static_cast<f32>(wx) * vs, y, static_cast<f32>(wz) * vs);
        const f32 cave = (threshold - n) / (std::max(desc_.cave_frequency, 1e-6f) * 2.0f); // > 0 outside
        d = std::max(d, -cave);
    }
    return finish_sample(d, clamp_);
}

f32 VoxelGenerator::blob_value(i32 wx, i32 wy, i32 wz) const {
    const f32 vs = desc_.voxel_size_m;
    const f32 x = static_cast<f32>(wx) * vs;
    const f32 y = static_cast<f32>(wy) * vs;
    const f32 z = static_cast<f32>(wz) * vs;
    const f32 dx = x - desc_.blob_center[0];
    const f32 dy = y - desc_.blob_center[1];
    const f32 dz = z - desc_.blob_center[2];
    const f32 d = std::sqrt(dx * dx + dy * dy + dz * dz) - desc_.blob_radius_m - desc_.blob_noise_m * blob_.sample(x, y, z);
    return finish_sample(d, clamp_);
}

f32 VoxelGenerator::value_at(i32 wx, i32 wy, i32 wz) const {
    if (desc_.shape == VoxelShape::Blob) return blob_value(wx, wy, wz);
    return terrain_value(column(wx, wz), wx, wy, wz);
}

void VoxelGenerator::fill(const ChunkKey& key, ChunkData& out) const {
    out.values.assign(kStoreCount, clamp_);
    const auto o = chunk_origin(key);
    const i32 s = lod_stride(key.lod);
    const auto wc = [&](int axis, i32 i) { return o[static_cast<usize>(axis)] + i * s; };
    if (desc_.shape == VoxelShape::Blob) {
        for (i32 z = -kPad; z < kChunkSamples + kPad; ++z)
            for (i32 y = -kPad; y < kChunkSamples + kPad; ++y)
                for (i32 x = -kPad; x < kChunkSamples + kPad; ++x)
                    out.values[sample_index(x, y, z)] = blob_value(wc(0, x), wc(1, y), wc(2, z));
        classify(out);
        return;
    }
    std::vector<Column> cols(static_cast<usize>(kStoreSide) * kStoreSide);
    const f32 vs = desc_.voxel_size_m;
    const f32 y_bottom = static_cast<f32>(wc(1, -kPad)) * vs;
    const f32 y_top = static_cast<f32>(wc(1, kChunkSamples - 1 + kPad)) * vs;
    for (i32 z = -kPad; z < kChunkSamples + kPad; ++z) {
        for (i32 x = -kPad; x < kChunkSamples + kPad; ++x) {
            cols[static_cast<usize>(x + kPad) + static_cast<usize>(z + kPad) * kStoreSide] = column(wc(0, x), wc(2, z));
        }
    }
    // Whole chunk clamped air above every column (caves only remove material) or clamped solid below
    // the cave band: no per-sample noise. The values equal what the per-sample path would store.
    bool all_air = true;
    for (const Column& c : cols) {
        if ((y_bottom - c.height) * c.inv_slope < clamp_) {
            all_air = false;
            break;
        }
    }
    if (all_air) {
        classify(out);
        return;
    }
    const f32 fade = cave_fade_end(desc_);
    bool all_solid = true;
    for (const Column& c : cols) {
        if ((y_top - c.height) * c.inv_slope > -clamp_ || (desc_.cave_threshold < 1.0f && c.height - y_top < fade)) {
            all_solid = false;
            break;
        }
    }
    if (all_solid) {
        std::fill(out.values.begin(), out.values.end(), -clamp_);
        classify(out);
        return;
    }
    for (i32 z = -kPad; z < kChunkSamples + kPad; ++z) {
        for (i32 x = -kPad; x < kChunkSamples + kPad; ++x) {
            const Column& c = cols[static_cast<usize>(x + kPad) + static_cast<usize>(z + kPad) * kStoreSide];
            for (i32 y = -kPad; y < kChunkSamples + kPad; ++y) {
                out.values[sample_index(x, y, z)] = terrain_value(c, wc(0, x), wc(1, y), wc(2, z));
            }
        }
    }
    classify(out);
}

void classify(ChunkData& data) noexcept {
    bool any_solid = false;
    bool any_empty = false;
    for (i32 z = 0; z < kChunkSamples && !(any_solid && any_empty); ++z)
        for (i32 y = 0; y < kChunkSamples; ++y)
            for (i32 x = 0; x < kChunkSamples; ++x) {
                if (data.values[sample_index(x, y, z)] < 0.0f) any_solid = true;
                else any_empty = true;
            }
    data.has_surface = any_solid && any_empty;
    data.solid = any_solid && !any_empty;
}

bool apply_edit(ChunkData& data, const ChunkKey& key, const VoxelEdit& edit, f32 voxel_size_m, f32 clamp_m) {
    if (data.values.size() != kStoreCount || !(edit.radius_m > 0.0f)) return false;
    const auto b = edit_bounds(edit, clamp_m);
    const auto o = chunk_origin(key);
    const i32 s = lod_stride(key.lod);
    std::array<i32, 3> lo{}, hi{};
    for (int a = 0; a < 3; ++a) {
        const f32 first = (b[a] / voxel_size_m - static_cast<f32>(o[a])) / static_cast<f32>(s);
        const f32 last = (b[a + 3] / voxel_size_m - static_cast<f32>(o[a])) / static_cast<f32>(s);
        lo[a] = std::max(static_cast<i32>(std::ceil(first)), -kPad);
        hi[a] = std::min(static_cast<i32>(std::floor(last)), kChunkSamples - 1 + kPad);
        if (lo[a] > hi[a]) return false;
    }
    const bool add = edit.op == EditOp::Add;
    bool relevant = false;
    std::vector<std::array<i32, 3>> changed;
    for (i32 z = lo[2]; z <= hi[2]; ++z) {
        for (i32 y = lo[1]; y <= hi[1]; ++y) {
            for (i32 x = lo[0]; x <= hi[0]; ++x) {
                const f32 px = static_cast<f32>(o[0] + x * s) * voxel_size_m - edit.center[0];
                const f32 py = static_cast<f32>(o[1] + y * s) * voxel_size_m - edit.center[1];
                const f32 pz = static_cast<f32>(o[2] + z * s) * voxel_size_m - edit.center[2];
                const f32 dist = std::sqrt(px * px + py * py + pz * pz) - edit.radius_m;
                f32& v = data.values[sample_index(x, y, z)];
                const f32 nv = finish_sample(add ? std::min(v, dist) : std::max(v, -dist), clamp_m);
                if (nv == v) continue;
                if ((nv < 0.0f) != (v < 0.0f)) relevant = true;
                v = nv;
                if (!relevant) changed.push_back({x, y, z});
            }
        }
    }
    if (!relevant) {
        // A changed sample moves a vertex (edge endpoint) or a gradient normal (endpoint neighbor).
        const auto solid = [&](i32 x, i32 y, i32 z) { return data.values[sample_index(x, y, z)] < 0.0f; };
        const auto inside = [](i32 v) { return v >= -kPad && v < kChunkSamples + kPad; };
        constexpr std::array<std::array<i32, 3>, 7> kSelfAndNeighbors{
            {{0, 0, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};
        for (const auto& c : changed) {
            for (const auto& d : kSelfAndNeighbors) {
                const i32 ex = c[0] + d[0], ey = c[1] + d[1], ez = c[2] + d[2];
                if (!inside(ex) || !inside(ey) || !inside(ez)) continue;
                const bool se = solid(ex, ey, ez);
                for (usize n = 1; n < kSelfAndNeighbors.size(); ++n) {
                    const i32 nx = ex + kSelfAndNeighbors[n][0], ny = ey + kSelfAndNeighbors[n][1],
                              nz = ez + kSelfAndNeighbors[n][2];
                    if (inside(nx) && inside(ny) && inside(nz) && solid(nx, ny, nz) != se) {
                        relevant = true;
                        break;
                    }
                }
                if (relevant) break;
            }
            if (relevant) break;
        }
    }
    classify(data);
    return relevant;
}

} // namespace yr::voxel
