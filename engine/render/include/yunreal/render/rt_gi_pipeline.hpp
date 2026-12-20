#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>
#include <span>

namespace yr::render {

/// With shadows, reflections and diffuse GI all off the pipeline only builds acceleration structures
/// (no trace/denoise/composite pipeline is compiled), e.g. for the water "rt" reflection.
struct RtGiPipelineDesc {
    bool enable_shadows = true;
    bool enable_reflections = true;
    bool enable_diffuse_gi = true;
    u32 gi_rays_per_pixel = 1;
    f32 max_ray_distance = 100.0f;
    /// Sun cone half-angle (radians) sampled by the soft RT shadows.
    f32 sun_angular_radius = 0.0046f;
    /// Luminance clamp on traced radiance (firefly suppression).
    f32 max_radiance = 64.0f;
    /// RDG path: temporal accumulation + edge-aware a-trous filter on every RT signal.
    bool enable_denoiser = true;
    /// RDG path: adds RT reflections / diffuse GI to hdr_lit in an `rt_composite` pass.
    bool enable_composite = true;
    /// RDG path: trace (and denoise) rt_shadows / rt_reflections / gi_irradiance at half
    /// resolution; rt_composite bilaterally upsamples them into the full-res hdr_lit.
    bool half_res_trace = false;
    /// RDG path: a-trous iterations per signal (clamped to 0..4; 0 = temporal only).
    u32 atrous_iterations = 2;
    /// Scene depth inputs use Reversed-Z (near 1, far/clear 0) instead of standard Z.
    bool reversed_z = false;
};

/// Item 202: how a BLAS follows its vertex buffer. Static: built once (default). Refit: built
/// with ALLOW_UPDATE and refit every build_acceleration_structures call (GPU-skinned vertices).
/// Rebuild: full rebuild every call (reference for the refit comparison).
enum class RtGeometryUpdate : u8 { Static, Refit, Rebuild };

/// One ray-traced mesh instance. Vertex/index buffers must be created with
/// BufferDesc::accel_struct_build_input = true; position is the first float3 of each vertex.
struct RtDrawItem {
    rhi::BufferHandle vertex_buffer{};
    rhi::BufferHandle index_buffer{};
    u32 vertex_count = 0;
    u32 vertex_stride_bytes = 12;
    u32 index_count = 0;
    /// Column-major 4x4 object-to-world matrix (same layout as PbrDrawItem::model_matrix).
    std::array<f32, 16> model_matrix{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    std::array<f32, 4> base_color{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<f32, 3> emissive{0.0f, 0.0f, 0.0f};
    f32 roughness = 0.5f;
    f32 metallic = 0.0f;
    RtGeometryUpdate update = RtGeometryUpdate::Static;
};

/// G-Buffer inputs read by the RT passes.
struct RtGiInputs {
    rhi::TextureHandle depth{};
    rhi::TextureHandle normal{};
    rhi::TextureHandle roughness_metallic{};
};

/// Outputs: shadows R16_FLOAT, reflections/gi_irradiance RGBA16_FLOAT (all with uav = true).
/// Invalid handles skip the corresponding pass. Each pass traces at its output's extent; a
/// smaller output than camera.width x height samples the G-Buffer at a strided pixel.
struct RtGiOutputs {
    rhi::TextureHandle shadows{};
    rhi::TextureHandle reflections{};
    rhi::TextureHandle gi_irradiance{};
};

struct RtGiStats {
    u32 blas_count = 0;
    u32 tlas_instance_count = 0;
    bool ray_query_supported = false;
    u64 blas_builds = 0; ///< BLAS builds recorded so far (static first builds + Rebuild draws)
    u64 blas_refits = 0; ///< item 202 RtGeometryUpdate::Refit updates recorded so far
};

/// Hardware RT (VK_KHR_ray_query) shadows/reflections/GI. Acceleration structure handles
/// stay hidden behind Impl.
class RtGiPipeline {
public:
    RtGiPipeline();
    ~RtGiPipeline();

    RtGiPipeline(const RtGiPipeline&) = delete;
    RtGiPipeline& operator=(const RtGiPipeline&) = delete;
    RtGiPipeline(RtGiPipeline&&) noexcept;
    RtGiPipeline& operator=(RtGiPipeline&&) noexcept;

    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device,
                                          const RtGiPipelineDesc& desc = {});

    /// Builds/refits one BLAS per unique mesh and rebuilds the TLAS for the frame.
    [[nodiscard]] Result<void> build_acceleration_structures(rhi::IRhiDevice& device,
                                                             rhi::IRhiCommandList& cmd_list,
                                                             std::span<const PbrDrawItem> draws);

    [[nodiscard]] Result<void> build_acceleration_structures(rhi::IRhiDevice& device,
                                                             rhi::IRhiCommandList& cmd_list,
                                                             std::span<const RtDrawItem> draws);

    /// Dispatches the enabled RT passes against the TLAS built for the current frame.
    [[nodiscard]] Result<void> trace_passes(rhi::IRhiDevice& device,
                                            rhi::IRhiCommandList& cmd_list,
                                            const PbrCameraData& camera,
                                            const PbrLightData& lights,
                                            const RtGiInputs& inputs,
                                            const RtGiOutputs& outputs);

    /// Standalone helper: build_acceleration_structures + trace_passes.
    [[nodiscard]] Result<void> execute_all(rhi::IRhiDevice& device,
                                           rhi::IRhiCommandList& cmd_list,
                                           const PbrCameraData& camera,
                                           const PbrLightData& lights,
                                           std::span<const RtDrawItem> draws,
                                           const RtGiInputs& inputs,
                                           const RtGiOutputs& outputs);

    /// Registers rt_accel_build, the RT passes (denoised in place when enable_denoiser) and,
    /// when enable_composite, `rt_composite`, which reads/writes hdr_lit. hdr_lit writers run in
    /// registration order, so register after the PBR passes and before PostFX.
    [[nodiscard]] Result<void> register_with_rdg(RenderGraph& graph,
                                                 const PbrCameraData& camera,
                                                 const PbrLightData& lights,
                                                 std::span<const RtDrawItem> draws);

    /// Registers RT shadow/reflection/diffuse passes; writes the GiIrradiance AOV.
    [[nodiscard]] Result<void> register_with_rdg(RenderGraph& graph,
                                                 const PbrCameraData& camera,
                                                 const PbrLightData& lights,
                                                 std::span<const PbrDrawItem> draws);

    /// Uses the baked IBL as the sky the RT passes and the composite see (same environment and
    /// scale as the deferred ambient). Without it an analytic gradient sky is used.
    void set_environment(const IblResources& ibl) noexcept;

    [[nodiscard]] RtGiStats stats() const noexcept;
    /// TLAS + instance materials of the last build_acceleration_structures (invalid tlas before the
    /// first build), for PbrPipeline::set_water_ray_scene.
    [[nodiscard]] PbrRayScene ray_scene() const noexcept;
    void destroy(rhi::IRhiDevice& device);

    /// Opaque; defined by the rt_gi implementation (public so its internal helpers can name it).
    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
