#include "yunreal/editor_overlay/debug_line_batcher.hpp"

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/transform_math.hpp"

#ifdef YR_OVERLAY_HAS_PHASE3
#include "yunreal/navigation/navmesh.hpp"
#include "yunreal/physics/physics_world.hpp"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace yr::editor_overlay {

namespace {

constexpr f32 kTwoPi = 2.0f * std::numbers::pi_v<f32>;

constexpr std::array<std::array<usize, 2>, 12> kBoxEdges = {{
    {0, 1}, {1, 2}, {2, 3}, {3, 0},
    {4, 5}, {5, 6}, {6, 7}, {7, 4},
    {0, 4}, {1, 5}, {2, 6}, {3, 7},
}};

[[nodiscard]] u32 color_from_rgb_f32(const std::array<f32, 3>& rgb, u8 alpha = 235u) noexcept {
    const auto to_u8 = [](f32 v) -> u8 {
        const f32 c = std::clamp(v, 0.0f, 1.0f);
        return static_cast<u8>(std::lround(c * 255.0f));
    };
    return pack_rgba8(to_u8(rgb[0]), to_u8(rgb[1]), to_u8(rgb[2]), alpha);
}

} // namespace

void DebugLineBatcher::add_line(const Vec3& a, const Vec3& b, u32 color_rgba, bool overlay) {
    add_line_gradient(a, color_rgba, b, color_rgba, overlay);
}

void DebugLineBatcher::add_line_gradient(const Vec3& a, u32 color_a, const Vec3& b, u32 color_b,
                                         bool overlay) {
    auto& dst = overlay ? overlay_lines_ : depth_lines_;
    dst.push_back(DebugLineSegment{
        .p0 = {a.x, a.y, a.z},
        .color0_rgba = color_a,
        .p1 = {b.x, b.y, b.z},
        .color1_rgba = color_b,
    });
}

void DebugLineBatcher::add_aabb(const Vec3& min_pt, const Vec3& max_pt, u32 color_rgba,
                                bool overlay) {
    const std::array<Vec3, 8> corners = {{
        {min_pt.x, min_pt.y, min_pt.z},
        {max_pt.x, min_pt.y, min_pt.z},
        {max_pt.x, max_pt.y, min_pt.z},
        {min_pt.x, max_pt.y, min_pt.z},
        {min_pt.x, min_pt.y, max_pt.z},
        {max_pt.x, min_pt.y, max_pt.z},
        {max_pt.x, max_pt.y, max_pt.z},
        {min_pt.x, max_pt.y, max_pt.z},
    }};
    for (const auto& e : kBoxEdges) {
        add_line(corners[e[0]], corners[e[1]], color_rgba, overlay);
    }
}

void DebugLineBatcher::add_obb(const Vec3& center, const Mat4& rotation, const Vec3& half_extents,
                               u32 color_rgba, bool overlay) {
    const Vec3 ax = Vec3(rotation * Vec4(half_extents.x, 0.0f, 0.0f, 0.0f));
    const Vec3 ay = Vec3(rotation * Vec4(0.0f, half_extents.y, 0.0f, 0.0f));
    const Vec3 az = Vec3(rotation * Vec4(0.0f, 0.0f, half_extents.z, 0.0f));

    const std::array<Vec3, 8> corners = {{
        center - ax - ay - az,
        center + ax - ay - az,
        center + ax + ay - az,
        center - ax + ay - az,
        center - ax - ay + az,
        center + ax - ay + az,
        center + ax + ay + az,
        center - ax + ay + az,
    }};
    for (const auto& e : kBoxEdges) {
        add_line(corners[e[0]], corners[e[1]], color_rgba, overlay);
    }
}

void DebugLineBatcher::add_circle(const Vec3& center, const Vec3& axis_u, const Vec3& axis_v,
                                  f32 radius, u32 color_rgba, u32 segments, bool overlay) {
    const u32 n = (std::max)(8u, segments);
    Vec3 prev = center + axis_u * radius;
    for (u32 i = 1; i <= n; ++i) {
        const f32 ang = (static_cast<f32>(i) / static_cast<f32>(n)) * kTwoPi;
        const Vec3 cur = center + (axis_u * std::cos(ang) + axis_v * std::sin(ang)) * radius;
        add_line(prev, cur, color_rgba, overlay);
        prev = cur;
    }
}

void DebugLineBatcher::add_sphere(const Vec3& center, f32 radius, u32 color_rgba, u32 segments,
                                  bool overlay) {
    add_circle(center, Vec3(1, 0, 0), Vec3(0, 1, 0), radius, color_rgba, segments, overlay);
    add_circle(center, Vec3(1, 0, 0), Vec3(0, 0, 1), radius, color_rgba, segments, overlay);
    add_circle(center, Vec3(0, 1, 0), Vec3(0, 0, 1), radius, color_rgba, segments, overlay);
}

