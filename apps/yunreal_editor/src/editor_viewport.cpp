#include "editor_viewport.hpp"
#include "editor_math.hpp"
#include "editor_split_view.hpp"

#include "yunreal/ecs/components.hpp"
#include "yunreal/editor/editor_app.hpp"
#include "yunreal/editor/imgui_rhi_renderer.hpp"
#include "yunreal/editor_overlay/tool_style.hpp"

#ifdef YR_RUNTIME_HAS_PHASE3
#include "yunreal/physics/physics_world.hpp"
#endif

#include <imgui.h>
#include <ImGuizmo.h>

#include <algorithm>
#include <array>
#include <glm/gtc/type_ptr.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace yr::editor {

namespace {

/// `mesh_bounds`: world-space line pairs (mesh/convex collider AABBs from the physics world).
void draw_physics_collider_overlay(const ecs::World& world,
                                   const std::vector<std::array<Vec3, 2>>& mesh_bounds,
                                   const Mat4& vp,
                                   ImDrawList* draw_list,
                                   ImVec2 rect_min,
                                   ImVec2 rect_size) {
    if (!draw_list || rect_size.x <= 1.0f || rect_size.y <= 1.0f) {
        return;
    }

    auto project = [&](const Vec3& world_pt, ImVec2& out_pt) -> bool {
        const Vec4 clip = vp * Vec4(world_pt, 1.0f);
        if (clip.w <= 1e-4f) {
            return false;
        }
        const Vec3 ndc = Vec3(clip) / clip.w;
        if (ndc.z < 0.0f || ndc.z > 1.0f) {
            return false;
        }
        out_pt.x = rect_min.x + (ndc.x * 0.5f + 0.5f) * rect_size.x;
        out_pt.y = rect_min.y + (0.5f - ndc.y * 0.5f) * rect_size.y;
        return true;
    };

    constexpr std::array<std::array<int, 2>, 12> kBoxEdges = {{
        {0, 1}, {1, 2}, {2, 3}, {3, 0},
        {4, 5}, {5, 6}, {6, 7}, {7, 4},
        {0, 4}, {1, 5}, {2, 6}, {3, 7},
    }};

    world.raw().each([&](flecs::entity, const ecs::Transform& tr, const ecs::Collider& col) {
        if (col.shape == "mesh" || col.shape == "convex") {
            return; // geometry lives in the physics world: drawn from its debug lines below
        }
        const Vec3 center(tr.position[0], tr.position[1], tr.position[2]);
        const Vec3 he = (col.shape == "sphere")
                            ? Vec3(col.radius, col.radius, col.radius)
                            : Vec3(col.half_extents[0], col.half_extents[1], col.half_extents[2]);
        const Mat4 rot = ecs::euler_yxz_deg_to_mat4(tr.rotation_euler_deg);

        const std::array<Vec3, 8> corners = {{
            center + Vec3(rot * Vec4(-he.x, -he.y, -he.z, 0.0f)),
            center + Vec3(rot * Vec4( he.x, -he.y, -he.z, 0.0f)),
            center + Vec3(rot * Vec4( he.x,  he.y, -he.z, 0.0f)),
            center + Vec3(rot * Vec4(-he.x,  he.y, -he.z, 0.0f)),
            center + Vec3(rot * Vec4(-he.x, -he.y,  he.z, 0.0f)),
            center + Vec3(rot * Vec4( he.x, -he.y,  he.z, 0.0f)),
            center + Vec3(rot * Vec4( he.x,  he.y,  he.z, 0.0f)),
            center + Vec3(rot * Vec4(-he.x,  he.y,  he.z, 0.0f)),
        }};

        const ImU32 color =
            col.is_trigger ? IM_COL32(80, 230, 255, 220) : IM_COL32(80, 255, 120, 220);
        for (const auto& edge : kBoxEdges) {
            ImVec2 a{};
            ImVec2 b{};
            if (project(corners[static_cast<usize>(edge[0])], a) &&
                project(corners[static_cast<usize>(edge[1])], b)) {
                draw_list->AddLine(a, b, color, 1.5f);
            }
        }
    });

    for (const auto& seg : mesh_bounds) {
        ImVec2 a{};
        ImVec2 b{};
        if (project(seg[0], a) && project(seg[1], b)) {
            draw_list->AddLine(a, b, IM_COL32(255, 160, 64, 220), 1.5f);
        }
    }
}

} // namespace

