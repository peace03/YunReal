#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <memory>
#include <span>
#include <vector>

namespace yr::render {

struct MeshletPipelineDesc {
    u32 max_meshlets = 1u << 20;
    u32 max_vertices_per_meshlet = 64;
    u32 max_triangles_per_meshlet = 124;
    bool two_pass_occlusion = true; // Hi-Z build from pass 1 depth, re-test in pass 2
    bool allow_mesh_shader = true;  // VK_EXT_mesh_shader; falls back to compute otherwise
};

struct MeshletBuildResult {
    u32 meshlet_count = 0;
    u32 total_triangles = 0;
};

struct MeshletCullStats {
    u32 meshlets_total = 0;
    u32 meshlets_visible = 0;
    bool used_mesh_shader = false;
};

/// GPU-driven meshlet pipeline. BLAS/pipeline handles stay hidden behind Impl.
class MeshletPipeline {
public:
    MeshletPipeline();
    ~MeshletPipeline();

    MeshletPipeline(const MeshletPipeline&) = delete;
    MeshletPipeline& operator=(const MeshletPipeline&) = delete;
    MeshletPipeline(MeshletPipeline&&) noexcept;
    MeshletPipeline& operator=(MeshletPipeline&&) noexcept;

    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device,
                                          const MeshletPipelineDesc& desc = {});

    /// Builds meshlets for each draw item via meshoptimizer and uploads them to GPU buffers.
    [[nodiscard]] Result<MeshletBuildResult> build_meshlets(rhi::IRhiDevice& device,
                                                            std::span<const PbrDrawItem> draws);

    /// Registers cull + Hi-Z + visibility passes; writes MeshletId and Overdraw AOVs.
    [[nodiscard]] Result<void> register_with_rdg(RenderGraph& graph,
                                                 const PbrCameraData& camera,
                                                 std::span<const PbrDrawItem> draws);

    [[nodiscard]] MeshletCullStats last_cull_stats() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
