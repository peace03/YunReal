#pragma once

// Phase I-4 screen effects (shaders/postfx/screen_fx.slang) on any 8-bit colour target: the
// tone-mapped frame, a UI layer over it, or the swapchain image. Nothing is created before the first
// record() / capture_snapshot(), and the runtime calls neither while every effect is off.

#include "yunreal/core/result.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>
#include <span>

namespace yr::render {

inline constexpr u32 kScreenFxMaxRings = 8;

struct ScreenFxRing {
    std::array<f32, 2> center{0.5f, 0.5f}; ///< uv
    f32 radius = 0.0f;                     ///< screen heights, like width and strength
    f32 width = 0.1f;
    f32 strength = 0.03f; ///< largest shift of the image
    f32 dispersion = 0.0f;
    f32 glow = 0.0f;
};

/// Everything one pass draws. Defaults = nothing (active() false).
struct ScreenFxFrame {
    struct Reveal {
        bool enabled = false;
        f32 threshold = 0.0f, band = 0.05f; ///< ecs::fx_threshold(progress, edge_width)
        u32 mask = 0;  ///< 0 noise, 1 fluid, 2 sweep, 3 radial
        u32 cover = 0; ///< 0 colour, 1 snapshot, 2 fluid, 3 scan
        bool invert = false;
        std::array<f32, 3> cover_color{0.0f, 0.0f, 0.0f};
        f32 noise_scale = 0.12f, noise_amount = 0.25f, angle_deg = 0.0f;
        std::array<f32, 2> center{0.5f, 0.5f};
        std::array<f32, 3> edge_color{0.3f, 0.85f, 1.0f};
        f32 edge_intensity = 1.5f;
        u32 seed = 0;
    } reveal;
    struct Distortion {
        bool enabled = false;
        u32 kind = 0; ///< 0 heat, 1 underwater, 2 glass
        f32 strength = 0.5f, scale = 1.0f, dispersion = 0.0f;
        f32 time = 0.0f; ///< seconds x speed
        std::array<f32, 4> rect{0.0f, 0.0f, 1.0f, 1.0f};
        f32 softness = 0.1f;
        std::array<f32, 3> tint{1.0f, 1.0f, 1.0f};
        f32 tint_amount = 0.0f;
    } distortion;
    /// The fluid settings serve the backdrop, the fluid cover and the fluid mask.
    struct Backdrop {
        bool enabled = false;
        bool plume = false; ///< smoke / fire: density cuts the fluid out
        f32 opacity = 1.0f, tiling = 1.0f, softness = 0.0f;
        f32 frame = 0.0f; ///< fluid texture frame
        std::array<f32, 4> rect{0.0f, 0.0f, 1.0f, 1.0f};
        std::array<f32, 3> color_a{1.0f, 1.0f, 1.0f}, color_b{0.0f, 0.0f, 0.0f};
    } backdrop;
    std::array<ScreenFxRing, kScreenFxMaxRings> rings{};
    u32 ring_count = 0;
    std::array<f32, 2> lens_center{0.5f, 0.5f};
    f32 charge = 0.0f; ///< 0-1 hold charge
    f32 lens = 0.0f;   ///< 0-1 transition lens
    f32 near_plane = 0.1f, far_plane = 1000.0f;

    [[nodiscard]] bool active() const noexcept {
        return reveal.enabled || distortion.enabled || backdrop.enabled || ring_count > 0u || charge > 0.0f || lens > 0.0f;
    }
};

struct ScreenFxInputs {
    rhi::TextureHandle target{}; ///< read (through a copy) and written
    rhi::TextureHandle under{};  ///< valid: `target` holds a UI layer over this image (UI reveal)
    rhi::TextureHandle depth{};  ///< scan cover only
    rhi::TextureHandle normal{};
    rhi::TextureHandle fluid{}; ///< Texture2DArray of FluidTextureCache
};

class ScreenFxPass {
public:
    ScreenFxPass();
    ~ScreenFxPass();
    ScreenFxPass(ScreenFxPass&&) noexcept;
    ScreenFxPass& operator=(ScreenFxPass&&) noexcept;

    /// Draws `frame` over inputs.target (outside a render pass). `reversed_z`: convention of depth.
    [[nodiscard]] Result<void> record(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, const ScreenFxFrame& frame,
                                      const ScreenFxInputs& inputs, bool reversed_z, const char* name = "screen_fx");
    /// Freezes `source` as the snapshot cover.
    [[nodiscard]] Result<void> capture_snapshot(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, rhi::TextureHandle source);
    [[nodiscard]] bool has_snapshot() const noexcept;
    void drop_snapshot(rhi::IRhiDevice& device);
    /// Copy of `source` for ScreenFxInputs::under (take it before drawing the UI).
    [[nodiscard]] Result<rhi::TextureHandle> copy_under(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                        rhi::TextureHandle source);
    [[nodiscard]] bool initialized() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
