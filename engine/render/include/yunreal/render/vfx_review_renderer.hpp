#pragma once

#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/vfx_recipe.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>
#include <span>
#include <string>

namespace yr::render {

/// Upper bound for one advance() call: 30 s prewarm at the CLI maximum of 100 fps is 3000 steps.
inline constexpr u32 kVfxMaxAdvanceSteps = 4096;

enum class VfxBackground : u32 { Dark = 0, Light };

struct VfxReviewDesc {
    u32 width = 640;
    u32 height = 360;
    f32 bloom_threshold = 1.0f;
    f32 bloom_intensity = 0.6f;
    f32 exposure = 1.0f;
    std::string shader_dir; ///< empty = locate shaders/vfx automatically
    /// AI VFX P2 feature flag (default off = the P1 renderer, bit-identical). On: the background is an
    /// opaque scene with depth (ground plane y = 0, optional occluder box) that particles are depth
    /// tested against, plus the P2 sorting/LOD/shading paths.
    bool quality_floor = false;
    bool occluder = false; ///< quality_floor only: opaque box occluder_min..occluder_max (overlap test scene)
    std::array<f32, 3> occluder_min{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> occluder_max{0.0f, 0.0f, 0.0f};
};

/// One effect of a review scene: its recipe translated by `offset` (meters).
struct VfxEffectPlacement {
    VfxRecipe recipe;
    std::array<f32, 3> offset{0.0f, 0.0f, 0.0f};
};

struct VfxOverdrawStats {
    f64 mean_layers = 0.0;         ///< shaded particle fragments per screen pixel
    f64 mean_covered_layers = 0.0; ///< same, over pixels touched by at least one particle
    f64 coverage = 0.0;            ///< fraction of pixels touched by at least one particle
    u32 max_layers = 0;            ///< capped at 150 (fp32 halving limit)
    u64 fragments = 0;
};

/// P2 zoom LOD (0 near, 1 combat, 2 far) of an effect placed at `offset`, from its bounds radius,
/// camera distance and vertical field of view (camera.proj).
[[nodiscard]] u32 vfx_select_lod(const VfxBoundsDesc& bounds, const std::array<f32, 3>& offset, const PbrCameraData& camera);

/// Standalone AI-VFX review renderer (P1): fixed background -> recipe particles (sprite, ribbon)
/// -> bloom -> tonemap in its own RenderGraph. It never touches the main render graph, the RHI
/// blend modes or the legacy ParticleEmitter path. GPU resources and shaders are created lazily
/// on the first reset/advance/render; a failure there is logged once and returned on every call.
/// Rendering is deterministic: the same recipe, seed and step sequence give identical pixels.
class VfxReviewRenderer {
public:
    VfxReviewRenderer();
    ~VfxReviewRenderer();
    VfxReviewRenderer(const VfxReviewRenderer&) = delete;
    VfxReviewRenderer& operator=(const VfxReviewRenderer&) = delete;
    VfxReviewRenderer(VfxReviewRenderer&&) noexcept;
    VfxReviewRenderer& operator=(VfxReviewRenderer&&) noexcept;

    /// CPU-only: validates sizes and packs the layers. `device` must outlive this renderer.
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, const VfxRecipe& recipe, const VfxReviewDesc& desc);
    /// Several effects in one scene (overlap test). Layers over all effects are capped at kVfxMaxLayers;
    /// the first effect's seed drives the whole scene.
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, std::span<const VfxEffectPlacement> effects,
                                          const VfxReviewDesc& desc);
    /// Back to t = 0 (unborn particles, staggered first spawns).
    [[nodiscard]] Result<void> reset();
    /// Runs `steps` fixed simulation steps in one submission ("vfx_simulate" timings).
    /// More than kVfxMaxAdvanceSteps is rejected with InvalidArgument (split long warmups).
    [[nodiscard]] Result<void> advance(u32 steps, f32 dt);
    /// Renders the current state; returns display-referred sRGB RGBA8. `particles = false` renders
    /// the background (scene) alone through the same post chain.
    [[nodiscard]] Result<asset::ImageRgba8> render(const PbrCameraData& camera, VfxBackground background,
                                                   bool particles = true);
    [[nodiscard]] Result<VfxOverdrawStats> measure_overdraw(const PbrCameraData& camera);

    /// P2: CPU time (ms) of the last draw-order build (sort), excluding the state readback.
    [[nodiscard]] f64 last_sort_ms() const noexcept;
    [[nodiscard]] bool gpu_resources_created() const noexcept;
    void destroy();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
