#include "meshlet_internal.hpp"

#include <algorithm>
#include <span>
#include <vector>
#include <meshoptimizer.h>

namespace yr::render {

using namespace meshlet_detail;

namespace {

[[nodiscard]] Result<rhi::BufferHandle> make_storage_buffer(rhi::IRhiDevice& device,
                                                            std::span<const u8> data,
                                                            std::string name) {
    auto buf = device.create_buffer({
        .size_bytes = (std::max<u64>)(data.size(), 16),
        .storage_buffer = true,
        .debug_name = std::move(name),
    });
    if (!buf) {
        return std::unexpected(buf.error());
    }
    if (auto up = device.upload_buffer(*buf, data); !up) {
        device.destroy_buffer(*buf);
        return std::unexpected(up.error());
    }
    return *buf;
}

} // namespace

void MeshletPipeline::Impl::release_geometry() {
    if (!device) {
        return;
    }
    for (auto* h : {&meshlet_buf, &vertex_buf, &meshlet_vertex_buf, &meshlet_triangle_buf,
                    &instance_buf, &list_a, &list_b}) {
        if (h->is_valid()) {
            device->destroy_buffer(*h);
            *h = {};
        }
    }
    cpu_meshlets.clear();
    meshlet_count = 0;
}

Result<MeshletBuildResult> MeshletPipeline::build_meshlets(rhi::IRhiDevice&,
                                                           std::span<const PbrDrawItem>) {
    return make_error(ErrorCode::InvalidArgument,
                      "PbrDrawItem has no CPU geometry; use build_meshlets(MeshletSourceMesh).");
}

std::span<const asset::MeshletDesc> MeshletPipeline::cpu_meshlets() const noexcept {
    return impl_->cpu_meshlets;
}

Result<MeshletBuildResult> MeshletPipeline::build_meshlets(rhi::IRhiDevice& device,
                                                           std::span<const MeshletSourceMesh> meshes) {
    auto& im = *impl_;
    if (!im.initialized) {
        return make_error(ErrorCode::InvalidArgument,
                          "MeshletPipeline must be initialized before build_meshlets.");
    }
    if (meshes.empty()) {
        return make_error(ErrorCode::InvalidArgument, "build_meshlets requires at least one mesh.");
    }
    const u32 max_v = std::clamp(im.desc.max_vertices_per_meshlet, 3u, kMaxMeshletVertices);
    // meshoptimizer requires max_triangles to be a multiple of 4.
    const u32 max_t = std::clamp(im.desc.max_triangles_per_meshlet & ~3u, 4u, kMaxMeshletTriangles);

    std::vector<GpuMeshlet> gpu_meshlets;
    std::vector<asset::MeshletDesc> cpu_meshlets;
    std::vector<f32> positions; // float4 per vertex
    std::vector<u32> out_vertices;
    std::vector<u32> out_triangles;
    std::vector<GpuInstance> instances;
    u32 total_triangles = 0;

    for (const auto& mesh : meshes) {
        if (mesh.vertices.empty() || mesh.indices.empty() || mesh.indices.size() % 3 != 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "MeshletSourceMesh needs vertices and a triangle index list.");
        }
        const u32 vcount = static_cast<u32>(mesh.vertices.size());
        if (std::ranges::any_of(mesh.indices, [vcount](u32 i) { return i >= vcount; })) {
            return make_error(ErrorCode::InvalidArgument, "MeshletSourceMesh index out of range.");
        }

        std::span<const u32> source = mesh.indices;
        std::vector<u32> sorted;
        if (im.desc.optimize_meshlets) {
            sorted.resize(mesh.indices.size());
            meshopt_spatialSortTriangles(sorted.data(), mesh.indices.data(), mesh.indices.size(),
                                         mesh.vertices[0].position.data(), mesh.vertices.size(), sizeof(asset::Vertex));
            source = sorted;
        }
        const size_t bound = meshopt_buildMeshletsBound(source.size(), max_v, max_t);
        std::vector<meshopt_Meshlet> local(bound);
        std::vector<unsigned int> local_vertices(bound * max_v);
        std::vector<unsigned char> local_triangles(bound * max_t * 3);
        const size_t count = meshopt_buildMeshlets(
            local.data(), local_vertices.data(), local_triangles.data(), source.data(),
            source.size(), mesh.vertices[0].position.data(), mesh.vertices.size(),
            sizeof(asset::Vertex), max_v, max_t, 0.5f);
        if (im.desc.optimize_meshlets) {
            for (size_t i = 0; i < count; ++i) {
                meshopt_optimizeMeshlet(&local_vertices[local[i].vertex_offset], &local_triangles[local[i].triangle_offset],
                                        local[i].triangle_count, local[i].vertex_count);
            }
        }

        const u32 base_vertex = static_cast<u32>(positions.size() / 4);
        const u32 instance_index = static_cast<u32>(instances.size());
        for (const auto& v : mesh.vertices) {
            positions.insert(positions.end(), {v.position[0], v.position[1], v.position[2], 1.0f});
        }
        instances.push_back({.model = mesh.model_matrix, .info = {mesh.mesh_id, 0, 0, 0}});

        for (size_t i = 0; i < count; ++i) {
            const auto& m = local[i];
            const meshopt_Bounds b = meshopt_computeMeshletBounds(
                &local_vertices[m.vertex_offset], &local_triangles[m.triangle_offset],
                m.triangle_count, mesh.vertices[0].position.data(), mesh.vertices.size(),
                sizeof(asset::Vertex));

            const u32 vertex_offset = static_cast<u32>(out_vertices.size());
            const u32 triangle_offset = static_cast<u32>(out_triangles.size());
            for (u32 k = 0; k < m.vertex_count; ++k) {
                out_vertices.push_back(base_vertex + local_vertices[m.vertex_offset + k]);
            }
            for (u32 t = 0; t < m.triangle_count; ++t) {
                const unsigned char* tri = &local_triangles[m.triangle_offset + t * 3];
                out_triangles.push_back(u32{tri[0]} | (u32{tri[1]} << 8) | (u32{tri[2]} << 16));
            }
            // cutoff_s8 == 127 marks a degenerate cone; > 1 disables cone culling in the shader.
            const f32 cutoff = b.cone_cutoff_s8 == 127 ? 2.0f : b.cone_cutoff;
            gpu_meshlets.push_back({
                .ranges = {vertex_offset, triangle_offset, m.vertex_count, m.triangle_count},
                .instance = {instance_index, 0, 0, 0},
                .sphere = {b.center[0], b.center[1], b.center[2], b.radius},
                .cone_axis_cutoff = {b.cone_axis[0], b.cone_axis[1], b.cone_axis[2], cutoff},
                .cone_apex = {b.cone_apex[0], b.cone_apex[1], b.cone_apex[2], 0.0f},
            });
            cpu_meshlets.push_back({
                .vertex_offset = vertex_offset,
                .triangle_offset = triangle_offset,
                .vertex_count = m.vertex_count,
                .triangle_count = m.triangle_count,
                .bounding_sphere = {b.center[0], b.center[1], b.center[2], b.radius},
            });
            total_triangles += m.triangle_count;
        }
    }
    if (gpu_meshlets.size() > im.desc.max_meshlets) {
        return make_error(ErrorCode::InvalidArgument, "Meshlet count exceeds MeshletPipelineDesc::max_meshlets.");
    }

