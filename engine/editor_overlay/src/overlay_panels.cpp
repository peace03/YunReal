#include "yunreal/editor_overlay/overlay_panel.hpp"

#include "yunreal/ecs/components.hpp"
#include "yunreal/editor_overlay/tool_style.hpp"
#include "yunreal/prefab/schema_validator.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <glaze/glaze.hpp>
#include <string>
#include <vector>

namespace yr::editor_overlay {

namespace {

[[nodiscard]] flecs::entity find_entity(const ecs::World* world, std::string_view id) {
    if (!world || id.empty()) return {};
    flecs::entity found{};
    world->raw().each([&](flecs::entity e) {
        if (found.is_valid()) return;
        const char* nm = e.name().c_str();
        if (nm && std::string_view(nm) == id) found = e;
    });
    return found;
}

[[nodiscard]] std::string vec3_to_json(const std::array<f32, 3>& v) {
    std::string out;
    (void)glz::write_json(v, out);
    return out;
}

// 1. Scene & Sparse-Override Prefab Outliner Panel
class PrefabOutlinerPanel final : public IOverlayPanel {
public:
    std::string_view id() const noexcept override { return "prefab_outliner"; }
    std::string_view title() const noexcept override { return "Scene & Sparse Prefabs"; }
    std::string_view category() const noexcept override { return "World"; }
    bool visible() const noexcept override { return visible_; }
    void set_visible(bool v) noexcept override { visible_ = v; }
    PanelDock dock() const noexcept override { return {PanelDock::Column::Left, 320.0f}; }

    void draw(OverlayFrameContext& ctx) override {
        if (!visible_) return;
        if (!ImGui::Begin("Scene & Sparse Prefabs", &visible_)) {
            ImGui::End();
            return;
        }

        if (ctx.prefabs) {
            const auto prefabs = ctx.prefabs->list_prefabs();
            const auto instances = ctx.prefabs->list_instances();
            ImGui::Text("Prefabs: %zu | Instances: %zu", prefabs.size(), instances.size());

            if (!instances.empty() && ImGui::CollapsingHeader("Prefab Instances (Sparse)", ImGuiTreeNodeFlags_DefaultOpen)) {
                for (const auto* inst : instances) {
                    const bool sel = ctx.selected_entity_id && (*ctx.selected_entity_id == inst->entity_id);
                    std::string label = inst->entity_id + "  [" + std::to_string(inst->overrides.size()) + " ov]";
                    if (ImGui::Selectable(label.c_str(), sel)) {
                        if (ctx.selected_entity_id) *ctx.selected_entity_id = inst->entity_id;
                    }
                    if (sel && !inst->overrides.empty()) {
                        ImGui::Indent();
                        for (usize i = 0; i < inst->overrides.size(); ++i) {
                            const auto& ov = inst->overrides[i];
                            ImGui::PushID(static_cast<int>(i));
                            ImGui::TextWrapped("%s%s = %s",
                                               ov.target_node_path.empty() ? "" : (ov.target_node_path + ":").c_str(),
                                               ov.property_path.c_str(), ov.value_json.c_str());
                            if (ImGui::SmallButton("Revert")) {
                                if (ctx.commands) {
                                    prefab::EditCommand cmd{};
                                    cmd.label = "Revert " + ov.property_path;
                                    cmd.source = "prefab";
                                    cmd.timestamp_ms = ctx.timestamp_ms;
                                    cmd.ops.push_back(prefab::EditOp{
                                        .kind = "revert_prefab_override",
                                        .target_id = inst->instance_guid,
                                        .node_path = ov.target_node_path,
                                        .property_path = ov.property_path,
                                        .before_json = ov.value_json,
                                        .after_json = "null",
                                    });
                                    (void)ctx.commands->execute(std::move(cmd), false);
                                } else {
                                    (void)ctx.prefabs->revert_instance_override(
                                        inst->instance_guid, ov.target_node_path, ov.property_path, ctx.world);
                                }
                                ImGui::PopID();
                                break;
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("Apply to Source")) {
                                auto rep = ctx.prefabs->apply_override_to_source(
                                    inst->instance_guid, ov.target_node_path, ov.property_path, ctx.world);
                                if (rep && ctx.status_message) {
                                    *ctx.status_message = "Propagated to " +
                                                          std::to_string(rep->affected_instances) + " instances";
                                }
                                ImGui::PopID();
                                break;
                            }
                            ImGui::PopID();
                        }
                        ImGui::Unindent();
                    }
                }
            }
        }

        if (ctx.world && ImGui::CollapsingHeader("Scene Entities", ImGuiTreeNodeFlags_DefaultOpen)) {
            // Fills the rest of the panel, at least four rows (the panel scrolls below that).
            const f32 list_height = (std::max)(ImGui::GetContentRegionAvail().y, 4.0f * ImGui::GetTextLineHeightWithSpacing());
            ImGui::BeginChild("##entity_list", ImVec2(0.0f, list_height), true);
            ctx.world->raw().each([&](flecs::entity e, const ecs::Transform&) {
                const char* nm = e.name().c_str();
                if (!nm || nm[0] == '\0') return;
                const std::string_view sv(nm);
                if (sv.starts_with("flecs") || sv.starts_with("yr")) return;
                const bool sel = ctx.selected_entity_id && (*ctx.selected_entity_id == sv);
                if (ImGui::Selectable(nm, sel)) {
                    if (ctx.selected_entity_id) *ctx.selected_entity_id = std::string(sv);
                }
            });
            ImGui::EndChild();
        }
        ImGui::End();
    }

private:
    bool visible_ = true;
};

// 2. Transform + Bounds Gizmo & imGuIZMO.quat v4.0 Panel
class TransformGizmoPanel final : public IOverlayPanel {
public:
    std::string_view id() const noexcept override { return "transform_gizmo"; }
    std::string_view title() const noexcept override { return "Transform & Gizmo"; }
    std::string_view category() const noexcept override { return "Editing"; }
    bool visible() const noexcept override { return visible_; }
    void set_visible(bool v) noexcept override { visible_ = v; }
    PanelDock dock() const noexcept override { return {PanelDock::Column::Right, 432.0f}; }

