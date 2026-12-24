#include "yunreal/render/soft_ray_scene.hpp"

#include "yunreal/asset/mesh_lod.hpp"
#include "yunreal/core/jobs.hpp"
#include "yunreal/core/log.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <map>
#include <thread>
#include <taskflow/taskflow.hpp>

namespace yr::render {

namespace {

struct InstanceGpu {
    std::array<std::array<f32, 4>, 3> world_to_object{}; // rows
    u32 node_base = 0;
    u32 tri_base = 0;
    u32 material = 0;
    u32 pad = 0;
};
static_assert(sizeof(InstanceGpu) == 64);

struct MaterialGpu { // RtInstanceGpu (rtl_common.slang)
    std::array<f32, 4> albedo{};
    std::array<f32, 4> emissive{};
    std::array<f32, 4> params{};
};

/// Inverse of an affine column-major matrix as three rows; false when singular.
bool inverse_rows(const std::array<f32, 16>& m, std::array<std::array<f32, 4>, 3>& out) noexcept {
    const auto at = [&](usize r, usize c) { return static_cast<f64>(m[c * 4 + r]); };
    const f64 c00 = at(1, 1) * at(2, 2) - at(1, 2) * at(2, 1);
    const f64 c01 = at(1, 2) * at(2, 0) - at(1, 0) * at(2, 2);
    const f64 c02 = at(1, 0) * at(2, 1) - at(1, 1) * at(2, 0);
    const f64 det = at(0, 0) * c00 + at(0, 1) * c01 + at(0, 2) * c02;
    if (!std::isfinite(det) || std::abs(det) < 1e-18) return false;
    const f64 inv = 1.0 / det;
    const f64 r[3][3] = {
        {c00 * inv, (at(0, 2) * at(2, 1) - at(0, 1) * at(2, 2)) * inv, (at(0, 1) * at(1, 2) - at(0, 2) * at(1, 1)) * inv},
        {c01 * inv, (at(0, 0) * at(2, 2) - at(0, 2) * at(2, 0)) * inv, (at(0, 2) * at(1, 0) - at(0, 0) * at(1, 2)) * inv},
        {c02 * inv, (at(0, 1) * at(2, 0) - at(0, 0) * at(2, 1)) * inv, (at(0, 0) * at(1, 1) - at(0, 1) * at(1, 0)) * inv},
    };
    for (usize i = 0; i < 3; ++i) {
        for (usize j = 0; j < 3; ++j) out[i][j] = static_cast<f32>(r[i][j]);
        out[i][3] = static_cast<f32>(-(r[i][0] * at(0, 3) + r[i][1] * at(1, 3) + r[i][2] * at(2, 3)));
    }
    return true;
}

std::array<f32, 6> world_box(const SoftBvhNode& root, const std::array<f32, 16>& m) noexcept {
    std::array<f32, 6> out{};
    for (usize r = 0; r < 3; ++r) {
        f32 c = m[12 + r];
        f32 e = 0.0f;
        for (usize k = 0; k < 3; ++k) {
            c += m[k * 4 + r] * 0.5f * (root.lo[k] + root.hi[k]);
            e += std::abs(m[k * 4 + r]) * 0.5f * (root.hi[k] - root.lo[k]);
        }
        e += 1e-4f + std::abs(c) * 1e-6f; // flat meshes keep a hittable box
        out[r] = c - e;
        out[r + 3] = c + e;
    }
    return out;
}

} // namespace

struct SoftRayScene::Impl {
    struct Mesh {
        SoftBvh bvh;
        std::future<SoftBvh> pending;
        bool ready = false;
        bool placed = false; ///< has a range in the GPU buffers
        u32 node_base = 0;
        u32 tri_base = 0;
        u64 last_used = 0;
    };
    std::map<u64, Mesh> meshes;
    SoftRayBuffers buffers;
    SoftRaySceneStats stats;
    u64 tick = 0;
    u32 node_capacity = 0;
    u32 tri_capacity = 0;
    u32 node_cursor = 0;
    u32 tri_cursor = 0;
    u32 instance_capacity = 0;
    std::vector<u8> uploaded; ///< bytes of the instance tables on the GPU: unchanged = no upload
    bool warned_budget = false;
    std::unique_ptr<JobSystem> jobs; // last: joined before the meshes go

