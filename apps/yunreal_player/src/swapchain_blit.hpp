#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <optional>

namespace yr::player {

/// accessibility.color_filter / color_filter_mode.
enum class ColorFilter : u8 { Off, Protanopia, Deuteranopia, Tritanopia };
enum class ColorFilterMode : u8 { Simulate, Correct };

/// Row-major 3x3 matrix applied to linear RGB.
using ColorMatrix = std::array<f32, 9>;

/// Machado et al. 2009 (severity 1.0) dichromacy simulation, or its daltonization
/// M = I + E (I - S) for Correct; blended with identity by `strength` (0..1, clamped).
/// Greys are invariant in every mode (rows of S sum to 1, (I - S) grey = 0).
[[nodiscard]] ColorMatrix color_filter_matrix(ColorFilter filter, ColorFilterMode mode, f32 strength) noexcept;

/// CPU reference of the present shader: sRGB decode -> matrix -> saturate -> sRGB encode.
[[nodiscard]] std::array<u8, 3> apply_color_filter(const ColorMatrix& m, std::array<u8, 3> srgb) noexcept;

/// Presents EngineRuntime's RGBA8 final_ldr onto the swapchain backbuffer with a fullscreen
/// triangle. With a color filter set, the frame (blit + HUD) is drawn into an internal target of
/// the same format and then filtered onto the backbuffer, so the HUD is filtered too; without one
/// the frame goes straight to the backbuffer (no extra pass, no extra memory).
class SwapchainBlitter {
public:
    SwapchainBlitter() = default;
    ~SwapchainBlitter() = default;

    SwapchainBlitter(const SwapchainBlitter&) = delete;
    SwapchainBlitter& operator=(const SwapchainBlitter&) = delete;

    /// `target_format` defaults to the device's swapchain format (BGRA8 without a swapchain).
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, rhi::Format target_format = rhi::Format::Unknown);
    void destroy(rhi::IRhiDevice& device);

    /// nullopt = filter off.
    void set_color_filter(const std::optional<ColorMatrix>& matrix);
    [[nodiscard]] bool filter_active() const noexcept { return filter_.has_value(); }
    [[nodiscard]] rhi::Format target_format() const noexcept { return format_; }

    /// Where this frame's blit and HUD go: `backbuffer`, or the internal target while filtering or when
    /// `intermediate` asks for one (UI effects read the image back, a swapchain image may not allow it).
    [[nodiscard]] Result<rhi::TextureHandle> frame_target(rhi::IRhiDevice& device,
                                                          rhi::TextureHandle backbuffer,
                                                          u32 width,
                                                          u32 height,
                                                          bool intermediate = false);

    [[nodiscard]] Result<void> blit(rhi::IRhiDevice& device,
                                    rhi::TextureHandle src_texture,
                                    rhi::TextureHandle target,
                                    u32 width,
                                    u32 height) const;

    /// Filter on: draws the internal target through the color matrix onto `backbuffer`.
    /// Filter off: plain copy of an `intermediate` target, else no-op.
    [[nodiscard]] Result<void> resolve(rhi::IRhiDevice& device, rhi::TextureHandle backbuffer, u32 width, u32 height);

private:
    void release_target(rhi::IRhiDevice& device);

    rhi::Format format_ = rhi::Format::BGRA8_UNORM;
    rhi::ShaderHandle vs_{};
    rhi::ShaderHandle fs_{};
    rhi::ShaderHandle fs_filter_{};
    rhi::SamplerHandle sampler_{};
    rhi::PipelineHandle pso_{};
    rhi::PipelineHandle filter_pso_{};
    rhi::BufferHandle filter_ubo_{};
    rhi::TextureHandle target_{};
    u32 target_w_ = 0;
    u32 target_h_ = 0;
    std::optional<ColorMatrix> filter_;
    bool ubo_dirty_ = false;
};

} // namespace yr::player