    void draw(OverlayFrameContext& ctx) override {
        if (!visible_) return;
        if (!ImGui::Begin("Transform & Gizmo", &visible_)) {
            ImGui::End();
            return;
        }

        if (ctx.gizmo) {
            // Two columns, so every label is whole at the panel's width.
            const f32 second_column = std::floor(ImGui::GetWindowWidth() * 0.5f);
            int mode = static_cast<int>(ctx.gizmo->mode());
            if (ImGui::RadioButton("Move (W)", &mode, 0)) ctx.gizmo->set_mode(GizmoMode::Translate);
            ImGui::SameLine(second_column);
            if (ImGui::RadioButton("Rotate (E)", &mode, 1)) ctx.gizmo->set_mode(GizmoMode::Rotate);
            if (ImGui::RadioButton("Scale (R)", &mode, 2)) ctx.gizmo->set_mode(GizmoMode::Scale);
            ImGui::SameLine(second_column);
            if (ImGui::RadioButton("Bounds (B)", &mode, 3)) ctx.gizmo->set_mode(GizmoMode::Bounds);

            bool local = ctx.gizmo->space() == GizmoSpace::Local;
            if (ImGui::Checkbox("Local Space", &local)) {
                ctx.gizmo->set_space(local ? GizmoSpace::Local : GizmoSpace::World);
            }
            ImGui::SameLine(second_column);
            bool snap = ctx.gizmo->snap_enabled();
            if (ImGui::Checkbox("Snap (Ctrl)", &snap)) {
                ctx.gizmo->set_snap_enabled(snap);
            }
        }

        ImGui::Separator();
        const std::string sel_id = ctx.selected_entity_id ? *ctx.selected_entity_id : std::string{};
        flecs::entity e = find_entity(ctx.world, sel_id);
        if (e.is_valid() && e.has<ecs::Transform>()) {
            tool_style::field_label("Selected");
            ImGui::TextUnformatted(sel_id.c_str());
            ecs::Transform tr = e.get<ecs::Transform>();
            const ecs::Transform prev = tr;
            tool_style::field_label("Position");
            const bool edited_pos = ImGui::DragFloat3("##Position", tr.position.data(), 0.05f);
            tool_style::field_label("Rotation");
            const bool edited_rot = ImGui::DragFloat3("##Rotation", tr.rotation_euler_deg.data(), 0.5f);
            tool_style::field_label("Scale");
            const bool edited_scl = ImGui::DragFloat3("##Scale", tr.scale.data(), 0.05f, 0.05f, 100.0f);

            auto push_vec3 = [&](const char* label, const char* path, const char* mkey,
                                 const std::array<f32, 3>& before, const std::array<f32, 3>& after) {
                if (!ctx.commands) return;
                prefab::EditCommand cmd{};
                cmd.label = std::string(label) + " " + sel_id;
                cmd.source = "human";
                cmd.timestamp_ms = ctx.timestamp_ms;
                cmd.merge_key = std::string(mkey) + ":" + sel_id;
                cmd.ops.push_back(prefab::EditOp{
                    .kind = "set_property",
                    .target_id = sel_id,
                    .property_path = path,
                    .before_json = vec3_to_json(before),
                    .after_json = vec3_to_json(after),
                });
                (void)ctx.commands->record_applied(std::move(cmd), true);
            };
            if (edited_pos) {
                e.set<ecs::Transform>(tr);
                push_vec3("Move", "/Transform/position", "ui:pos", prev.position, tr.position);
            }
            if (edited_rot) {
                e.set<ecs::Transform>(tr);
                push_vec3("Rotate", "/Transform/rotation_euler_deg", "ui:rot", prev.rotation_euler_deg, tr.rotation_euler_deg);
            }
            if (edited_scl) {
                e.set<ecs::Transform>(tr);
                push_vec3("Scale", "/Transform/scale", "ui:scale", prev.scale, tr.scale);
            }

            if (const auto* col = e.try_get<ecs::Collider>()) {
                ecs::Collider next_col = *col;
                tool_style::field_label("Half extents", "Collider half extents");
                if (ImGui::DragFloat3("##HalfExtents", next_col.half_extents.data(), 0.02f, 0.05f, 100.0f)) {
                    e.set<ecs::Collider>(next_col);
                    push_vec3("Bounds", "/Collider/half_extents", "ui:bounds", col->half_extents, next_col.half_extents);
                }
            }

            ImGui::Separator();
            if (ctx.gizmo && ctx.world) {
                (void)ctx.gizmo->draw_quat_gizmo_panel_widget(*ctx.world, sel_id, ctx.timestamp_ms, ctx.commands);
            }
        } else {
            ImGui::TextDisabled("Click an entity in the scene or outliner.");
        }
        ImGui::End();
    }

private:
    bool visible_ = true;
};

// 3. Debug Line Batcher Controls Panel
class DebugDrawPanel final : public IOverlayPanel {
public:
    std::string_view id() const noexcept override { return "debug_draw"; }
    std::string_view title() const noexcept override { return "Debug Lines"; }
    std::string_view category() const noexcept override { return "Debug"; }
    bool visible() const noexcept override { return visible_; }
    void set_visible(bool v) noexcept override { visible_ = v; }
    PanelDock dock() const noexcept override { return {PanelDock::Column::Left, 256.0f}; }

