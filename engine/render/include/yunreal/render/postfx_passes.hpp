#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>
#include <vector>

namespace yr::render {

/// Local fog volumes the froxel fog keeps per frame (nearest the camera first).
inline constexpr u32 kMaxLocalFogVolumes = 10;

/// One ecs::LocalFogVolume with its entity world matrix (local unit box [-0.5, 0.5]^3).
struct LocalFogInstance {
    ecs::LocalFogVolume volume;
    Mat4 world{1.0f};
};

/// Phase H-b lens droplets of one frame (runtime: ecs::LensState). `enabled` alone only builds the
/// pipelines; the pass runs while wet, splash or dust is above 0.
struct LensDropletsFrame {
    bool enabled = false;
    f32 wet = 0.0f;
    f32 splash = 0.0f;
    f32 dust = 0.0f;
    f32 life_s = 0.0f;
    f32 flow = 0.0f;
    f32 trickle = 0.0f; ///< 0-1 share of the lens columns with a running drop
    f32 size = 1.0f;
    f32 refraction = 1.0f;
    f32 blur = 1.0f;
    f32 highlight = 1.0f;
    std::array<f32, 2> gravity{0.0f, 1.0f}; ///< down on the screen (y down), any length
    std::array<f32, 2> splash_uv{0.5f, 0.75f};
    u32 splash_seed = 0;
    u32 dust_seed = 0;
};

struct PostFxSettings {
    ecs::SkyAtmosphere sky;
    ecs::PostProcessVolume volume;
    std::array<f32, 3> sun_direction{0.4f, 0.8f, 0.3f};
    f32 time_seconds = 0.0f;
    /// Unscaled (real) seconds driving eye adaptation, so AE keeps adapting while the game is
    /// paused (time scale 0). Going backwards (scene reload) snaps exposure to the new target.
    f32 adapt_time_seconds = 0.0f;
    u32 frame_index = 0;
    /// A custom HDRI env cubemap already painted the background in deferred lighting: the sky
    /// pass then leaves it alone instead of replacing it with procedural atmosphere.
    bool use_hdri_skybox = false;

    // Real CSM data for volumetric fog god rays (same layout as PBR CsmCascadeData). When false,
    // fog falls back to its sun-aligned approximation so older callers stay unchanged.
    std::array<Mat4, 4> csm_light_view_proj{Mat4(1.0f), Mat4(1.0f), Mat4(1.0f), Mat4(1.0f)};
    Vec4 csm_split_depths{10.0f, 30.0f, 90.0f, 250.0f};
    bool has_csm_matrices = false;

    /// ECR-G07 dynamic sky LUTs / cloud inputs (PbrPipeline::atmosphere_frame); off by default.
    AtmosphereFrame atmosphere;
    /// Test reference: trace clouds at full resolution every frame (no temporal reprojection).
    bool cloud_full_res_reference = false;
    /// Item 181 weather: 0..1 how closed the cloud deck is. Above 0 the cloud ambient turns from the
    /// zenith sky colour toward grey multiply-scattered light; 0 keeps the authored clouds bit for bit.
    f32 cloud_overcast = 0.0f;

    /// Distance multiplier for aerial perspective on geometry (0 disables).
    f32 aerial_perspective_strength = 1.0f;

    /// Local fog volumes injected into the froxel fog (runtime: every visible LocalFogVolume).
    /// The kMaxLocalFogVolumes nearest the camera within volume.fog_max_distance render.
    std::vector<LocalFogInstance> local_fog;

    // Histogram-based eye adaptation (opt-in; manual exposure_ev stays as a compensation offset).
    // These finishing fields mirror PostProcessVolume (the runtime copies them from `volume`);
    // DoF, motion blur, flare, LUT, white balance and metering percentiles read `volume` directly.
    bool auto_exposure_enabled = false;
    f32 min_ev = -4.0f;
    f32 max_ev = 8.0f;
    f32 adaptation_speed_up = 3.0f;
    f32 adaptation_speed_down = 1.5f;

    // Physical camera finishing.
    f32 vignette_intensity = 0.15f;
    f32 chromatic_aberration = 0.0f;
    f32 contrast = 1.0f;
    f32 saturation = 1.0f;
    /// RCAS sharpening amount applied after TAA (0 disables).
    f32 sharpness = 0.25f;

