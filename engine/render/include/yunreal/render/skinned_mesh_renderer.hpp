#pragma once

#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace yr::render {

/// Bind-space skinned vertices (palette order joints, weights summing to 1) uploaded once.
struct SkinnedMeshGpuData {
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<std::array<u32, 4>> joints;
    std::vector<Vec4> weights;
    std::vector<u32> indices;
};

/// Skin weight rule (the same as load_gltf_rig): every weight must be finite and >= 0 and the
/// four must sum to more than kMinSkinWeightSum; valid weights are divided by their sum so they
/// add up to 1. NaN / Inf, negative and all-zero weights are rejected with the vertex index.
inline constexpr f32 kMinSkinWeightSum = 1e-6f;
[[nodiscard]] Result<std::vector<Vec4>> normalize_skin_weights(std::span<const Vec4> weights);

struct SkinnedRenderDesc {
    u32 width = 480;
    u32 height = 480;
    std::array<f32, 4> base_color{0.78f, 0.62f, 0.48f, 1.0f};
    bool ground_grid = true;  ///< 1 m checker plane at y = 0
    std::string shader_dir;   ///< empty = locate shaders/skin automatically
};

/// GPU linear blend skinning: a compute pass blends the bone palette per vertex into a skinned
/// vertex buffer (position + normal), which a raster pass draws (lambert, depth tested) into an
/// offscreen RGBA8 target. The skinned buffer can be read back to compare with the CPU reference.
/// Standalone: never touches the main render graph.
class SkinnedMeshRenderer {
public:
    SkinnedMeshRenderer();
    ~SkinnedMeshRenderer();
    SkinnedMeshRenderer(const SkinnedMeshRenderer&) = delete;
    SkinnedMeshRenderer& operator=(const SkinnedMeshRenderer&) = delete;
    SkinnedMeshRenderer(SkinnedMeshRenderer&&) noexcept;
    SkinnedMeshRenderer& operator=(SkinnedMeshRenderer&&) noexcept;

    /// Validates the mesh (normalize_skin_weights, index and joint ranges), compiles the shaders
    /// and uploads the bind-space vertices with the normalized weights.
    /// `device` must outlive this renderer.
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, const SkinnedMeshGpuData& mesh, u32 joint_count,
                                          const SkinnedRenderDesc& desc);
    /// Uploads one palette (model * inverse_bind per joint) and runs the skinning compute pass.
    [[nodiscard]] Result<void> skin(std::span<const Mat4> palette);
    /// Skinned positions of the last skin() call (GPU -> CPU copy).
    [[nodiscard]] Result<std::vector<Vec3>> read_skinned_positions();
    /// Draws the last skinned vertices with `view_proj` (glm column-major, RH, depth 0..1).
    [[nodiscard]] Result<asset::ImageRgba8> render(const Mat4& view_proj);

    [[nodiscard]] u32 vertex_count() const noexcept;
    void destroy();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