    void draw(OverlayFrameContext& ctx) override {
        if (!visible_ || !ctx.debug_flags) return;
        if (!ImGui::Begin("Debug Lines", &visible_)) {
            ImGui::End();
            return;
        }
        auto& f = *ctx.debug_flags;
        ImGui::Checkbox("Jolt Physics Colliders", &f.physics);
        ImGui::Checkbox("Recast NavMesh", &f.navmesh);
        ImGui::Checkbox("Lights (Sun & Point)", &f.lights);
        ImGui::Checkbox("Selected Bounds", &f.bounds);
        ImGui::Separator();
        ImGui::Checkbox("Hardware Depth Test (G)", &f.depth_test);
        tool_style::field_label("Line width");
        ImGui::SliderFloat("##LineWidth", &f.line_width_px, 1.0f, 5.0f, "%.1f px");
        if (ctx.last_line_stats) {
            ImGui::TextWrapped("Depth: %u | Overlay: %u | Draws: %u (%s)",
                        ctx.last_line_stats->depth_tested_segments,
                        ctx.last_line_stats->overlay_segments,
                        ctx.last_line_stats->draw_calls,
                        ctx.last_line_stats->used_hardware_depth ? "HW-Z" : "X-Ray");
        }
        ImGui::End();
    }

private:
    bool visible_ = true;
};

// 4. Undo/Redo Command Stack & JSON Schema Panel
class HistoryPanel final : public IOverlayPanel {
public:
    std::string_view id() const noexcept override { return "undo_history"; }
    std::string_view title() const noexcept override { return "Undo / Redo History"; }
    std::string_view category() const noexcept override { return "Editing"; }
    bool visible() const noexcept override { return visible_; }
    void set_visible(bool v) noexcept override { visible_ = v; }
    PanelDock dock() const noexcept override { return {PanelDock::Column::Right, 216.0f}; }

