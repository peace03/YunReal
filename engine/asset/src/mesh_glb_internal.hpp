#pragma once

// Shared binary glTF serializer (recipe export and the generated-asset bridge).

#include "yunreal/asset/mesh_recipe.hpp"

#include <array>
#include <span>
#include <string>

namespace yr::asset {

struct GlbMaterial {
    std::string name;
    std::array<f32, 4> base_color{1.0f, 1.0f, 1.0f, 1.0f};
    f32 metallic = 0.0f;
    f32 roughness = 1.0f;
    std::array<f32, 3> emissive{0.0f, 0.0f, 0.0f}; ///< glTF factor range [0, 1]
    bool double_sided = false;
    bool blend = false;
    f32 alpha_cutoff = 0.0f; ///< > 0: glTF alphaMode MASK
};

struct GlbMesh {
    std::string name;
    const MeshAsset* mesh = nullptr;
    u32 material = 0;
};

/// Geometry and factors only: no textures are embedded.
[[nodiscard]] Result<GlbExport> write_mesh_glb(std::span<const GlbMesh> meshes,
                                               std::span<const GlbMaterial> materials, u64 max_output_bytes);

} // namespace yr::asset
