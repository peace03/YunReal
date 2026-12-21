#pragma once

// Item 211 (Phase E1): meshoptimizer vertex / index codec for engine geometry.
// `.yrmesh` = one MeshAsset; `.yrscene` = a whole SceneAsset (meshes through the codec, materials /
// instances / warnings as JSON, embedded images stored as their original encoded bytes). Lossless
// mode round-trips every byte; quantized mode stores positions as AABB unorm16, normals and
// tangents as octahedral snorm16 (meshopt filter) and UV0 as unorm16 over its bounds.
// Nothing reads these files unless asked: the runtime uses them only with YR_MESH_CACHE_DIR set.

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <span>
#include <string>
#include <vector>

namespace yr::asset {

struct MeshCodecOptions {
    bool quantize = false; ///< false = lossless (bit exact round trip)
    i32 level = 2;         ///< meshopt_encodeVertexBufferLevel 0..3 (format v1)
};

struct MeshCodecStats {
    u64 raw_bytes = 0;     ///< vertices * sizeof(Vertex) + colors * 4 + indices * 4
    u64 encoded_bytes = 0; ///< whole .yrmesh blob
    f32 ratio = 0.0f;      ///< encoded / raw
    f32 max_position_error = 0.0f; ///< quantized only: worst |decoded - source| component (mesh units)
};

[[nodiscard]] Result<std::vector<u8>> encode_mesh(const MeshAsset& mesh, const MeshCodecOptions& options = {},
                                                  MeshCodecStats* stats = nullptr);
[[nodiscard]] Result<MeshAsset> decode_mesh(std::span<const u8> bytes);

[[nodiscard]] Result<std::vector<u8>> encode_scene(const SceneAsset& scene, const MeshCodecOptions& options = {});
[[nodiscard]] Result<SceneAsset> decode_scene(std::span<const u8> bytes);

/// Atomic write (temp file + rename) / whole-file read of an encoded scene.
[[nodiscard]] Result<void> write_scene_cache(const std::string& path, const SceneAsset& scene,
                                             const MeshCodecOptions& options = {});
[[nodiscard]] Result<SceneAsset> read_scene_cache(const std::string& path);

} // namespace yr::asset
