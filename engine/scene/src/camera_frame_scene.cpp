#include "camera_frame_math.hpp"

#include <algorithm>
#include <cmath>

namespace yr::scene {

namespace {

[[nodiscard]] const ecs::SceneComponents* components_of(const ecs::SceneEntityDesc& e) {
    return e.components ? &*e.components : (e.overrides ? &*e.overrides : nullptr);
}

[[nodiscard]] std::array<f32, 3> half_extents(const ecs::SceneComponents& c, const ecs::Transform& t) {
    // Unit-box convention shared with scene authoring: the mesh spans scale/2 per axis unless a
    // Collider says otherwise.
    const std::array<f32, 3> s{std::abs(t.scale[0]), std::abs(t.scale[1]), std::abs(t.scale[2])};
    if (!c.collider) {
        return {s[0] * 0.5f, s[1] * 0.5f, s[2] * 0.5f};
    }
    const ecs::Collider& col = *c.collider;
    if (col.shape == "sphere") {
        return {col.radius * s[0], col.radius * s[1], col.radius * s[2]};
    }
    if (col.shape == "capsule") {
        return {col.radius * s[0], (std::max)(col.height * 0.5f, col.radius) * s[1], col.radius * s[2]};
    }
    return {std::abs(col.half_extents[0]) * s[0], std::abs(col.half_extents[1]) * s[1],
            std::abs(col.half_extents[2]) * s[2]};
}

[[nodiscard]] bool has_body(const ecs::SceneComponents& c) {
    return !c.terrain && (c.mesh_renderer || c.collider);
}

/// Large flat slabs (floors, water planes) are ground, not subjects.
[[nodiscard]] bool is_ground_like(const FrameQaBox& b) {
    const f32 sx = b.max[0] - b.min[0];
    const f32 sy = b.max[1] - b.min[1];
    const f32 sz = b.max[2] - b.min[2];
    const f32 wide = (std::max)(sx, sz);
    return wide > 30.0f || (sy < 0.5f && wide > 8.0f);
}

} // namespace

std::optional<FrameQaBox> entity_world_box(const ecs::SceneEntityDesc& entity) {
    const ecs::SceneComponents* c = components_of(entity);
    if (!c || !c->transform) {
        return std::nullopt;
    }
    const ecs::Transform& t = *c->transform;
    const auto half = half_extents(*c, t);
    std::array<f64, 3> reach{};
    for (usize axis = 0; axis < 3; ++axis) {
        std::array<f64, 3> unit{};
        unit[axis] = 1.0;
        const frameqa::V3 col = frameqa::rotate_yxz(unit, t.rotation_euler_deg);
        for (usize row = 0; row < 3; ++row) {
            reach[row] += std::abs(col[row]) * half[axis];
        }
    }
    FrameQaBox box{.id = entity.id};
    for (usize i = 0; i < 3; ++i) {
        box.min[i] = t.position[i] - static_cast<f32>(reach[i]);
        box.max[i] = t.position[i] + static_cast<f32>(reach[i]);
    }
    return box;
}

Result<FrameQaScene> collect_frame_qa_scene(const ecs::SceneDocument& doc,
                                            const std::vector<std::string>& target_ids,
                                            TerrainHeightFn terrain_height) {
    FrameQaScene scene;
    scene.terrain_height = std::move(terrain_height);
    for (const auto& e : doc.entities) {
        const ecs::SceneComponents* c = components_of(e);
        if (!c || !has_body(*c)) {
            continue;
        }
        const auto box = entity_world_box(e);
        if (!box) {
            continue;
        }
        scene.obstacles.push_back(*box);
        const bool visible = !c->mesh_renderer || c->mesh_renderer->visible;
        if (target_ids.empty() && c->mesh_renderer && visible && !is_ground_like(*box)) {
            scene.targets.push_back(*box);
        }
    }
    for (const std::string& id : target_ids) {
        const auto it = std::ranges::find(doc.entities, id, &ecs::SceneEntityDesc::id);
        const auto box = it == doc.entities.end() ? std::nullopt : entity_world_box(*it);
        if (!box) {
            return make_error(ErrorCode::NotFound, "Target entity not found or has no Transform: " + id);
        }
        scene.targets.push_back(*box);
    }
    if (scene.targets.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "No target entities: name them in target_entities or add visible props.");
    }
    return scene;
}

Result<FrameQaCameraRef> find_frame_qa_camera(const ecs::SceneDocument& doc, std::string_view entity_id) {
    std::optional<FrameQaCameraRef> found;
    for (const auto& e : doc.entities) {
        const ecs::SceneComponents* c = components_of(e);
        if (!c || !c->camera || !c->transform) {
            continue;
        }
        if (!entity_id.empty()) {
            if (e.id != entity_id) {
                continue;
            }
        } else if (found && !c->camera->primary) {
            continue;
        }
        found = FrameQaCameraRef{.entity = e.id,
                                 .pose = {.position = c->transform->position,
                                          .rotation_euler_deg = c->transform->rotation_euler_deg,
                                          .fov_deg = c->camera->fov_deg,
                                          .near_plane = c->camera->near_plane}};
    }
    if (!found) {
        return make_error(ErrorCode::NotFound, entity_id.empty()
                                                   ? "The scene has no camera entity."
                                                   : "Camera entity not found: " + std::string(entity_id));
    }
    return *found;
}

} // namespace yr::scene
