#pragma once

// Phase G2-a: Debug line batcher + lazy GPU renderer (shaders/editor/debug_lines.slang) with
// hardware depth-test toggle against the scene's reversed-Z D32_FLOAT depth buffer.
// Supports Jolt physics colliders, Recast/Detour NavMesh polygons, Directional/Point lights,
// and entity bounds/gizmos. Zero GPU resources or per-frame work when disabled or empty.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/rhi/rhi_command_list.hpp"
#include "yunreal/rhi/rhi_device.hpp"
#include "yunreal/rhi/rhi_types.hpp"

#include <array>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace yr::physics {
class PhysicsWorld;
}
namespace yr::nav {
class NavMesh;
}

namespace yr::editor_overlay {

/// GPU-layout debug line segment (32 bytes, matches DebugLineGpu in shaders/editor/debug_lines.slang).
struct DebugLineSegment {
    std::array<f32, 3> p0{0.0f, 0.0f, 0.0f};
    u32 color0_rgba = 0xFFFFFFFFu;
    std::array<f32, 3> p1{0.0f, 0.0f, 0.0f};
    u32 color1_rgba = 0xFFFFFFFFu;
};
static_assert(sizeof(DebugLineSegment) == 32u, "DebugLineSegment must be 32 bytes.");

[[nodiscard]] constexpr u32 pack_rgba8(u8 r, u8 g, u8 b, u8 a = 255u) noexcept {
    return (static_cast<u32>(r) << 24u) | (static_cast<u32>(g) << 16u) |
           (static_cast<u32>(b) << 8u) | static_cast<u32>(a);
}

struct DebugDrawFlags {
    bool physics = false;
    bool navmesh = false;
    bool lights = false;
    bool bounds = true;
    /// True = depth-test scene debug lines against the reversed-Z D32_FLOAT depth buffer.
    /// False = X-ray mode (lines draw over all geometry).
    bool depth_test = true;
    f32 line_width_px = 1.75f;
};

struct DebugLineRenderStats {
    u32 depth_tested_segments = 0;
    u32 overlay_segments = 0;
    u32 draw_calls = 0;
    bool used_hardware_depth = false;
};

/// CPU line segment accumulator separated into depth-tested and always-on-top overlay buckets.
class DebugLineBatcher {
public:
    void clear() noexcept {
        depth_lines_.clear();
        overlay_lines_.clear();
    }

    void reserve(usize depth_count, usize overlay_count = 0u) {
        depth_lines_.reserve(depth_count);
        overlay_lines_.reserve(overlay_count);
    }

    void add_line(const Vec3& a, const Vec3& b, u32 color_rgba, bool overlay = false);
    void add_line_gradient(const Vec3& a, u32 color_a, const Vec3& b, u32 color_b, bool overlay = false);
    void add_aabb(const Vec3& min_pt, const Vec3& max_pt, u32 color_rgba, bool overlay = false);
    void add_obb(const Vec3& center, const Mat4& rotation, const Vec3& half_extents,
                 u32 color_rgba, bool overlay = false);
    void add_circle(const Vec3& center, const Vec3& axis_u, const Vec3& axis_v, f32 radius,
                    u32 color_rgba, u32 segments = 24u, bool overlay = false);
    void add_sphere(const Vec3& center, f32 radius, u32 color_rgba, u32 segments = 24u,
                    bool overlay = false);
    void add_arrow(const Vec3& origin, const Vec3& tip, u32 color_rgba, f32 head_ratio = 0.2f,
                   bool overlay = false);
    void add_axes(const Vec3& origin, const Mat4& rotation, f32 length, bool overlay = true);

    [[nodiscard]] std::span<const DebugLineSegment> depth_lines() const noexcept { return depth_lines_; }
    [[nodiscard]] std::span<const DebugLineSegment> overlay_lines() const noexcept { return overlay_lines_; }
    [[nodiscard]] usize total_segments() const noexcept { return depth_lines_.size() + overlay_lines_.size(); }

private:
    std::vector<DebugLineSegment> depth_lines_;
    std::vector<DebugLineSegment> overlay_lines_;
};

/// Populates debug lines from Jolt PhysicsWorld + ECS primitive colliders.
u32 collect_physics_debug_lines(const ecs::World& world,
                                const physics::PhysicsWorld* physics_world,
                                DebugLineBatcher& batcher);

/// Populates debug lines from a Recast/Detour NavMesh (walkable polygon edges + subtle height bias).
u32 collect_navmesh_debug_lines(const nav::NavMesh* navmesh, DebugLineBatcher& batcher);

/// Populates debug lines for DirectionalLight sun vectors and PointLight range/source spheres.
u32 collect_light_debug_lines(const ecs::World& world, DebugLineBatcher& batcher);

/// Populates wireframe bounds + 6 face handles for the selected entity (or all entities with bounds).
u32 collect_bounds_debug_lines(const ecs::World& world,
                               std::string_view selected_entity_id,
                               DebugLineBatcher& batcher);

/// Pure yr::rhi screen-space expanded line renderer with reversed-Z depth test toggle.
class DebugLineRenderer {
public:
    static constexpr u32 kFrameSlots = 3u;

    DebugLineRenderer() = default;
    ~DebugLineRenderer() = default;

    DebugLineRenderer(const DebugLineRenderer&) = delete;
    DebugLineRenderer& operator=(const DebugLineRenderer&) = delete;

    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device,
                                          const std::filesystem::path& shader_root = {});
    void destroy(rhi::IRhiDevice& device);
    [[nodiscard]] bool is_initialized() const noexcept { return initialized_; }

    /// Renders batched lines onto `color_target` (preserving existing scene pixels).
    /// When `depth_test_enabled` is true and `depth_target` is valid, depth-bucket lines test
    /// against `depth_target` (reversed-Z GreaterOrEqual, depth_write = false).
    [[nodiscard]] Result<DebugLineRenderStats> render(
        rhi::IRhiDevice& device,
        rhi::TextureHandle color_target,
        rhi::Format color_format,
        rhi::TextureHandle depth_target,
        u32 width,
        u32 height,
        const std::array<f32, 16>& view_proj,
        const DebugLineBatcher& batcher,
        bool depth_test_enabled,
        f32 line_width_px = 1.75f);

private:
    struct FrameSlot {
        rhi::BufferHandle ubo{};
        rhi::BufferHandle line_ssbo{};
        u64 ssbo_capacity_bytes = 0;
        u64 last_submit_epoch = 0;
    };

    struct RetiredBuffer {
        rhi::BufferHandle handle{};
        u64 retire_after_epoch = 0;
    };

    [[nodiscard]] Result<rhi::PipelineHandle> get_or_create_pipeline(
        rhi::IRhiDevice& device,
        rhi::Format color_format,
        bool with_depth_test);
    [[nodiscard]] Result<void> ensure_line_buffer(rhi::IRhiDevice& device,
                                                  FrameSlot& slot,
                                                  u64 required_bytes);
    void collect_retired(rhi::IRhiDevice& device);

    bool initialized_ = false;
    rhi::ShaderHandle vs_shader_{};
    rhi::ShaderHandle fs_shader_{};
    std::unordered_map<u64, rhi::PipelineHandle> pipelines_;
    std::array<FrameSlot, kFrameSlots> slots_{};
    u32 slot_cursor_ = 0;
    std::vector<RetiredBuffer> retired_;
    std::unique_ptr<rhi::IRhiCommandList> cmd_list_;
};

} // namespace yr::editor_overlay
