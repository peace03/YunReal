#pragma once

#include "yunreal/render/meshlet_pipeline.hpp"

#include <array>
#include <filesystem>
#include <string_view>
#include <vector>

namespace yr::render::meshlet_detail {

// ---- GPU layouts (mirror shaders/meshlet/meshlet_common.slang) ----

struct GpuMeshlet {
    std::array<u32, 4> ranges{};  // vertex_offset, triangle_offset, vertex_count, triangle_count
    std::array<u32, 4> instance{}; // x: instance index
    std::array<f32, 4> sphere{};
    std::array<f32, 4> cone_axis_cutoff{};
    std::array<f32, 4> cone_apex{};
};
static_assert(sizeof(GpuMeshlet) == 80);

struct GpuInstance {
    std::array<f32, 16> model{};
    std::array<u32, 4> info{}; // x: mesh_id
};
static_assert(sizeof(GpuInstance) == 80);

struct FrameConstants {
    std::array<f32, 16> view_proj{};
    std::array<f32, 4> camera_pos{};
    std::array<std::array<f32, 4>, 6> frustum_planes{};
    std::array<u32, 4> counts{};
    std::array<u32, 4> raster{};
    std::array<f32, 4> params{};
};
static_assert(sizeof(FrameConstants) == 224);

struct HizConstants {
    std::array<u32, 4> src_dim{};
    std::array<u32, 4> dst_dim{};
};

inline constexpr u32 kMaxMeshletVertices = 64;
inline constexpr u32 kMaxMeshletTriangles = 124;
inline constexpr u64 kUboSlice = 256; // >= minUniformBufferOffsetAlignment on all targets
inline constexpr u64 kUboPageBytes = 64 * 1024;

// Indirect argument buffer byte offsets (see cs_build_args in meshlet_cull.slang).
inline constexpr u64 kArgsMeshA = 0;
inline constexpr u64 kArgsMeshB = 16;
inline constexpr u64 kArgsDrawA = 32;
inline constexpr u64 kArgsDrawB = 64;
inline constexpr u64 kArgsBytes = 128;

template <typename T>
[[nodiscard]] std::span<const u8> bytes_of(const T& v) noexcept {
    return {reinterpret_cast<const u8*>(&v), sizeof(T)};
}
template <typename T>
[[nodiscard]] std::span<const u8> bytes_of(const std::vector<T>& v) noexcept {
    return {reinterpret_cast<const u8*>(v.data()), v.size() * sizeof(T)};
}

} // namespace yr::render::meshlet_detail

namespace yr::render {

struct MeshletFrameState;

struct MeshletPipeline::Impl {
    rhi::IRhiDevice* device = nullptr;
    MeshletPipelineDesc desc{};
    bool initialized = false;
    bool use_mesh_shader = false;

    std::vector<rhi::ShaderHandle> shaders;
    rhi::ComputePipelineHandle cp_reset, cp_cull_frustum, cp_cull_occlusion, cp_build_args,
        cp_write_stats, cp_hiz_copy, cp_hiz_down;
    rhi::MeshletPipelineHandle mesh_depth_pso, mesh_color_pso;
    rhi::PipelineHandle vs_depth_pso, vs_color_pso;
    rhi::BufferHandle identity_indices;

    // Geometry
    rhi::BufferHandle meshlet_buf, vertex_buf, meshlet_vertex_buf, meshlet_triangle_buf, instance_buf;
    std::vector<asset::MeshletDesc> cpu_meshlets;
    u32 meshlet_count = 0;

    // Per-frame scratch
    rhi::BufferHandle list_a, list_b, counters, args;
    rhi::TextureHandle stats_tex;
    mutable MeshletCullStats stats{};
    mutable bool stats_dirty = false;

    // Uniform pages (epoch-based reuse, never overwritten while a recording may reference them).
    struct UboPage {
        rhi::BufferHandle buffer;
        u64 cursor = 0;
        u64 epoch = 0;
    };
    std::vector<UboPage> ubo_pages;

    struct UboSlice {
        rhi::BufferHandle buffer;
        u64 offset = 0;
    };

    [[nodiscard]] Result<void> create_pipelines(rhi::IRhiDevice& device);
    [[nodiscard]] Result<UboSlice> upload_ubo(std::span<const u8> data);
    void release_geometry();
    void release_all();

    // Pass recording (meshlet_passes.cpp).

    [[nodiscard]] Result<void> record_frustum_cull(rhi::IRhiCommandList& cmd, const MeshletFrameState& fs);
    void bind_geometry(rhi::IRhiCommandList& cmd, const UboSlice& ubo, rhi::BufferHandle visible);
    void draw_visible(rhi::IRhiCommandList& cmd, bool depth_only, bool final_list);
    [[nodiscard]] Result<void> record_cull_prepass(rhi::IRhiCommandList& cmd, const MeshletFrameState& fs,
                                                   rhi::TextureHandle prepass_depth);
    [[nodiscard]] Result<void> record_hiz(rhi::IRhiCommandList& cmd, const MeshletFrameState& fs,
                                          rhi::TextureHandle depth, rhi::TextureHandle hiz);
    [[nodiscard]] Result<void> record_visibility(rhi::IRhiCommandList& cmd, const MeshletFrameState& fs,
                                                 rhi::TextureHandle hiz, rhi::TextureHandle meshlet_id,
                                                 rhi::TextureHandle overdraw, rhi::TextureHandle depth);
};

struct MeshletFrameState {
    PbrCameraData camera;
    u32 width = 0;
    u32 height = 0;
    u32 hiz_mips = 1;
};

[[nodiscard]] Result<std::filesystem::path> resolve_meshlet_shader_dir();
[[nodiscard]] u32 meshlet_mip_count(u32 width, u32 height) noexcept;

} // namespace yr::render
