#include "yunreal/editor_overlay/gizmo_controller.hpp"

#include "yunreal/ecs/transform_math.hpp"

#ifndef IMGUI_DEFINE_MATH_OPERATORS
#define IMGUI_DEFINE_MATH_OPERATORS
#endif
#include <imgui.h>
#include <imguizmo_quat.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <glaze/glaze.hpp>
#include <glm/gtc/quaternion.hpp>
#include <limits>

namespace yr::editor_overlay {

namespace {

[[nodiscard]] flecs::entity find_named_entity(const ecs::World& world, std::string_view id) {
    if (id.empty()) return {};
    flecs::entity found{};
    world.raw().each([&](flecs::entity e) {
        if (found.is_valid()) return;
        const char* nm = e.name().c_str();
        if (nm && std::string_view(nm) == id) {
            found = e;
        }
    });
    return found;
}

[[nodiscard]] bool project_world(const GizmoCamera& cam, const Vec3& pt, Vec2& out_screen) noexcept {
    const Vec4 clip = cam.view_proj * Vec4(pt, 1.0f);
    if (clip.w <= 1e-4f) {
        return false;
    }
    const Vec3 ndc = Vec3(clip) / clip.w;
    out_screen.x = (ndc.x * 0.5f + 0.5f) * static_cast<f32>(cam.width);
    out_screen.y = (0.5f - ndc.y * 0.5f) * static_cast<f32>(cam.height);
    return true;
}

[[nodiscard]] f32 dist_point_to_segment(Vec2 p, Vec2 a, Vec2 b) noexcept {
    const Vec2 ab = b - a;
    const f32 len_sq = glm::dot(ab, ab);
    if (len_sq < 1e-6f) {
        return glm::length(p - a);
    }
    const f32 t = std::clamp(glm::dot(p - a, ab) / len_sq, 0.0f, 1.0f);
    return glm::length(p - (a + ab * t));
}

[[nodiscard]] std::pair<Vec3, Vec3> screen_ray(const GizmoCamera& cam, Vec2 screen_pos) noexcept {
    const f32 ndc_x = (screen_pos.x / (std::max)(1.0f, static_cast<f32>(cam.width))) * 2.0f - 1.0f;
    const f32 ndc_y = 1.0f - (screen_pos.y / (std::max)(1.0f, static_cast<f32>(cam.height))) * 2.0f;
    const Mat4 inv_vp = glm::inverse(cam.view_proj);
    // Unproject two distinct depth planes and orient away from camera (works for both Reversed-Z and Standard-Z).
    Vec4 p_a = inv_vp * Vec4(ndc_x, ndc_y, 0.2f, 1.0f);
    Vec4 p_b = inv_vp * Vec4(ndc_x, ndc_y, 0.8f, 1.0f);
    if (std::abs(p_a.w) > 1e-6f) p_a /= p_a.w;
    if (std::abs(p_b.w) > 1e-6f) p_b /= p_b.w;
    const Vec3 va(p_a);
    const Vec3 vb(p_b);
    const bool b_farther = glm::dot(vb - cam.position, vb - cam.position) >
                           glm::dot(va - cam.position, va - cam.position);
    Vec3 dir = b_farther ? (vb - va) : (va - vb);
    const f32 len = glm::length(dir);
    dir = (len > 1e-6f) ? (dir / len) : Vec3(0, 0, -1);
    return {cam.position, dir};
}

[[nodiscard]] std::optional<f32> ray_aabb(const Vec3& ro, const Vec3& rd,
                                          const Vec3& bmin, const Vec3& bmax) noexcept {
    f32 tmin = 0.0f;
    f32 tmax = std::numeric_limits<f32>::max();
    for (int i = 0; i < 3; ++i) {
        if (std::abs(rd[i]) < 1e-6f) {
            if (ro[i] < bmin[i] || ro[i] > bmax[i]) return std::nullopt;
        } else {
            f32 t1 = (bmin[i] - ro[i]) / rd[i];
            f32 t2 = (bmax[i] - ro[i]) / rd[i];
            if (t1 > t2) std::swap(t1, t2);
            tmin = (std::max)(tmin, t1);
            tmax = (std::min)(tmax, t2);
            if (tmin > tmax) return std::nullopt;
        }
    }
    return tmin;
}

[[nodiscard]] f32 snap_value(f32 v, f32 step) noexcept {
    return (step > 1e-5f) ? std::round(v / step) * step : v;
}

[[nodiscard]] std::string to_json_vec3(const std::array<f32, 3>& v) {
    std::string out;
    (void)glz::write_json(v, out);
    return out;
}

[[nodiscard]] std::array<f32, 3> quat_to_euler_yxz_deg(const Quat& q) noexcept {
    // Convert glm::quat -> Mat4 -> ecs::decompose_matrix to stay 100% consistent with YunReal YXZ Euler.
    const Mat4 m = glm::mat4_cast(glm::normalize(q));
    return ecs::decompose_matrix(m).rotation_euler_deg;
}

} // namespace

std::pair<Vec3, Vec3> GizmoController::entity_bounds(flecs::entity e) {
    const Mat4 wm = ecs::world_matrix(e);
    const Vec3 center(wm[3]);
    Vec3 he(0.5f, 0.5f, 0.5f);
    if (const auto* col = e.try_get<ecs::Collider>()) {
        if (col->shape == "sphere") {
            he = Vec3((std::max)(0.1f, col->radius));
        } else {
            he = Vec3(col->half_extents[0], col->half_extents[1], col->half_extents[2]);
        }
    } else if (const auto* tr = e.try_get<ecs::Transform>()) {
        he = Vec3(std::abs(tr->scale[0]) * 0.5f,
                  std::abs(tr->scale[1]) * 0.5f,
                  std::abs(tr->scale[2]) * 0.5f);
    }
    return {center, glm::max(he, Vec3(0.08f))};
}

std::string GizmoController::pick_entity(const ecs::World& world,
                                         const GizmoCamera& camera,
                                         Vec2 screen_pos) const {
    if (!camera.valid) return {};
    const auto [ro, rd] = screen_ray(camera, screen_pos);
    f32 best_t = std::numeric_limits<f32>::max();
    std::string best_id;
    world.raw().each([&](flecs::entity e, const ecs::Transform&) {
        if (e.has<ecs::Camera>()) return;
        const char* nm = e.name().c_str();
        if (!nm || nm[0] == '\0') return;
        const std::string_view sv(nm);
        if (sv.starts_with("flecs") || sv.starts_with("yr")) return;
        const auto [center, he] = entity_bounds(e);
        if (const auto hit = ray_aabb(ro, rd, center - he, center + he)) {
            if (*hit < best_t) {
                best_t = *hit;
                best_id = std::string(sv);
            }
        }
    });
    return best_id;
}

GizmoInteractionResult GizmoController::update_and_emit(
    ecs::World& world,
    std::string_view selected_entity_id,
    const GizmoCamera& camera,
    const GizmoInputState& input,
    DebugLineBatcher& batcher,
    prefab::CommandStack* commands) {
    GizmoInteractionResult res{};
    if (!camera.valid || selected_entity_id.empty()) {
        hovered_handle_ = -1;
        dragging_handle_ = -1;
        return res;
    }

    flecs::entity selected = find_named_entity(world, selected_entity_id);
    if (!selected.is_valid() || !selected.has<ecs::Transform>()) {
        hovered_handle_ = -1;
        dragging_handle_ = -1;
        return res;
    }

    const ecs::Transform tr = selected.get<ecs::Transform>();
    const Mat4 wm = ecs::world_matrix(selected);
    const Vec3 origin(wm[3]);
    const Mat4 basis = (space_ == GizmoSpace::Local)
                           ? ecs::euler_yxz_deg_to_mat4(tr.rotation_euler_deg)
                           : Mat4(1.0f);
    const std::array<Vec3, 3> axes = {
        glm::normalize(Vec3(basis[0])),
        glm::normalize(Vec3(basis[1])),
        glm::normalize(Vec3(basis[2])),
    };
    const f32 cam_dist = (std::max)(1.0f, glm::length(origin - camera.position));
    const f32 gizmo_len = cam_dist * 0.16f;

    const std::array<u32, 3> base_colors = {
        pack_rgba8(245, 75, 75, 255),
        pack_rgba8(75, 240, 100, 255),
        pack_rgba8(80, 150, 255, 255),
    };
    const u32 hi_color = pack_rgba8(255, 240, 90, 255);

    // Handle hit testing (unless UI captured mouse and not already dragging).
    if (dragging_handle_ < 0) {
        hovered_handle_ = -1;
        if (!input.ui_captured_mouse) {
            constexpr f32 kHitPx = 14.0f;
            f32 best_px = kHitPx;
            if (mode_ == GizmoMode::Bounds) {
                const auto [center, he] = entity_bounds(selected);
                const std::array<Vec3, 6> face_pts = {
                    center + Vec3( he.x, 0, 0), center + Vec3(-he.x, 0, 0),
                    center + Vec3(0,  he.y, 0), center + Vec3(0, -he.y, 0),
                    center + Vec3(0, 0,  he.z), center + Vec3(0, 0, -he.z),
                };
                for (i32 i = 0; i < 6; ++i) {
                    Vec2 sp{};
                    if (project_world(camera, face_pts[static_cast<usize>(i)], sp)) {
                        const f32 d = glm::length(input.mouse_pos - sp);
                        if (d < best_px) {
                            best_px = d;
                            hovered_handle_ = i;
                        }
                    }
                }
            } else {
                Vec2 s0{};
                if (project_world(camera, origin, s0)) {
                    for (i32 i = 0; i < 3; ++i) {
                        Vec2 s1{};
                        if (project_world(camera, origin + axes[static_cast<usize>(i)] * gizmo_len, s1)) {
                            const f32 d = dist_point_to_segment(input.mouse_pos, s0, s1);
                            if (d < best_px) {
                                best_px = d;
                                hovered_handle_ = i;
                            }
                        }
                    }
                }
            }
        }
        if (hovered_handle_ >= 0 && input.left_pressed && !input.ui_captured_mouse) {
            dragging_handle_ = hovered_handle_;
            ++drag_session_id_;
            drag_start_mouse_ = input.mouse_pos;
            drag_origin_world_ = origin;
            drag_start_transform_ = tr;
            drag_entity_id_ = std::string(selected_entity_id);
            if (const auto* col = selected.try_get<ecs::Collider>()) {
                drag_start_collider_ = *col;
            } else {
                drag_start_collider_.reset();
            }
            if (mode_ == GizmoMode::Bounds) {
                const i32 axis_i = dragging_handle_ / 2;
                const f32 sign = (dragging_handle_ % 2 == 0) ? 1.0f : -1.0f;
                drag_axis_world_ = Vec3(axis_i == 0 ? sign : 0.0f,
                                        axis_i == 1 ? sign : 0.0f,
                                        axis_i == 2 ? sign : 0.0f);
                drag_before_json_ = drag_start_collider_
                                        ? to_json_vec3(drag_start_collider_->half_extents)
                                        : to_json_vec3(tr.scale);
            } else {
                drag_axis_world_ = axes[static_cast<usize>(dragging_handle_)];
                drag_before_json_ = (mode_ == GizmoMode::Translate) ? to_json_vec3(tr.position)
                                    : (mode_ == GizmoMode::Rotate)  ? to_json_vec3(tr.rotation_euler_deg)
                                                                    : to_json_vec3(tr.scale);
            }
        }
    }

    // Active drag update.
    if (dragging_handle_ >= 0) {
        if (!input.left_down || input.left_released) {
            dragging_handle_ = -1;
        } else {
            Vec2 s0{};
            Vec2 s1{};
            if (project_world(camera, drag_origin_world_, s0) &&
                project_world(camera, drag_origin_world_ + drag_axis_world_ * gizmo_len, s1)) {
                const Vec2 axis_scr = s1 - s0;
                const f32 scr_len = glm::length(axis_scr);
                if (scr_len > 2.0f) {
                    const Vec2 dir_scr = axis_scr / scr_len;
                    const f32 px_delta = glm::dot(input.mouse_pos - drag_start_mouse_, dir_scr);
                    const f32 world_delta = (px_delta / scr_len) * gizmo_len;
                    const bool do_snap = snap_enabled_ || input.ctrl_held;

                    if (std::abs(px_delta) < 0.25f) {
                        // Do not emit no-op undo entries on the initial press frame before dragging.
                    } else if (mode_ == GizmoMode::Translate) {
                        const f32 d = do_snap ? snap_value(world_delta, translate_snap_) : world_delta;
                        const Vec3 delta = drag_axis_world_ * d;
                        ecs::Transform next = drag_start_transform_;
                        next.position[0] += delta.x;
                        next.position[1] += delta.y;
                        next.position[2] += delta.z;
                        selected.set<ecs::Transform>(next);
                        res.modified = true;
                        if (commands) {
                            prefab::EditCommand cmd{};
                            cmd.label = "Move " + drag_entity_id_;
                            cmd.source = "gizmo";
                            cmd.timestamp_ms = input.timestamp_ms;
                            cmd.merge_key = "gizmo:translate:" + drag_entity_id_ + ":" + std::to_string(drag_session_id_);
                            cmd.ops.push_back(prefab::EditOp{
                                .kind = "set_property",
                                .target_id = drag_entity_id_,
                                .property_path = "/Transform/position",
                                .before_json = drag_before_json_,
                                .after_json = to_json_vec3(next.position),
                            });
                            (void)commands->record_applied(std::move(cmd), true);
                        }
                    } else if (mode_ == GizmoMode::Rotate) {
                        f32 deg = px_delta * 0.45f;
                        if (do_snap) deg = snap_value(deg, rotate_snap_deg_);
                        ecs::Transform next = drag_start_transform_;
                        next.rotation_euler_deg[static_cast<usize>(dragging_handle_)] += deg;
                        selected.set<ecs::Transform>(next);
                        res.modified = true;
                        if (commands) {
                            prefab::EditCommand cmd{};
                            cmd.label = "Rotate " + drag_entity_id_;
                            cmd.source = "gizmo";
                            cmd.timestamp_ms = input.timestamp_ms;
                            cmd.merge_key = "gizmo:rotate:" + drag_entity_id_ + ":" + std::to_string(drag_session_id_);
                            cmd.ops.push_back(prefab::EditOp{
                                .kind = "set_property",
                                .target_id = drag_entity_id_,
                                .property_path = "/Transform/rotation_euler_deg",
                                .before_json = drag_before_json_,
                                .after_json = to_json_vec3(next.rotation_euler_deg),
                            });
                            (void)commands->record_applied(std::move(cmd), true);
                        }
                    } else if (mode_ == GizmoMode::Scale) {
                        f32 ds = world_delta;
                        if (do_snap) ds = snap_value(ds, scale_snap_);
                        ecs::Transform next = drag_start_transform_;
                        const usize idx = static_cast<usize>(dragging_handle_);
                        next.scale[idx] = (std::max)(0.05f, drag_start_transform_.scale[idx] + ds);
                        selected.set<ecs::Transform>(next);
                        res.modified = true;
                        if (commands) {
                            prefab::EditCommand cmd{};
                            cmd.label = "Scale " + drag_entity_id_;
                            cmd.source = "gizmo";
                            cmd.timestamp_ms = input.timestamp_ms;
                            cmd.merge_key = "gizmo:scale:" + drag_entity_id_ + ":" + std::to_string(drag_session_id_);
                            cmd.ops.push_back(prefab::EditOp{
                                .kind = "set_property",
                                .target_id = drag_entity_id_,
                                .property_path = "/Transform/scale",
                                .before_json = drag_before_json_,
                                .after_json = to_json_vec3(next.scale),
                            });
                            (void)commands->record_applied(std::move(cmd), true);
                        }
                    } else if (mode_ == GizmoMode::Bounds) {
                        const usize axis_i = static_cast<usize>(dragging_handle_ / 2);
                        const f32 d = do_snap ? snap_value(world_delta, translate_snap_) : world_delta;
                        if (drag_start_collider_.has_value()) {
                            ecs::Collider next_col = *drag_start_collider_;
                            next_col.half_extents[axis_i] =
                                (std::max)(0.05f, drag_start_collider_->half_extents[axis_i] + d);
                            selected.set<ecs::Collider>(next_col);
                            res.modified = true;
                            if (commands) {
                                prefab::EditCommand cmd{};
                                cmd.label = "Resize Bounds " + drag_entity_id_;
                                cmd.source = "gizmo";
                                cmd.timestamp_ms = input.timestamp_ms;
                                cmd.merge_key = "gizmo:bounds:" + drag_entity_id_ + ":" + std::to_string(drag_session_id_);
                                cmd.ops.push_back(prefab::EditOp{
                                    .kind = "set_property",
                                    .target_id = drag_entity_id_,
                                    .property_path = "/Collider/half_extents",
                                    .before_json = drag_before_json_,
                                    .after_json = to_json_vec3(next_col.half_extents),
                                });
                                (void)commands->record_applied(std::move(cmd), true);
                            }
                        } else {
                            ecs::Transform next = drag_start_transform_;
                            next.scale[axis_i] =
                                (std::max)(0.05f, drag_start_transform_.scale[axis_i] + d * 2.0f);
                            selected.set<ecs::Transform>(next);
                            res.modified = true;
                            if (commands) {
                                prefab::EditCommand cmd{};
                                cmd.label = "Resize Bounds " + drag_entity_id_;
                                cmd.source = "gizmo";
                                cmd.timestamp_ms = input.timestamp_ms;
                                cmd.merge_key = "gizmo:bounds:" + drag_entity_id_ + ":" + std::to_string(drag_session_id_);
                                cmd.ops.push_back(prefab::EditOp{
                                    .kind = "set_property",
                                    .target_id = drag_entity_id_,
                                    .property_path = "/Transform/scale",
                                    .before_json = drag_before_json_,
                                    .after_json = to_json_vec3(next.scale),
                                });
                                (void)commands->record_applied(std::move(cmd), true);
                            }
                        }
                    }
                }
            }
        }
    }

    // Emit crisp 3D gizmo geometry into the always-on-top overlay bucket.
    const i32 active_h = (dragging_handle_ >= 0) ? dragging_handle_ : hovered_handle_;
    if (mode_ == GizmoMode::Translate) {
        for (i32 i = 0; i < 3; ++i) {
            const u32 col = (active_h == i) ? hi_color : base_colors[static_cast<usize>(i)];
            batcher.add_arrow(origin, origin + axes[static_cast<usize>(i)] * gizmo_len, col, 0.22f, true);
        }
    } else if (mode_ == GizmoMode::Rotate) {
        const f32 ring_r = gizmo_len * 0.85f;
        batcher.add_circle(origin, axes[1], axes[2], ring_r, active_h == 0 ? hi_color : base_colors[0], 32u, true);
        batcher.add_circle(origin, axes[0], axes[2], ring_r, active_h == 1 ? hi_color : base_colors[1], 32u, true);
        batcher.add_circle(origin, axes[0], axes[1], ring_r, active_h == 2 ? hi_color : base_colors[2], 32u, true);
    } else if (mode_ == GizmoMode::Scale) {
        for (i32 i = 0; i < 3; ++i) {
            const u32 col = (active_h == i) ? hi_color : base_colors[static_cast<usize>(i)];
            const Vec3 tip = origin + axes[static_cast<usize>(i)] * gizmo_len;
            batcher.add_line(origin, tip, col, true);
            const Vec3 cube_he(gizmo_len * 0.07f);
            batcher.add_aabb(tip - cube_he, tip + cube_he, col, true);
        }
    } else if (mode_ == GizmoMode::Bounds) {
        const auto [center, he] = entity_bounds(selected);
        batcher.add_aabb(center - he, center + he, pack_rgba8(255, 215, 70, 255), true);
        const std::array<Vec3, 6> face_pts = {
            center + Vec3( he.x, 0, 0), center + Vec3(-he.x, 0, 0),
            center + Vec3(0,  he.y, 0), center + Vec3(0, -he.y, 0),
            center + Vec3(0, 0,  he.z), center + Vec3(0, 0, -he.z),
        };
        const f32 hs = (std::max)(0.05f, gizmo_len * 0.08f);
        for (i32 i = 0; i < 6; ++i) {
            const u32 col = (active_h == i) ? hi_color : base_colors[static_cast<usize>(i / 2)];
            const Vec3 p = face_pts[static_cast<usize>(i)];
            batcher.add_aabb(p - Vec3(hs), p + Vec3(hs), col, true);
        }
    }

    res.hovered = (hovered_handle_ >= 0);
    res.dragging = (dragging_handle_ >= 0);
    if (active_h >= 0) {
        static constexpr std::array<const char*, 6> kBoundLabels = {"+X", "-X", "+Y", "-Y", "+Z", "-Z"};
        static constexpr std::array<const char*, 3> kAxisLabels = {"X", "Y", "Z"};
        res.active_axis_label = (mode_ == GizmoMode::Bounds)
                                    ? kBoundLabels[static_cast<usize>(active_h % 6)]
                                    : kAxisLabels[static_cast<usize>(active_h % 3)];
    }
    return res;
}

bool GizmoController::draw_quat_gizmo_panel_widget(ecs::World& world,
                                                   std::string_view selected_entity_id,
                                                   u64 timestamp_ms,
                                                   prefab::CommandStack* commands) {
    if (selected_entity_id.empty()) {
        ImGui::TextDisabled("Select an entity to manipulate 3D orientation.");
        return false;
    }
    flecs::entity e = find_named_entity(world, selected_entity_id);
    if (!e.is_valid() || !e.has<ecs::Transform>()) {
        return false;
    }

    ecs::Transform tr = e.get<ecs::Transform>();
    const Mat4 rot_mat = ecs::euler_yxz_deg_to_mat4(tr.rotation_euler_deg);
    Quat q = glm::normalize(glm::quat_cast(rot_mat));
    const std::string before_rot = to_json_vec3(tr.rotation_euler_deg);

    bool changed = false;
    ImGui::TextUnformatted("imGuIZMO.quat v4.0 (3D Orientation)");
    if (e.has<ecs::DirectionalLight>()) {
        Vec3 light_dir = glm::normalize(Vec3(rot_mat * Vec4(0.0f, 0.0f, -1.0f, 0.0f)));
        if (ImGui::gizmo3D("##quat_light_gizmo", q, light_dir, 118.0f,
                           imguiGizmo::modeDual | imguiGizmo::cubeAtOrigin)) {
            tr.rotation_euler_deg = quat_to_euler_yxz_deg(q);
            e.set<ecs::Transform>(tr);
            changed = true;
        }
    } else {
        if (ImGui::gizmo3D("##quat_axes_gizmo", q, 118.0f,
                           imguiGizmo::mode3Axes | imguiGizmo::cubeAtOrigin)) {
            tr.rotation_euler_deg = quat_to_euler_yxz_deg(q);
            e.set<ecs::Transform>(tr);
            changed = true;
        }
    }

    if (changed && commands != nullptr) {
        prefab::EditCommand cmd{};
        cmd.label = "Rotate (Quat) " + std::string(selected_entity_id);
        cmd.source = "gizmo";
        cmd.timestamp_ms = timestamp_ms;
        cmd.merge_key = "imGuIZMO.quat:" + std::string(selected_entity_id);
        cmd.ops.push_back(prefab::EditOp{
            .kind = "set_property",
            .target_id = std::string(selected_entity_id),
            .property_path = "/Transform/rotation_euler_deg",
            .before_json = before_rot,
            .after_json = to_json_vec3(tr.rotation_euler_deg),
        });
        (void)commands->record_applied(std::move(cmd), true);
    }
    return changed;
}

} // namespace yr::editor_overlay