void draw_viewport_panel(EditorApp& app) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(2.0f, 2.0f));
    if (!ImGui::Begin("3D Viewport")) {
        ImGui::End();
        ImGui::PopStyleVar();
        return;
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 img_size((std::max)(avail.x, 64.0f), (std::max)(avail.y, 64.0f));
    const ImVec2 img_min = ImGui::GetCursorScreenPos();

    const AovChannel channel = app.active_aov();
    const std::string_view aov_key = aov_channel_key(channel);
    rhi::TextureHandle display_tex = app.runtime().aov_texture(aov_key);
    bool fallback_to_lit = false;
    if (!display_tex.is_valid()) {
        display_tex = app.runtime().last_lit_texture();
        fallback_to_lit = (channel != AovChannel::Lit);
    }

    app.renderer().clear_texture_modes();
    if (!fallback_to_lit && display_tex.is_valid()) {
        if (channel == AovChannel::Depth) {
            app.renderer().set_texture_mode(display_tex, ImGuiTextureMode::DepthGrayscale);
        } else if (channel == AovChannel::Normal) {
            app.renderer().set_texture_mode(display_tex, ImGuiTextureMode::SignedNormal);
        }
    }

    if (display_tex.is_valid()) {
        ImGui::Image(ImGuiRhiRenderer::encode_texture_id(display_tex), img_size, ImVec2(0.0f, 0.0f),
                     ImVec2(1.0f, 1.0f));
    } else {
        ImGui::Dummy(img_size);
    }

    draw_split_view(app, img_min, img_size, channel == AovChannel::Lit || fallback_to_lit ? "최종 렌더" : aov_channel_label(channel));

    // Overlays must project with the aspect the runtime rendered at, since the image is
    // stretched into the panel.
    const auto& rt_cfg = app.runtime().config();
    const f32 aspect = static_cast<f32>(rt_cfg.width) / static_cast<f32>((std::max)(1u, rt_cfg.height));
    const detail::CameraMatrices cam = detail::compute_primary_camera_matrices(
        app.runtime().world(), aspect);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (channel == AovChannel::PhysicsColliders) {
        std::vector<std::array<Vec3, 2>> mesh_bounds;
#ifdef YR_RUNTIME_HAS_PHASE3
        if (const physics::PhysicsWorld* pw = app.runtime().physics_world(); pw != nullptr) {
            for (const physics::DebugLine& l : pw->collect_debug_lines()) {
                if (l.color_rgba == physics::kDebugColorMeshBounds) {
                    mesh_bounds.push_back({l.from, l.to});
                }
            }
        }
#endif
        draw_physics_collider_overlay(app.runtime().world(), mesh_bounds, cam.proj * cam.view, dl,
                                      img_min, img_size);
    }

    if (!app.selected_entity_id().empty()) {
        flecs::entity selected{};
        app.runtime().world().raw().each([&](flecs::entity e) {
            if (selected.is_valid() || !detail::is_user_scene_entity(e)) {
                return;
            }
            const char* cname = e.name().c_str();
            if (cname && app.selected_entity_id() == std::string_view(cname)) {
                selected = e;
            }
        });

        if (selected.is_valid() && selected.has<ecs::Transform>()) {
            ImGuizmo::SetOrthographic(false);
            ImGuizmo::SetDrawlist(dl);
            ImGuizmo::SetRect(img_min.x, img_min.y, img_size.x, img_size.y);

            ImGuizmo::OPERATION gizmo_op = ImGuizmo::TRANSLATE;
            switch (app.gizmo_operation()) {
            case GizmoOperation::Rotate:
                gizmo_op = ImGuizmo::ROTATE;
                break;
            case GizmoOperation::Scale:
                gizmo_op = ImGuizmo::SCALE;
                break;
            case GizmoOperation::Translate:
            default:
                gizmo_op = ImGuizmo::TRANSLATE;
                break;
            }

            const ImGuizmo::MODE gizmo_mode =
                (app.gizmo_space() == GizmoSpace::Local) ? ImGuizmo::LOCAL : ImGuizmo::WORLD;

            Mat4 model = ecs::world_matrix(selected);
            const bool manipulated = ImGuizmo::Manipulate(
                glm::value_ptr(cam.view), glm::value_ptr(cam.proj), gizmo_op, gizmo_mode,
                glm::value_ptr(model));
            app.mark_gizmo_drawn();

            if (manipulated) {
                Mat4 local_mat = model;
                flecs::entity parent = selected.target(flecs::ChildOf);
                if (parent.is_valid() && detail::is_user_scene_entity(parent)) {
                    local_mat = glm::inverse(ecs::world_matrix(parent)) * model;
                }
                const ecs::Transform next_tr = ecs::decompose_matrix(local_mat);
                if (auto res = app.patch_entity_transform(app.selected_entity_id(), next_tr);
                    !res) {
                    app.set_status_message("Gizmo patch failed: " + res.error().message);
                }
            }
        }
    }

    std::string hud = std::string("AOV: ") + aov_channel_label(channel);
    if (fallback_to_lit && channel != AovChannel::PhysicsColliders) {
        hud += " (fallback: Lit)";
    }
    if (!app.selected_entity_id().empty()) {
        hud += " | Selected: " + app.selected_entity_id();
    }
    using editor_overlay::tool_style::kGap;
    using editor_overlay::tool_style::kMicro;
    const ImVec2 box(img_min.x + kGap, img_min.y + kGap);
    const ImVec2 text = ImGui::CalcTextSize(hud.c_str());
    dl->AddRectFilled(box, ImVec2(box.x + text.x + 2.0f * kGap, box.y + text.y + 2.0f * kMicro),
                      IM_COL32(15, 18, 24, 224), 4.0f);
    dl->AddText(ImVec2(box.x + kGap, box.y + kMicro), IM_COL32(230, 238, 250, 255), hud.c_str());

    ImGui::End();
    ImGui::PopStyleVar();
}

} // namespace yr::editor