    device.wait_idle();
    im.release_geometry();
    const u32 count = static_cast<u32>(gpu_meshlets.size());
    struct Upload { rhi::BufferHandle* dst; std::span<const u8> data; const char* name; };
    const Upload uploads[] = {
        {&im.meshlet_buf, bytes_of(gpu_meshlets), "meshlets"},
        {&im.vertex_buf, bytes_of(positions), "meshlet_vertices_pos"},
        {&im.meshlet_vertex_buf, bytes_of(out_vertices), "meshlet_vertex_indices"},
        {&im.meshlet_triangle_buf, bytes_of(out_triangles), "meshlet_triangles"},
        {&im.instance_buf, bytes_of(instances), "meshlet_instances"},
    };
    for (const auto& u : uploads) {
        auto buf = make_storage_buffer(device, u.data, u.name);
        if (!buf) {
            im.release_geometry();
            return std::unexpected(buf.error());
        }
        *u.dst = *buf;
    }
    for (auto* list : {&im.list_a, &im.list_b}) {
        auto buf = device.create_buffer({.size_bytes = u64{count} * 4, .storage_buffer = true,
                                         .debug_name = "meshlet_visible_list"});
        if (!buf) {
            im.release_geometry();
            return std::unexpected(buf.error());
        }
        *list = *buf;
    }
    im.cpu_meshlets = std::move(cpu_meshlets);
    im.meshlet_count = count;
    im.stats = {};
    im.stats.meshlets_total = count;
    return MeshletBuildResult{.meshlet_count = count, .total_triangles = total_triangles};
}

} // namespace yr::render