    static SoftBvh build(const asset::MeshAsset& mesh, u32 max_triangles) {
        if (mesh.indices.size() / 3 > max_triangles) {
            const auto simplified = asset::simplify_indices(mesh, max_triangles);
            return build_soft_bvh(mesh, simplified);
        }
        return build_soft_bvh(mesh, mesh.indices);
    }

    void request(u64 key, const asset::MeshAsset& source, const SoftRaySceneDesc& desc) {
        Mesh& m = meshes[key];
        if (!jobs) {
            jobs = std::make_unique<JobSystem>(std::clamp(std::thread::hardware_concurrency() / 4u, 1u, 4u));
        }
        // The worker outlives this call when builds are not waited for: it owns what it reads.
        auto copy = std::make_shared<asset::MeshAsset>();
        copy->vertices = source.vertices;
        copy->indices = source.indices;
        m.pending = jobs->executor().async([copy, cap = desc.max_mesh_triangles] { return build(*copy, cap); });
    }

    Result<void> make_buffer(rhi::IRhiDevice& device, rhi::BufferHandle& h, u64 bytes, const char* name) {
        if (h.is_valid()) device.destroy_buffer(h);
        h = {};
        auto b = device.create_buffer({.size_bytes = bytes, .storage_buffer = true, .debug_name = name});
        if (!b) return std::unexpected(b.error());
        h = *b;
        return {};
    }

