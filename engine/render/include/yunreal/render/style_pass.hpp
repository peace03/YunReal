#pragma once
// Selectable art styles over the finished display image: cel_shading, retro_3d, pixel_art, sketch,
// watercolor, 1bit and wireframe. photoreal is the absence of this pass: nothing is created or drawn.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <functional>
#include <memory>

namespace yr::render {

/// Order of ecs::kStylePresets.
enum class StylePreset : u32 { Photoreal = 0, CelShading, Retro3d, PixelArt, Sketch, Watercolor, OneBit, Wireframe,
    Clay }; ///< Clay: untextured geometry view (runtime debug view), not a scene preset
inline constexpr usize kStylePresetCount = 8;

struct StyleFrame {
    StylePreset preset = StylePreset::Photoreal;
    f32 strength = 1.0f;
    f32 outline = 1.0f;
    f32 pattern_scale = 1.0f;
    u32 pixel_height = 0; ///< 0 = default_pixel_height(preset)
    f32 levels = 4.0f;
    std::array<f32, 3> ink{0.0f, 0.0f, 0.0f};   ///< linear
    std::array<f32, 3> paper{1.0f, 1.0f, 1.0f}; ///< linear

    [[nodiscard]] bool active() const noexcept { return preset != StylePreset::Photoreal && strength > 0.0f; }
};

/// The preset with its own levels, colours and pixel height.
[[nodiscard]] StyleFrame style_defaults(StylePreset preset) noexcept;
/// Side of one big pixel in output pixels (whole number, so every one has the same size); 1 for the
/// presets that work at full size.
[[nodiscard]] u32 style_cell_size(const StyleFrame& frame, u32 height) noexcept;

struct StyleInputs {
    rhi::TextureHandle target{}; ///< display image (UNORM, sRGB-encoded): read through a copy, then written
    rhi::TextureHandle depth{};
    rhi::TextureHandle normal{};
    rhi::TextureHandle albedo{};
    rhi::TextureHandle wire_depth{}; ///< wireframe only: depth of the line pass
    PbrCameraData camera;            ///< the camera `depth` was rendered with
    f32 time_s = 0.0f;
    rhi::TextureHandle ao{};      ///< Clay only, optional: ambient occlusion of any size
    bool target_is_empty = false; ///< the target holds no image yet: nothing is copied or blended over
};

class StylePass {
public:
    StylePass();
    ~StylePass();
    StylePass(StylePass&&) noexcept;
    StylePass& operator=(StylePass&&) noexcept;

    /// Restyles inputs.target (outside a render pass). An inactive frame returns at once.
    [[nodiscard]] Result<void> record(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, const StyleFrame& frame,
                                      const StyleInputs& inputs, bool reversed_z);
    /// Compiles the pipelines of one preset ahead of its first frame.
    [[nodiscard]] Result<void> prewarm(rhi::IRhiDevice& device, StylePreset preset, bool reversed_z);
    [[nodiscard]] bool initialized() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Draws the opaque scene's triangle edges of `draw_gbuffer` into transient `wire_*` resources: the
/// callback records an ordinary G-Buffer pass into the given targets, which the RHI rasterises as
/// lines. Independent of StylePass, so other views (split screens, editors) can read `wire_depth`.
[[nodiscard]] Result<void> register_wireframe_lines(
    RenderGraph& graph, std::function<Result<void>(rhi::IRhiDevice&, rhi::IRhiCommandList&, const PbrGbufferTargets&)> draw_gbuffer);

} // namespace yr::render
