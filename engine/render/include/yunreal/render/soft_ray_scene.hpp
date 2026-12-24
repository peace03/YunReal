#pragma once

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>
#include <span>
#include <vector>

namespace yr::render {

/// Phase G4-c: triangle BVH traced by compute shaders on GPUs without ray query
/// (shaders/rt/soft_trace.slang mirrors both structs).
struct SoftBvhNode {
    std::array<f32, 3> lo{};
    u32 first = 0; ///< leaf: first triangle / instance; inner: left child (right child = first + 1)
    std::array<f32, 3> hi{};
    u32 count = 0; ///< 0 = inner node
};
static_assert(sizeof(SoftBvhNode) == 32);

struct SoftBvhTriangle {
    std::array<f32, 4> v0{};
    std::array<f32, 4> e1{};
    std::array<f32, 4> e2{};
};
static_assert(sizeof(SoftBvhTriangle) == 48);

struct SoftBvh {
    std::vector<SoftBvhNode> nodes; ///< nodes[0] is the root; empty = no triangles
    std::vector<SoftBvhTriangle> triangles;
    [[nodiscard]] u32 max_depth() const;
};

/// Tree depth never exceeds this: the shader's fixed traversal stack always fits.
inline constexpr u32 kSoftBvhMaxDepth = 30;

/// Binned SAH build. Triangles with an index out of range or non-finite positions are dropped.
[[nodiscard]] SoftBvh build_soft_bvh(const asset::MeshAsset& mesh, std::span<const u32> indices);

/// Boxes (min xyz, max xyz) -> nodes whose leaves index `order` (the box permutation).
[[nodiscard]] std::vector<SoftBvhNode> build_soft_bvh_boxes(std::span<const std::array<f32, 6>> boxes,
                                                            std::vector<u32>& order);

/// One traced mesh instance. `mesh` is read only during update().
struct SoftRayInstance {
    u64 mesh_key = 0; ///< identifies the geometry (generational vertex buffer handle)
    const asset::MeshAsset* mesh = nullptr;
    std::array<f32, 16> model_matrix{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; ///< column-major
    std::array<f32, 3> base_color{1.0f, 1.0f, 1.0f};
    std::array<f32, 3> emissive{0.0f, 0.0f, 0.0f};
    f32 roughness = 0.5f;
    f32 metallic = 0.0f;
};

struct SoftRaySceneDesc {
    u32 max_mesh_triangles = 32768;    ///< larger meshes are simplified first (meshoptimizer)
    u32 max_total_triangles = 1000000; ///< meshes past this budget are left out (logged once)
    u32 max_instances = 8192;          ///< the largest (radius / camera distance) are kept
    bool wait_for_builds = true;       ///< false: a mesh joins the scene when its worker finishes
};

struct SoftRaySceneStats {
    u32 meshes = 0;
    u32 pending_meshes = 0;
    u32 instances = 0;
    u32 triangles = 0;
    u32 nodes = 0;
    u32 instances_dropped = 0; ///< over a budget this frame
    u64 gpu_bytes = 0;
    f64 update_ms = 0.0; ///< CPU time of the last update()
};

/// GPU buffers the software trace binds; invalid nodes = no mesh instance this frame.
struct SoftRayBuffers {
    rhi::BufferHandle nodes{};
    rhi::BufferHandle triangles{};
    rhi::BufferHandle top_nodes{};
    rhi::BufferHandle instances{};
    rhi::BufferHandle materials{};
    u32 instance_count = 0;
};

/// Two-level BVH of the scene for software ray tracing: one tree per mesh, built once on workers,
/// plus a tree over the instances rebuilt only when they change.
class SoftRayScene {
public:
    SoftRayScene();
    ~SoftRayScene();
    SoftRayScene(const SoftRayScene&) = delete;
    SoftRayScene& operator=(const SoftRayScene&) = delete;

    [[nodiscard]] Result<void> update(rhi::IRhiDevice& device, std::span<const SoftRayInstance> instances,
                                      const std::array<f32, 3>& camera, const SoftRaySceneDesc& desc = {});
    [[nodiscard]] const SoftRayBuffers& buffers() const noexcept;
    [[nodiscard]] const SoftRaySceneStats& stats() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
