#pragma once

// Binary glTF writer for a whole loaded scene (the asset importer's processed mesh).

#include "yunreal/asset/mesh_loader.hpp"

#include <vector>

namespace yr::asset {

/// Writes `scene` as one .glb: every material (factors, alpha mode, double-sidedness, transmission /
/// IOR / emissive strength) with its texture fields used verbatim as image URIs, one glTF mesh per
/// MeshAsset whose submeshes become primitives sharing the mesh's vertex accessors (POSITION, NORMAL,
/// TANGENT, TEXCOORD_0 and COLOR_0 when present), and one node per instance (world matrix).
[[nodiscard]] Result<std::vector<u8>> write_scene_glb(const SceneAsset& scene, u64 max_output_bytes);

} // namespace yr::asset
