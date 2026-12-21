#pragma once

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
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
    bool reversed_z = false;        // Reversed-Z depth (near 1, clear 0, GreaterOrEqual, Hi-Z keeps MIN)
    /// Item 211: spatially sort triangles before building and run meshopt_optimizeMeshlet on each
    /// meshlet (vertex / triangle locality). Off = the previous meshlets, byte for byte.
    bool optimize_meshlets = false;
};

/// CPU geometry input for the meshoptimizer meshlet builder.
struct MeshletSourceMesh {
    std::span<const asset::Vertex> vertices;
    std::span<const u32> indices;
    std::array<f32, 16> model_matrix{
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    u32 mesh_id = 0;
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

    /// Builds meshlets for each source mesh via meshoptimizer and uploads them to GPU SSBOs.
    /// Replaces any previously built geometry (waits for the device to go idle first).
    [[nodiscard]] Result<MeshletBuildResult> build_meshlets(rhi::IRhiDevice& device,
                                                            std::span<const MeshletSourceMesh> meshes);

    /// PbrDrawItem only carries GPU buffer handles (no CPU readback exists), so this overload
    /// always fails with InvalidArgument; use the MeshletSourceMesh overload instead.
    [[nodiscard]] Result<MeshletBuildResult> build_meshlets(rhi::IRhiDevice& device,
                                                            std::span<const PbrDrawItem> draws);

    /// CPU-side meshlet descriptors of the last build (global offsets, object-space bounding sphere).
    [[nodiscard]] std::span<const asset::MeshletDesc> cpu_meshlets() const noexcept;

    /// Registers cull + Hi-Z + visibility passes; writes MeshletId and Overdraw AOVs.
    /// Resource resolution is camera.width x camera.height. `draws` is unused (geometry comes from build_meshlets).
    /// Mesh shader path unless !allow_mesh_shader or the device lacks VK_EXT_mesh_shader (indexed indirect fallback).
    [[nodiscard]] Result<void> register_with_rdg(RenderGraph& graph,
                                                 const PbrCameraData& camera,
                                                 std::span<const PbrDrawItem> draws);

    /// Reads GPU cull counters back lazily; call after the command list that executed the graph was submitted.
    [[nodiscard]] MeshletCullStats last_cull_stats() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
