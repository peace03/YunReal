#include "meshlet_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace yr::render {

using namespace meshlet_detail;

MeshletPipeline::MeshletPipeline() : impl_(std::make_unique<Impl>()) {}
MeshletPipeline::~MeshletPipeline() = default;
MeshletPipeline::MeshletPipeline(MeshletPipeline&&) noexcept = default;
MeshletPipeline& MeshletPipeline::operator=(MeshletPipeline&&) noexcept = default;

Result<void> MeshletPipeline::initialize(rhi::IRhiDevice& device, const MeshletPipelineDesc& desc) {
    auto& im = *impl_;
    if (im.initialized) {
        im.release_all();
    }
    if (desc.max_vertices_per_meshlet < 3 || desc.max_triangles_per_meshlet < 4 || desc.max_meshlets == 0) {
        return make_error(ErrorCode::InvalidArgument, "Invalid MeshletPipelineDesc limits.");
    }
    im.device = &device;
    im.desc = desc;
    im.use_mesh_shader = desc.allow_mesh_shader && device.capabilities().mesh_shaders_supported;

    auto fail = [&](const Error& e) -> Result<void> {
        im.release_all();
        return std::unexpected(e);
    };
    if (auto r = im.create_pipelines(device); !r) {
        return fail(r.error());
    }
    auto counters = device.create_buffer({.size_bytes = 16, .storage_buffer = true, .debug_name = "meshlet_counters"});
    if (!counters) {
        return fail(counters.error());
    }
    im.counters = *counters;
    auto args = device.create_buffer({.size_bytes = kArgsBytes, .storage_buffer = true,
                                      .indirect_buffer = true, .debug_name = "meshlet_indirect_args"});
    if (!args) {
        return fail(args.error());
    }
    im.args = *args;
    auto stats = device.create_texture({.width = 4, .height = 1, .format = rhi::Format::R32_FLOAT,
                                        .uav = true, .debug_name = "meshlet_stats"});
    if (!stats) {
        return fail(stats.error());
    }
    im.stats_tex = *stats;
    const std::array<f32, 4> zeros{};
    if (auto up = device.upload_texture(im.stats_tex, std::span<const u8>(
            reinterpret_cast<const u8*>(zeros.data()), sizeof(zeros))); !up) {
        return fail(up.error());
    }
    im.initialized = true;
    im.stats = {};
    im.stats.used_mesh_shader = im.use_mesh_shader;
    return {};
}

MeshletCullStats MeshletPipeline::last_cull_stats() const noexcept {
    auto& im = *impl_;
    if (im.stats_dirty && im.device && im.stats_tex.is_valid()) {
        im.stats_dirty = false;
        if (auto px = im.device->readback_texture(im.stats_tex); px && px->size() >= 2 * sizeof(f32)) {
            std::array<f32, 2> v{};
            std::memcpy(v.data(), px->data(), sizeof(v));
            // Final visible set: list B in two-pass mode, list A otherwise.
            const f32 final_count = im.desc.two_pass_occlusion ? v[1] : v[0];
            im.stats.meshlets_visible = static_cast<u32>(std::lround(final_count));
        }
    }
    return im.stats;
}

void MeshletPipeline::destroy(rhi::IRhiDevice& device) {
    auto& im = *impl_;
    if (!im.device) {
        return;
    }
    im.device = &device;
    im.release_all();
    im.stats = {};
    im.stats_dirty = false;
    im.device = nullptr;
}

} // namespace yr::render
