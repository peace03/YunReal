#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <filesystem>
#include <memory>

namespace yr::render {

/// Camera, exposure and head placement of one portrait frame. Metres; +z points out of the face.
struct PortraitView {
    Vec3 eye{-0.004f, -0.018f, 1.53f};
    Vec3 forward{0.0f, 0.0f, -1.0f};
    f32 tan_half_fov = 0.128333f; ///< vertical
    f32 focus_distance = 1.445f;
    f32 aperture = 0.0085f; ///< lens radius
    f32 exposure = 1.85f;
    f32 backdrop = 1.0f; ///< studio backdrop level after exposure
    Mat4 head_pose{1.0f};
    f32 key_yaw = -44.0f; ///< direction of the key soft box from the head, degrees (0 = from the camera)
    f32 key_pitch = 43.0f;
    f32 key_level = 1.0f; ///< multipliers of the three soft boxes
    f32 fill_level = 1.0f;
    f32 rim_level = 1.0f;
};

struct PortraitRendererDesc {
    std::filesystem::path package;    ///< assets/third_party/nobody/adam58.yrnb
    std::filesystem::path shader_dir; ///< shaders/third_party/nobody
    /// Experiment E2: assets/third_party/nobody/adam58_hair.yrnb adds hair, beard, brows, lashes and face fuzz, drawn by
    /// compute shaders without triangles. Empty (the default) = the bald head of E1, with no extra memory or passes.
    std::filesystem::path hair_package;
    u32 width = 1920;
    u32 height = 1080;
};

/// Experiment E1 (off by default): close-up portrait renderer ported from "Nobody" (EddizEge/nobody, MIT).
/// Nothing in the engine creates it; a caller does, and only then are its package, shaders and GPU memory
/// loaded. It draws one fixed head: spectral two-layer skin colour, 0.5-4 mm scattering and light through
/// the ears, 3D skin cells, refracted eyes, three LTC soft boxes with a shadow atlas and one skin-to-skin
/// bounce.
class PortraitRenderer {
public:
    /// Loads the package and generates the skin maps on the GPU (several submissions, blocks).
    [[nodiscard]] static Result<std::unique_ptr<PortraitRenderer>> create(rhi::IRhiDevice& device,
                                                                          const PortraitRendererDesc& desc);
    virtual ~PortraitRenderer() = default;

    /// Records one frame into an open command list (outside any render pass). History builds up over frames.
    [[nodiscard]] virtual Result<void> record(rhi::IRhiCommandList& cmd, const PortraitView& view) = 0;
    /// Drops all temporal history (camera cut).
    virtual void reset_history() = 0;
    /// Head pose the package was measured in.
    [[nodiscard]] virtual Mat4 rest_pose() const = 0;
    /// Tone-mapped RGBA8 result of the last record().
    [[nodiscard]] virtual rhi::TextureHandle output() const noexcept = 0;
    /// GPU memory of the renderer's own buffers and textures.
    [[nodiscard]] virtual u64 memory_bytes() const noexcept = 0;
};

} // namespace yr::render