void DebugLineBatcher::add_arrow(const Vec3& origin, const Vec3& tip, u32 color_rgba,
                                 f32 head_ratio, bool overlay) {
    add_line(origin, tip, color_rgba, overlay);
    const Vec3 delta = tip - origin;
    const f32 len = glm::length(delta);
    if (len < 1e-5f) {
        return;
    }
    const Vec3 dir = delta / len;
    const Vec3 ref = (std::abs(dir.y) < 0.9f) ? Vec3(0, 1, 0) : Vec3(1, 0, 0);
    const Vec3 u = glm::normalize(glm::cross(dir, ref));
    const Vec3 v = glm::cross(dir, u);
    const f32 head_len = len * std::clamp(head_ratio, 0.05f, 0.45f);
    const f32 head_rad = head_len * 0.45f;
    const Vec3 base = tip - dir * head_len;
    add_line(tip, base + u * head_rad, color_rgba, overlay);
    add_line(tip, base - u * head_rad, color_rgba, overlay);
    add_line(tip, base + v * head_rad, color_rgba, overlay);
    add_line(tip, base - v * head_rad, color_rgba, overlay);
}

void DebugLineBatcher::add_axes(const Vec3& origin, const Mat4& rotation, f32 length, bool overlay) {
    const Vec3 x = Vec3(rotation * Vec4(length, 0.0f, 0.0f, 0.0f));
    const Vec3 y = Vec3(rotation * Vec4(0.0f, length, 0.0f, 0.0f));
    const Vec3 z = Vec3(rotation * Vec4(0.0f, 0.0f, length, 0.0f));
    add_arrow(origin, origin + x, pack_rgba8(245, 70, 70, 255), 0.18f, overlay);
    add_arrow(origin, origin + y, pack_rgba8(70, 240, 95, 255), 0.18f, overlay);
    add_arrow(origin, origin + z, pack_rgba8(75, 145, 255, 255), 0.18f, overlay);
}

u32 collect_physics_debug_lines(const ecs::World& world,
                                const physics::PhysicsWorld* physics_world,
                                DebugLineBatcher& batcher) {
    const usize before = batcher.total_segments();

    // 1. Live Jolt bodies (mesh/convex AABBs and exact Jolt body poses).
#ifdef YR_OVERLAY_HAS_PHASE3
    if (physics_world != nullptr) {
        const auto lines = physics_world->collect_debug_lines();
        for (const auto& l : lines) {
            batcher.add_line(l.from, l.to, l.color_rgba, false);
        }
    }
#else
    (void)physics_world;
#endif

    // 2. ECS primitive colliders (box, sphere, capsule) with motion-type color coding.
    world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::Collider& col) {
        if (col.shape == "mesh" || col.shape == "convex") {
            return; // Already emitted by Jolt physics_world above.
        }
        u32 color = pack_rgba8(70, 245, 120, 230); // Static: green
        if (col.is_trigger) {
            color = pack_rgba8(255, 230, 75, 230); // Trigger: yellow
        } else if (const auto* rb = e.try_get<ecs::RigidBody>()) {
            if (rb->motion_type == "dynamic") {
                color = pack_rgba8(255, 145, 55, 235); // Dynamic: orange
            } else if (rb->motion_type == "kinematic") {
                color = pack_rgba8(70, 225, 255, 235); // Kinematic: cyan
            }
        }
        const Mat4 world_mat = ecs::world_matrix(e);
        const Vec3 center(world_mat[3]);
        const Mat4 rot = ecs::euler_yxz_deg_to_mat4(tr.rotation_euler_deg);

        if (col.shape == "sphere") {
            batcher.add_sphere(center, (std::max)(0.05f, col.radius), color, 20u, false);
        } else if (col.shape == "capsule") {
            const f32 r = (std::max)(0.05f, col.radius);
            const f32 hh = (std::max)(0.05f, col.height * 0.5f);
            const Vec3 up = Vec3(rot * Vec4(0, hh, 0, 0));
            const Vec3 rx = Vec3(rot * Vec4(1, 0, 0, 0));
            const Vec3 rz = Vec3(rot * Vec4(0, 0, 1, 0));
            batcher.add_circle(center + up, rx, rz, r, color, 16u, false);
            batcher.add_circle(center - up, rx, rz, r, color, 16u, false);
            batcher.add_line(center + up + rx * r, center - up + rx * r, color, false);
            batcher.add_line(center + up - rx * r, center - up - rx * r, color, false);
            batcher.add_line(center + up + rz * r, center - up + rz * r, color, false);
            batcher.add_line(center + up - rz * r, center - up - rz * r, color, false);
        } else {
            const Vec3 he(col.half_extents[0], col.half_extents[1], col.half_extents[2]);
            batcher.add_obb(center, rot, he, color, false);
        }
    });

    return static_cast<u32>(batcher.total_segments() - before);
}