    void draw(OverlayFrameContext& ctx) override {
        if (!visible_ || !ctx.commands) return;
        if (!ImGui::Begin("Undo / Redo History", &visible_)) {
            ImGui::End();
            return;
        }
        const auto st = ctx.commands->stats();
        ImGui::BeginDisabled(!ctx.commands->can_undo());
        if (ImGui::Button("Undo (Ctrl+Z)")) (void)ctx.commands->undo();
        ImGui::EndDisabled();
        tool_style::same_line_if_fits(tool_style::button_width("Redo (Ctrl+Y)"));
        ImGui::BeginDisabled(!ctx.commands->can_redo());
        if (ImGui::Button("Redo (Ctrl+Y)")) (void)ctx.commands->redo();
        ImGui::EndDisabled();
        tool_style::same_line_if_fits(tool_style::button_width("Validate JSON"));
        if (ImGui::Button("Validate JSON")) {
            if (auto json = ctx.commands->export_history_json()) {
                const auto rep = prefab::validate_edit_command_json(*json);
                last_validation_ = rep.valid ? ("Schema OK (" + std::to_string(json->size()) + " B)")
                                             : ("Schema FAIL: " + rep.errors.front().message);
            }
        }
        ImGui::Text("Undo: %u | Redo: %u | Merges: %llu",
                    st.undo_depth, st.redo_depth, static_cast<unsigned long long>(st.total_merged));
        if (!last_validation_.empty()) {
            ImGui::TextWrapped("%s", last_validation_.c_str());
        }
        ImGui::Separator();
        const f32 list_height = (std::max)(ImGui::GetContentRegionAvail().y, 3.0f * ImGui::GetTextLineHeightWithSpacing());
        ImGui::BeginChild("##cmd_scroll", ImVec2(0.0f, list_height), true);
        const auto stack = ctx.commands->undo_stack();
        for (usize i = stack.size(); i > 0u; --i) {
            const auto& c = stack[i - 1u];
            ImGui::Text("#%llu [%s] %s%s",
                        static_cast<unsigned long long>(c.id), c.source.c_str(), c.label.c_str(),
                        c.merge_count > 0 ? (" (x" + std::to_string(c.merge_count + 1u) + ")").c_str() : "");
        }
        ImGui::EndChild();
        ImGui::End();
    }

private:
    bool visible_ = true;
    std::string last_validation_;
};

// 5. F3-A Subsystem Inspector Plug-in Panel
class SubsystemInspectorPanel final : public IOverlayPanel {
public:
    std::string_view id() const noexcept override { return "f3a_subsystem_inspector"; }
    std::string_view title() const noexcept override { return "F3-A Subsystem Inspector"; }
    std::string_view category() const noexcept override { return "Diagnostics"; }
    bool visible() const noexcept override { return visible_; }
    void set_visible(bool v) noexcept override { visible_ = v; }
    PanelDock dock() const noexcept override { return {PanelDock::Column::Center, 420.0f}; }