    LensDropletsFrame lens;
};

struct PostFxInputs {
    PbrCameraData camera;
    rhi::TextureHandle hdr_lit{};
    rhi::TextureHandle depth{};
    rhi::TextureHandle velocity{};
    rhi::TextureHandle shadow_cascades{};
    rhi::TextureHandle out_ldr_lit{};
    /// Optional 1024x32 RGBA8 colour grading strip (volume.lut_texture); other sizes are ignored.
    rhi::TextureHandle color_lut{};
};

/// Sky atmosphere, 3D froxel volumetric fog, TAA, Bokeh DoF, motion blur, Dual-Kawase bloom,
/// histogram auto exposure and AgX tonemap (lens flare, white balance, 3D LUT, vignette) pipeline.
class PostFxPipeline {
public:
    PostFxPipeline();
    ~PostFxPipeline();

    PostFxPipeline(const PostFxPipeline&) = delete;
    PostFxPipeline& operator=(const PostFxPipeline&) = delete;
    PostFxPipeline(PostFxPipeline&&) noexcept;
    PostFxPipeline& operator=(PostFxPipeline&&) noexcept;

    /// reversed_z: scene depth inputs use Reversed-Z (near 1, far/clear 0) instead of standard Z.
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, u32 width, u32 height,
                                          bool reversed_z = false);
    /// keep_history: the TAA history survives, resampled by the next TAA pass (dynamic resolution).
    [[nodiscard]] Result<void> resize(rhi::IRhiDevice& device, u32 width, u32 height,
                                      bool keep_history = false);

    [[nodiscard]] Result<void> execute_sky(rhi::IRhiDevice& device,
                                           rhi::IRhiCommandList& cmd_list,
                                           const PostFxSettings& settings,
                                           const PostFxInputs& inputs);
    [[nodiscard]] Result<void> execute_volumetric_fog(rhi::IRhiDevice& device,
                                                      rhi::IRhiCommandList& cmd_list,
                                                      const PostFxSettings& settings,
                                                      const PostFxInputs& inputs);
    [[nodiscard]] Result<void> execute_taa(rhi::IRhiDevice& device,
                                           rhi::IRhiCommandList& cmd_list,
                                           const PostFxSettings& settings,
                                           const PostFxInputs& inputs);
    /// Half-res near/far gather Bokeh depth of field (volume.dof_enabled).
    [[nodiscard]] Result<void> execute_dof(rhi::IRhiDevice& device,
                                           rhi::IRhiCommandList& cmd_list,
                                           const PostFxSettings& settings,
                                           const PostFxInputs& inputs);
    /// Tile-max velocity reconstruction motion blur (volume.motion_blur_enabled).
    [[nodiscard]] Result<void> execute_motion_blur(rhi::IRhiDevice& device,
                                                   rhi::IRhiCommandList& cmd_list,
                                                   const PostFxSettings& settings,
                                                   const PostFxInputs& inputs);
    [[nodiscard]] Result<void> execute_bloom(rhi::IRhiDevice& device,
                                             rhi::IRhiCommandList& cmd_list,
                                             const PostFxSettings& settings,
                                             const PostFxInputs& inputs);
    [[nodiscard]] Result<void> execute_tonemap_agx(rhi::IRhiDevice& device,
                                                   rhi::IRhiCommandList& cmd_list,
                                                   const PostFxSettings& settings,
                                                   const PostFxInputs& inputs);
    [[nodiscard]] Result<void> execute_all(rhi::IRhiDevice& device,
                                           rhi::IRhiCommandList& cmd_list,
                                           const PostFxSettings& settings,
                                           const PostFxInputs& inputs);
    [[nodiscard]] Result<void> register_with_rdg(RenderGraph& graph,
                                                 const PostFxSettings& settings,
                                                 const PbrCameraData& camera,
                                                 rhi::TextureHandle color_lut = {});

    /// Drops TAA, auto exposure and cloud history: the next frame starts a fresh accumulation.
    void reset_history() noexcept;
    [[nodiscard]] rhi::TextureHandle taa_output() const noexcept;
    [[nodiscard]] rhi::TextureHandle bloom_output() const noexcept;
    /// Last DoF / motion blur result (invalid until the pass ran).
    /// DoF / motion blur pipelines compile lazily on the first enabled frame (false until then).
    [[nodiscard]] bool dof_pipelines_ready() const noexcept;
    [[nodiscard]] bool motion_blur_pipelines_ready() const noexcept;
    /// Test hook: force the lazy DoF / motion blur compile to fail (frames must still succeed).
    void set_cinema_compile_failure_for_testing(bool dof, bool motion_blur) noexcept;
    [[nodiscard]] rhi::TextureHandle dof_output() const noexcept;
    [[nodiscard]] rhi::TextureHandle motion_blur_output() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