u32 collect_navmesh_debug_lines(const nav::NavMesh* navmesh, DebugLineBatcher& batcher) {
    const usize before = batcher.total_segments();
#ifdef YR_OVERLAY_HAS_PHASE3
    if (navmesh != nullptr && navmesh->valid()) {
        const std::vector<Vec3> tris = navmesh->debug_triangles();
        const u32 edge_color = pack_rgba8(60, 215, 255, 220);
        const Vec3 lift(0.0f, 0.03f, 0.0f);
        for (usize i = 0; i + 2u < tris.size(); i += 3u) {
            const Vec3 a = tris[i] + lift;
            const Vec3 b = tris[i + 1u] + lift;
            const Vec3 c = tris[i + 2u] + lift;
            batcher.add_line(a, b, edge_color, false);
            batcher.add_line(b, c, edge_color, false);
            batcher.add_line(c, a, edge_color, false);
        }
    }
#else
    (void)navmesh;
#endif
    return static_cast<u32>(batcher.total_segments() - before);
}

u32 collect_light_debug_lines(const ecs::World& world, DebugLineBatcher& batcher) {
    const usize before = batcher.total_segments();

    world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::DirectionalLight& dl) {
        const Mat4 wm = ecs::world_matrix(e);
        const Vec3 origin(wm[3]);
        const Mat4 rot = ecs::euler_yxz_deg_to_mat4(tr.rotation_euler_deg);
        const Vec3 dir = glm::normalize(Vec3(rot * Vec4(0.0f, 0.0f, -1.0f, 0.0f)));
        const u32 col = color_from_rgb_f32(dl.color, 255u);
        batcher.add_sphere(origin, 0.35f, col, 16u, false);
        batcher.add_arrow(origin, origin + dir * 2.5f, col, 0.22f, false);
        // Parallel sun ray cluster around origin for clarity.
        const Vec3 ref = (std::abs(dir.y) < 0.9f) ? Vec3(0, 1, 0) : Vec3(1, 0, 0);
        const Vec3 u = glm::normalize(glm::cross(dir, ref)) * 0.45f;
        const Vec3 v = glm::cross(dir, u);
        batcher.add_arrow(origin + u, origin + u + dir * 2.0f, col, 0.18f, false);
        batcher.add_arrow(origin - u, origin - u + dir * 2.0f, col, 0.18f, false);
        batcher.add_arrow(origin + v, origin + v + dir * 2.0f, col, 0.18f, false);
        batcher.add_arrow(origin - v, origin - v + dir * 2.0f, col, 0.18f, false);
    });

    world.raw().each([&](flecs::entity e, const ecs::Transform&, const ecs::PointLight& pl) {
        const Mat4 wm = ecs::world_matrix(e);
        const Vec3 center(wm[3]);
        const u32 core_col = color_from_rgb_f32(pl.color, 255u);
        const u32 range_col = color_from_rgb_f32(pl.color, 130u);
        const f32 inner_r = (std::max)(0.18f, pl.source_radius);
        batcher.add_sphere(center, inner_r, core_col, 14u, false);
        if (pl.radius > inner_r) {
            batcher.add_sphere(center, pl.radius, range_col, 24u, false);
        }
    });

    return static_cast<u32>(batcher.total_segments() - before);
}

u32 collect_bounds_debug_lines(const ecs::World& world,
                               std::string_view selected_entity_id,
                               DebugLineBatcher& batcher) {
    const usize before = batcher.total_segments();
    if (selected_entity_id.empty()) {
        return 0u;
    }

    flecs::entity selected{};
    world.raw().each([&](flecs::entity e) {
        if (selected.is_valid()) return;
        const char* nm = e.name().c_str();
        if (nm && std::string_view(nm) == selected_entity_id) {
            selected = e;
        }
    });
    if (!selected.is_valid() || !selected.has<ecs::Transform>()) {
        return 0u;
    }

    const Mat4 wm = ecs::world_matrix(selected);
    const Vec3 center(wm[3]);
    Vec3 he(0.5f, 0.5f, 0.5f);
    if (const auto* col = selected.try_get<ecs::Collider>()) {
        if (col->shape == "sphere") {
            he = Vec3(col->radius);
        } else {
            he = Vec3(col->half_extents[0], col->half_extents[1], col->half_extents[2]);
        }
    } else if (const auto* tr = selected.try_get<ecs::Transform>()) {
        he = Vec3(std::abs(tr->scale[0]) * 0.5f,
                  std::abs(tr->scale[1]) * 0.5f,
                  std::abs(tr->scale[2]) * 0.5f);
    }
    he = glm::max(he, Vec3(0.05f));

    const u32 bounds_col = pack_rgba8(255, 215, 70, 245);
    batcher.add_aabb(center - he, center + he, bounds_col, false);
    return static_cast<u32>(batcher.total_segments() - before);
}

} // namespace yr::editor_overlay