    void draw(OverlayFrameContext& ctx) override {
        if (!visible_) return;
        if (!ImGui::Begin("F3-A Subsystem Inspector", &visible_)) {
            ImGui::End();
            return;
        }

        inspector::SubsystemInspector* insp = ctx.subsystem_inspector;
        if (!insp && ctx.ensure_subsystem_inspector) {
            insp = ctx.ensure_subsystem_inspector();
        }
        if (!insp) {
            ImGui::TextDisabled("F3-A SubsystemInspector not bound.");
            ImGui::End();
            return;
        }
        if (!insp->is_enabled()) {
            insp->set_enabled(true);
        }

        ImGui::SetNextItemWidth(-(tool_style::checkbox_width("Writable") + ImGui::GetStyle().ItemSpacing.x));
        ImGui::InputTextWithHint("##search", "Filter property...", search_buf_.data(), search_buf_.size());
        ImGui::SameLine();
        ImGui::Checkbox("Writable", &only_writable_);

        const auto snap = insp->take_snapshot({
            .search = std::string(search_buf_.data()),
            .only_writable = only_writable_,
        });
        ImGui::Text("Subsystems: %zu | Snapshot: %.3f ms", snap.subsystems.size(), snap.snapshot_ms);
        ImGui::Separator();

        ImGui::BeginChild("##f3a_scroll", ImVec2(0.0f, 0.0f), false);
        for (const auto& sub : snap.subsystems) {
            const std::string hdr = sub.display_name + " [" + sub.category + "] (" +
                                    std::to_string(sub.properties.size()) + ")";
            if (!ImGui::CollapsingHeader(hdr.c_str())) continue;
            for (const auto& prop : sub.properties) {
                ImGui::PushID((sub.id + "." + prop.key).c_str());
                tool_style::field_label(prop.key.c_str());
                if (!prop.writable) {
                    ImGui::TextWrapped("%s %s", prop.value.c_str(), prop.unit.c_str());
                } else {
                    std::array<char, 128> buf{};
                    std::snprintf(buf.data(), buf.size(), "%s", prop.value.c_str());
                    if (ImGui::InputText("##value", buf.data(), buf.size(),
                                         ImGuiInputTextFlags_EnterReturnsTrue)) {
                        const std::string next_val(buf.data());
                        if (next_val != prop.value) {
                            if (ctx.commands) {
                                std::string b_json, a_json;
                                (void)glz::write_json(prop.value, b_json);
                                (void)glz::write_json(next_val, a_json);
                                prefab::EditCommand cmd{};
                                cmd.label = "F3-A " + sub.id + "." + prop.key;
                                cmd.source = "inspector";
                                cmd.timestamp_ms = ctx.timestamp_ms;
                                cmd.ops.push_back(prefab::EditOp{
                                    .kind = "set_subsystem_property",
                                    .target_id = sub.id,
                                    .property_path = prop.key,
                                    .before_json = std::move(b_json),
                                    .after_json = std::move(a_json),
                                });
                                (void)ctx.commands->execute(std::move(cmd), false);
                            } else {
                                (void)insp->set_property(sub.id, prop.key, next_val);
                            }
                        }
                    }
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
        ImGui::End();
    }

private:
    bool visible_ = false; // Plug-in panel starts closed until toggled in top bar (zero F3-A polling cost!).
    bool only_writable_ = false;
    std::array<char, 64> search_buf_{};
};

} // namespace

std::unique_ptr<IOverlayPanel> create_prefab_outliner_panel() {
    return std::make_unique<PrefabOutlinerPanel>();
}
std::unique_ptr<IOverlayPanel> create_transform_gizmo_panel() {
    return std::make_unique<TransformGizmoPanel>();
}
std::unique_ptr<IOverlayPanel> create_debug_draw_panel() {
    return std::make_unique<DebugDrawPanel>();
}
std::unique_ptr<IOverlayPanel> create_history_panel() {
    return std::make_unique<HistoryPanel>();
}
std::unique_ptr<IOverlayPanel> create_subsystem_inspector_panel() {
    return std::make_unique<SubsystemInspectorPanel>();
}

} // namespace yr::editor_overlay
