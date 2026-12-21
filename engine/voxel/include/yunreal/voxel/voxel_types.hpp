#pragma once

// Item 213 (Phase E3): chunked SDF voxel volumes meshed with Transvoxel. Shared types.
//
// Samples live on a world integer grid in LOD0 sample units (voxel_size_m apart). A chunk of LOD k
// covers kChunkCells cells of 2^k samples each and stores (kChunkSamples + 2 * kPad)^3 floats: the
// 33^3 corner samples plus a one-sample border for gradient normals. A world grid point has the same
// value in every chunk and LOD that stores it (the seam guarantee rests on that).

#include "yunreal/core/types.hpp"

#include <array>
#include <vector>

namespace yr::voxel {

inline constexpr i32 kChunkCells = 32;
inline constexpr i32 kChunkSamples = kChunkCells + 1;
inline constexpr i32 kPad = 1;
inline constexpr i32 kStoreSide = kChunkSamples + 2 * kPad;
inline constexpr usize kStoreCount = static_cast<usize>(kStoreSide) * kStoreSide * kStoreSide;
inline constexpr u32 kMaxLods = 4;

struct ChunkKey {
    i32 x = 0;
    i32 y = 0;
    i32 z = 0;
    u32 lod = 0;
    [[nodiscard]] bool operator==(const ChunkKey&) const noexcept = default;
};

struct ChunkKeyHash {
    [[nodiscard]] usize operator()(const ChunkKey& k) const noexcept {
        u64 h = 1469598103934665603ull;
        for (const u64 v : {static_cast<u64>(static_cast<u32>(k.x)), static_cast<u64>(static_cast<u32>(k.y)),
                            static_cast<u64>(static_cast<u32>(k.z)), static_cast<u64>(k.lod)}) {
            h = (h ^ v) * 1099511628211ull;
        }
        return static_cast<usize>(h);
    }
};

/// Sample spacing of LOD `lod` in LOD0 sample units.
[[nodiscard]] constexpr i32 lod_stride(u32 lod) noexcept { return 1 << lod; }

/// World grid coordinate (LOD0 sample units) of chunk sample (0, 0, 0).
[[nodiscard]] constexpr std::array<i32, 3> chunk_origin(const ChunkKey& k) noexcept {
    const i32 span = kChunkCells * lod_stride(k.lod);
    return {k.x * span, k.y * span, k.z * span};
}

/// Edge length (meters) of a chunk of LOD `lod`.
[[nodiscard]] constexpr f32 chunk_size_m(u32 lod, f32 voxel_size_m) noexcept {
    return static_cast<f32>(kChunkCells * lod_stride(lod)) * voxel_size_m;
}

/// Index of sample (x, y, z), each in [-kPad, kChunkSamples - 1 + kPad].
[[nodiscard]] constexpr usize sample_index(i32 x, i32 y, i32 z) noexcept {
    return static_cast<usize>(x + kPad) + static_cast<usize>(y + kPad) * kStoreSide +
           static_cast<usize>(z + kPad) * kStoreSide * kStoreSide;
}

/// Signed distance samples of one chunk (meters, negative = solid, clamped to +-clamp, never 0).
struct ChunkData {
    std::vector<f32> values;
    bool has_surface = false; ///< some sample is solid and some is empty
    bool solid = false;       ///< without a surface: every sample solid (else every sample empty)
};

enum class VoxelShape : u32 {
    Terrain = 0, ///< height noise (yr::noise FBm) carved by 3D cave noise
    Blob = 1,    ///< closed noisy sphere (seam tests: a watertight mesh has no open edge)
};

/// Procedural SDF (aggregate). Every value is evaluated at world grid points only.
struct VoxelGenDesc {
    VoxelShape shape = VoxelShape::Terrain;
    f32 voxel_size_m = 0.5f; ///< LOD0 sample spacing
    u32 seed = 1337;
    f32 base_height_m = 0.0f;
    f32 height_amplitude_m = 24.0f;
    f32 height_frequency = 0.004f; ///< per meter
    u32 height_octaves = 4;
    f32 cave_frequency = 0.03f;    ///< per meter
    f32 cave_threshold = 0.55f;    ///< cave where 3D noise exceeds it; >= 1 = no caves
    f32 cave_depth_m = 40.0f;      ///< caves only within this depth under the height surface
    std::array<f32, 3> blob_center{0.0f, 0.0f, 0.0f};
    f32 blob_radius_m = 20.0f;
    f32 blob_noise_m = 4.0f;
};

enum class EditOp : u32 { Add = 0, Remove = 1 };

/// Sphere CSG edit (meters, world space).
struct VoxelEdit {
    EditOp op = EditOp::Remove;
    std::array<f32, 3> center{0.0f, 0.0f, 0.0f};
    f32 radius_m = 2.0f;
};

/// Engine-independent mesh vertex layout (matches asset::Vertex: position, normal, tangent, uv0).
struct VoxelVertex {
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> normal{0.0f, 1.0f, 0.0f};
    std::array<f32, 4> tangent{1.0f, 0.0f, 0.0f, 1.0f};
    std::array<f32, 2> uv0{0.0f, 0.0f};
};
static_assert(sizeof(VoxelVertex) == 48);

/// One chunk mesh in world space (CCW outward triangles).
struct VoxelMesh {
    std::vector<VoxelVertex> vertices;
    std::vector<u32> indices;
    u32 regular_triangles = 0;
    u32 transition_triangles = 0;
    std::array<f32, 6> bounds{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}; ///< min xyz, max xyz
};

/// Transition faces of a chunk (neighbor one LOD coarser): bit 2 * axis + (positive side).
enum TransitionFace : u8 {
    kFaceNegX = 1u << 0,
    kFacePosX = 1u << 1,
    kFaceNegY = 1u << 2,
    kFacePosY = 1u << 3,
    kFaceNegZ = 1u << 4,
    kFacePosZ = 1u << 5,
};

} // namespace yr::voxel
