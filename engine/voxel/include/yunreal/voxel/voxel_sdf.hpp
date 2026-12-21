#pragma once

// Item 213: procedural SDF generation and sphere edits on chunk samples.

#include "yunreal/core/noise.hpp"
#include "yunreal/voxel/voxel_types.hpp"

#include <span>

namespace yr::voxel {

/// World AABB (meters, min xyz / max xyz) of the samples a chunk stores, border included.
[[nodiscard]] std::array<f32, 6> chunk_sample_bounds(const ChunkKey& key, f32 voxel_size_m) noexcept;

/// Samples an edit can change: its sphere grown by the SDF clamp (values are clamped, so nothing
/// outside this box moves). Every chunk storing a sample inside it must apply the edit.
[[nodiscard]] std::array<f32, 6> edit_bounds(const VoxelEdit& edit, f32 clamp_m) noexcept;

[[nodiscard]] bool boxes_overlap(const std::array<f32, 6>& a, const std::array<f32, 6>& b) noexcept;

/// Thread-safe (const) SDF evaluator. Values are clamped to [-clamp_m, clamp_m] and nudged off 0.
class VoxelGenerator {
public:
    VoxelGenerator(const VoxelGenDesc& desc, f32 clamp_m);

    /// Fills `out` (kStoreCount samples) for `key`.
    void fill(const ChunkKey& key, ChunkData& out) const;
    /// Value at world grid point (LOD0 sample units).
    [[nodiscard]] f32 value_at(i32 wx, i32 wy, i32 wz) const;
    [[nodiscard]] f32 clamp_m() const noexcept { return clamp_; }
    [[nodiscard]] const VoxelGenDesc& desc() const noexcept { return desc_; }

private:
    struct Column {
        f32 height = 0.0f;
        f32 inv_slope = 1.0f; ///< 1 / sqrt(1 + |grad h|^2): turns y - h into a near-Euclidean distance
    };
    [[nodiscard]] Column column(i32 wx, i32 wz) const;
    [[nodiscard]] f32 terrain_value(const Column& c, i32 wx, i32 wy, i32 wz) const;
    [[nodiscard]] f32 blob_value(i32 wx, i32 wy, i32 wz) const;

    VoxelGenDesc desc_;
    f32 clamp_ = 4.0f;
    noise::NoiseSampler height_;
    noise::NoiseSampler cave_;
    noise::NoiseSampler blob_;
};

/// Clamps to +-clamp_m and moves exact zeros to a tiny positive value (no vertex on a sample).
[[nodiscard]] f32 finish_sample(f32 v, f32 clamp_m) noexcept;

/// Recomputes ChunkData::has_surface / solid.
void classify(ChunkData& data) noexcept;

/// Applies `edit` to the samples of `key` inside edit_bounds. Returns true when the change can move
/// the mesh (a sign flip, or a changed sample next to a sign change: vertex or gradient normal).
bool apply_edit(ChunkData& data, const ChunkKey& key, const VoxelEdit& edit, f32 voxel_size_m, f32 clamp_m);

} // namespace yr::voxel