    /// Gives every ready mesh a buffer range. Growing (or too much garbage) repacks everything.
    Result<void> place_meshes(rhi::IRhiDevice& device) {
        u32 nodes = 0;
        u32 tris = 0;
        bool missing = false;
        for (const auto& [key, m] : meshes) {
            if (!m.ready || m.bvh.nodes.empty()) continue;
            nodes += static_cast<u32>(m.bvh.nodes.size());
            tris += static_cast<u32>(m.bvh.triangles.size());
            missing = missing || !m.placed;
        }
        stats.nodes = nodes;
        stats.triangles = tris;
        if (!missing) return {};
        u32 new_nodes = 0;
        u32 new_tris = 0;
        for (const auto& [key, m] : meshes) {
            if (!m.ready || m.placed || m.bvh.nodes.empty()) continue;
            new_nodes += static_cast<u32>(m.bvh.nodes.size());
            new_tris += static_cast<u32>(m.bvh.triangles.size());
        }
        if (node_cursor + new_nodes > node_capacity || tri_cursor + new_tris > tri_capacity) {
            node_capacity = (std::max)(nodes + nodes / 2u, 1024u);
            tri_capacity = (std::max)(tris + tris / 2u, 1024u);
            if (auto r = make_buffer(device, buffers.nodes, u64{node_capacity} * sizeof(SoftBvhNode), "soft_bvh_nodes"); !r) return r;
            if (auto r = make_buffer(device, buffers.triangles, u64{tri_capacity} * sizeof(SoftBvhTriangle), "soft_bvh_tris"); !r) return r;
            node_cursor = tri_cursor = 0;
            for (auto& [key, m] : meshes) m.placed = false;
        }
        for (auto& [key, m] : meshes) {
            if (!m.ready || m.placed || m.bvh.nodes.empty()) continue;
            const auto bytes = [](const auto& v) {
                return std::span<const u8>(reinterpret_cast<const u8*>(v.data()), v.size() * sizeof(v[0]));
            };
            if (auto r = device.upload_buffer(buffers.nodes, bytes(m.bvh.nodes), u64{node_cursor} * sizeof(SoftBvhNode)); !r) return r;
            if (auto r = device.upload_buffer(buffers.triangles, bytes(m.bvh.triangles), u64{tri_cursor} * sizeof(SoftBvhTriangle)); !r) return r;
            m.node_base = node_cursor;
            m.tri_base = tri_cursor;
            m.placed = true;
            node_cursor += static_cast<u32>(m.bvh.nodes.size());
            tri_cursor += static_cast<u32>(m.bvh.triangles.size());
        }
        return {};
    }
};

SoftRayScene::SoftRayScene() : impl_(std::make_unique<Impl>()) {}
SoftRayScene::~SoftRayScene() = default;
const SoftRayBuffers& SoftRayScene::buffers() const noexcept { return impl_->buffers; }
const SoftRaySceneStats& SoftRayScene::stats() const noexcept { return impl_->stats; }

Result<void> SoftRayScene::update(rhi::IRhiDevice& device, std::span<const SoftRayInstance> instances,
                                  const std::array<f32, 3>& camera, const SoftRaySceneDesc& desc) {
    const auto t0 = std::chrono::steady_clock::now();
    auto& s = *impl_;
    ++s.tick;
    for (const auto& i : instances) {
        if (!i.mesh) return make_error(ErrorCode::InvalidArgument, "SoftRayInstance needs a mesh.");
        if (!s.meshes.contains(i.mesh_key)) s.request(i.mesh_key, *i.mesh, desc);
        s.meshes[i.mesh_key].last_used = s.tick;
    }
    // Meshes no instance used for a while go; their GPU range is reclaimed by the next repack.
    std::erase_if(s.meshes, [&](const auto& e) { return e.second.ready && s.tick - e.second.last_used > 600u; });
    s.stats.pending_meshes = 0;
    u32 budget = desc.max_total_triangles;
    for (auto& [key, m] : s.meshes) {
        if (!m.ready && (desc.wait_for_builds ||
                         m.pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready)) {
            m.bvh = m.pending.get();
            m.ready = true;
        }
        if (!m.ready) {
            ++s.stats.pending_meshes;
            continue;
        }
        const u32 tris = static_cast<u32>(m.bvh.triangles.size());
        if (tris > budget) {
            if (!s.warned_budget) {
                log_warn("Software ray scene: triangle budget reached, some meshes do not take part in probe GI.");
                s.warned_budget = true;
            }
            m.bvh = {};
            m.placed = false;
            continue;
        }
        budget -= tris;
    }
    if (auto r = s.place_meshes(device); !r) return r;

    // Instances whose mesh is ready, largest on screen first when over the cap.
    struct Candidate {
        u32 source = 0;
        f32 score = 0.0f;
        std::array<f32, 6> box{};
        std::array<std::array<f32, 4>, 3> inverse{};
    };
    std::vector<Candidate> picked;
    picked.reserve(instances.size());
    for (u32 i = 0; i < instances.size(); ++i) {
        const auto& m = s.meshes[instances[i].mesh_key];
        Candidate c{.source = i};
        if (!m.placed || !inverse_rows(instances[i].model_matrix, c.inverse)) continue;
        c.box = world_box(m.bvh.nodes.front(), instances[i].model_matrix);
        f32 radius2 = 0.0f;
        f32 dist2 = 0.0f;
        for (usize a = 0; a < 3; ++a) {
            const f32 e = 0.5f * (c.box[a + 3] - c.box[a]);
            const f32 d = 0.5f * (c.box[a + 3] + c.box[a]) - camera[a];
            radius2 += e * e;
            dist2 += d * d;
        }
        if (!std::isfinite(radius2 + dist2)) continue;
        c.score = radius2 / (std::max)(dist2, 1e-3f);
        picked.push_back(c);
    }
    s.stats.instances_dropped = 0;
    if (picked.size() > desc.max_instances) {
        s.stats.instances_dropped = static_cast<u32>(picked.size() - desc.max_instances);
        std::nth_element(picked.begin(), picked.begin() + desc.max_instances, picked.end(),
                         [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
        picked.resize(desc.max_instances);
        std::ranges::sort(picked, {}, &Candidate::source);
    }
    const u32 count = static_cast<u32>(picked.size());
    s.buffers.instance_count = count;
    s.stats.instances = count;
    s.stats.meshes = static_cast<u32>(s.meshes.size());
    if (count > 0) {
        std::vector<MaterialGpu> materials(count);
        std::vector<InstanceGpu> source(count);
        std::vector<std::array<f32, 6>> boxes(count);
        for (u32 i = 0; i < count; ++i) {
            const SoftRayInstance& in = instances[picked[i].source];
            const auto& m = s.meshes[in.mesh_key];
            source[i] = {.world_to_object = picked[i].inverse, .node_base = m.node_base, .tri_base = m.tri_base, .material = i};
            materials[i] = {.albedo = {in.base_color[0], in.base_color[1], in.base_color[2], 1.0f},
                            .emissive = {in.emissive[0], in.emissive[1], in.emissive[2], 0.0f},
                            .params = {in.roughness, in.metallic, 0.0f, 0.0f}};
            boxes[i] = picked[i].box;
        }
        std::vector<u8> bytes(count * (sizeof(InstanceGpu) + sizeof(MaterialGpu)));
        std::memcpy(bytes.data(), source.data(), count * sizeof(InstanceGpu));
        std::memcpy(bytes.data() + count * sizeof(InstanceGpu), materials.data(), count * sizeof(MaterialGpu));
        if (bytes != s.uploaded) {
            if (count > s.instance_capacity) {
                s.instance_capacity = (std::max)(count + count / 2u, 64u);
                const u64 cap = s.instance_capacity;
                if (auto r = s.make_buffer(device, s.buffers.instances, cap * sizeof(InstanceGpu), "soft_instances"); !r) return r;
                if (auto r = s.make_buffer(device, s.buffers.materials, cap * sizeof(MaterialGpu), "soft_materials"); !r) return r;
                if (auto r = s.make_buffer(device, s.buffers.top_nodes, cap * 2u * sizeof(SoftBvhNode), "soft_top_nodes"); !r) return r;
            }
            std::vector<u32> order;
            const auto nodes = build_soft_bvh_boxes(boxes, order);
            std::vector<InstanceGpu> sorted(count);
            for (u32 i = 0; i < count; ++i) sorted[i] = source[order[i]];
            const auto upload = [&](rhi::BufferHandle h, const auto& v) {
                return device.upload_buffer(h, std::span<const u8>(reinterpret_cast<const u8*>(v.data()), v.size() * sizeof(v[0])));
            };
            if (auto r = upload(s.buffers.top_nodes, nodes); !r) return r;
            if (auto r = upload(s.buffers.instances, sorted); !r) return r;
            if (auto r = upload(s.buffers.materials, materials); !r) return r;
            s.uploaded = std::move(bytes);
        }
    }
    s.stats.gpu_bytes = u64{s.node_capacity} * sizeof(SoftBvhNode) + u64{s.tri_capacity} * sizeof(SoftBvhTriangle) +
                        u64{s.instance_capacity} * (sizeof(InstanceGpu) + sizeof(MaterialGpu) + 2u * sizeof(SoftBvhNode));
    s.stats.update_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return {};
}

void SoftRayScene::destroy(rhi::IRhiDevice& device) {
    auto& s = *impl_;
    bool any = false;
    for (rhi::BufferHandle* b : {&s.buffers.nodes, &s.buffers.triangles, &s.buffers.top_nodes, &s.buffers.instances, &s.buffers.materials}) {
        if (!b->is_valid()) continue;
        if (!any) device.wait_idle();
        any = true;
        device.destroy_buffer(*b);
    }
    impl_ = std::make_unique<Impl>();
}

} // namespace yr::render
