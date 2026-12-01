#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <memory>
#include <span>

namespace yr::render {

struct RtGiPipelineDesc {
    bool enable_shadows = true;
    bool enable_reflections = true;
    bool enable_diffuse_gi = true;
    u32 gi_rays_per_pixel = 1;
    f32 max_ray_distance = 100.0f;
};

struct RtGiStats {
    u32 blas_count = 0;
    u32 tlas_instance_count = 0;
    bool ray_query_supported = false;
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

    /// Registers RT shadow/reflection/diffuse passes; writes the GiIrradiance AOV.
    [[nodiscard]] Result<void> register_with_rdg(RenderGraph& graph,
                                                 const PbrCameraData& camera,
                                                 const PbrLightData& lights,
                                                 std::span<const PbrDrawItem> draws);

    [[nodiscard]] RtGiStats stats() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
