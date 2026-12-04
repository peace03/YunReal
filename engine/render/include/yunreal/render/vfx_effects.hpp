#pragma once

// AI VFX P2: recipe effects (ecs::VfxEffect) in the main render graph.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/render/vfx_recipe.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <functional>
#include <memory>
#include <span>
#include <string>

namespace yr::render {

struct VfxEffectsDesc {
    std::string output_resource = "hdr_lit"; ///< RGBA16_FLOAT, composited premultiplied (RGB only, alpha kept)
    std::string depth_resource = "depth";     ///< D32 reversed-Z scene depth, read as SRV (soft particles, occlusion)
    std::string insert_before = "taa";        ///< passes go before this one when the graph has it, else appended
    std::string shader_dir;                   ///< empty = locate shaders/vfx automatically
};

struct VfxEffectInstance {
    const VfxRecipe* recipe = nullptr; ///< tier already applied; must outlive the frame
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    u64 id = 0;           ///< stable identity (entity id)
    std::string key;      ///< recipe identity (path + tier): a change rebuilds and restarts the effect
};

struct VfxEffectsLighting {
    std::array<f32, 3> to_sun{0.0f, 1.0f, 0.0f}; ///< unit, toward the sun
    std::array<f32, 3> sun_radiance{0.0f, 0.0f, 0.0f};
    rhi::TextureHandle irradiance_cubemap{};      ///< IBL diffuse; invalid = effects skipped (warned once)
};

/// Draws the deferred transparent objects whose squared camera distance lies in [near_sq, far_sq)
/// (outside any render pass; it may open its own). Called by the draw pass between effects.
using VfxTransparentDraw =
    std::function<Result<void>(rhi::IRhiCommandList&, const RdgExecutionContext&, f32 near_sq, f32 far_sq)>;

/// Squared distance from `camera_pos` to the centre of the effect's bounds at `position` (the
/// distance effects are ordered by against each other and against transparent objects).
[[nodiscard]] f32 vfx_effect_distance_sq(const VfxRecipe& recipe, const std::array<f32, 3>& position,
                                         const std::array<f32, 3>& camera_pos) noexcept;

struct VfxEffectsStats {
    u32 effects = 0;     ///< instances drawn in the last frame
    u32 particles = 0;   ///< simulated slots
    f64 sort_ms = 0.0;   ///< CPU draw-order build of the last frame
};

/// Simulates and draws VfxEffect recipes: compute "vfx_effects_simulate" + graphics "vfx_effects_draw"
/// before TAA (bloom and tone mapping apply). Pipelines are compiled by initialize() (scene activation);
/// register_with_rdg() never compiles. Draw order: effects by sort_priority then distance, particles
/// back-to-front from a non-blocking state readback two frames old. Register nothing when there is no
/// instance: such frames have no VFX pass or resource.
class VfxEffects {
public:
    VfxEffects();
    ~VfxEffects();
    VfxEffects(const VfxEffects&) = delete;
    VfxEffects& operator=(const VfxEffects&) = delete;

    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, const VfxEffectsDesc& desc = {});
    /// `instances` must not be empty; they are taken in ascending id order (ECS iteration order
    /// does not matter). At most kVfxMaxLayers layers / kVfxMaxSlots slots over all instances:
    /// instances past either limit, in id order, are skipped (warned once). Instances with a
    /// non-finite position are skipped. A missing irradiance cubemap or a failed buffer build
    /// registers nothing (warned once per instance set) instead of failing the frame.
    /// `transparents`, when set, is called between effects so deferred transparent objects
    /// composite back-to-front with them (object-level order); empty = one draw for all effects.
    /// Returns whether the passes were registered (false = nothing drawn this frame).
    [[nodiscard]] Result<bool> register_with_rdg(RenderGraph& graph, const PbrCameraData& camera,
                                                 std::span<const VfxEffectInstance> instances, f32 dt,
                                                 const VfxEffectsLighting& lighting,
                                                 VfxTransparentDraw transparents = {});
    /// Frees the per-instance-set buffers (no effect left, scene change). The next set restarts.
    void release_effects();
    [[nodiscard]] VfxEffectsStats stats() const noexcept;
    [[nodiscard]] bool initialized() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
