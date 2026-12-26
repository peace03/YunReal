#include "editor_panels.hpp"
#include "editor_inspector.hpp"
#include "editor_math.hpp"
#include "editor_split_view.hpp"
#include "editor_update_panel.hpp"
#include "editor_viewport.hpp"

#include "yunreal/ecs/components.hpp"
#include "yunreal/editor/editor_app.hpp"
#include "yunreal/editor_overlay/tool_style.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <format>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace yr::editor {

namespace tool_style = editor_overlay::tool_style;

namespace {

/// Tab bar, two rows of controls and the window padding.
[[nodiscard]] f32 toolbar_height() {
    return ImGui::GetFrameHeight() + 2.0f * ImGui::GetStyle().WindowPadding.y + 2.0f * tool_style::kRowHeight +
           tool_style::kTight;
}

[[nodiscard]] std::string to_lower(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

void build_default_dock_layout(ImGuiID dockspace_id, ImVec2 pos, ImVec2 size) {
    ImGui::DockBuilderRemoveNode(dockspace_id);
    ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodePos(dockspace_id, pos);
    ImGui::DockBuilderSetNodeSize(dockspace_id, size);

    ImGuiID main_id = dockspace_id;
    ImGuiID top_id = 0;
    ImGuiID left_id = 0;
    ImGuiID right_id = 0;
    ImGuiID bottom_id = 0;

    // Panels have a size in pixels, a little more on large screens; the viewport takes the rest.
    const f32 left_width = std::clamp(size.x * 0.2f, 280.0f, 360.0f);
    const f32 right_width = std::clamp(size.x * 0.22f, 360.0f, 440.0f);
    const f32 body_height = size.y - toolbar_height();
    const f32 bottom_height = (std::max)(body_height * 0.28f, 240.0f);
    const auto share = [](f32 px, f32 total) { return std::clamp(px / (std::max)(total, 1.0f), 0.05f, 0.4f); };
    ImGui::DockBuilderSplitNode(main_id, ImGuiDir_Up, share(toolbar_height(), size.y), &top_id, &main_id);
    ImGui::DockBuilderSplitNode(main_id, ImGuiDir_Left, share(left_width, size.x), &left_id, &main_id);
    ImGui::DockBuilderSplitNode(main_id, ImGuiDir_Right, share(right_width, size.x - left_width), &right_id, &main_id);
    ImGui::DockBuilderSplitNode(main_id, ImGuiDir_Down, share(bottom_height, body_height), &bottom_id, &main_id);
    if (ImGuiDockNode* top = ImGui::DockBuilderGetNode(top_id)) {
        top->SetLocalFlags(top->LocalFlags | ImGuiDockNodeFlags_NoResizeY);
    }

    ImGui::DockBuilderDockWindow("Transport Toolbar", top_id);
    ImGui::DockBuilderDockWindow("Scene Hierarchy", left_id);
    ImGui::DockBuilderDockWindow("Component Inspector", right_id);
    ImGui::DockBuilderDockWindow("3D Viewport", main_id);
    ImGui::DockBuilderDockWindow("GPU Profiler & Telemetry", bottom_id);
    ImGui::DockBuilderDockWindow("AI Bridge / MCP Live Console", bottom_id);
    ImGui::DockBuilderFinish(dockspace_id);
}

void draw_transport_toolbar_panel(EditorApp& app) {
    if (!ImGui::Begin("Transport Toolbar", nullptr,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImGui::End();
        return;
    }

    if (ImGui::Button(app.is_playing() ? "Pause" : "Play")) {
        app.set_playing(!app.is_playing());
        app.set_status_message(app.is_playing() ? "Simulation Playing" : "Simulation Paused");
    }
    ImGui::SameLine();
    if (ImGui::Button("Step")) {
        if (auto step_res = app.step_simulation_once(); !step_res) {
            app.set_status_message("Step failed: " + step_res.error().message);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Reload Scripts")) {
        if (auto rel = app.reload_scripts(); !rel) {
            app.set_status_message("Script reload failed: " + rel.error().message);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Save Scene")) {
        if (auto saved = app.save_active_scene(); !saved) {
            app.set_status_message("Save failed: " + saved.error().message);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Profile")) {
        if (auto prof = app.refresh_profiler(1); !prof) {
            app.set_status_message("Profile failed: " + prof.error().message);
        }
    }

    ImGui::SameLine(0.0f, 2.0f * tool_style::kGap);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("AOV");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(144.0f);
    int aov_idx = static_cast<int>(app.active_aov());
    std::array<const char*, kAovChannelCount> aov_labels{};
    for (u32 i = 0; i < kAovChannelCount; ++i) {
        aov_labels[i] = aov_channel_label(static_cast<AovChannel>(i));
    }
    if (ImGui::Combo("##AOV", &aov_idx, aov_labels.data(), static_cast<int>(kAovChannelCount))) {
        app.set_active_aov(static_cast<AovChannel>(aov_idx));
    }

    ImGui::SameLine(0.0f, 2.0f * tool_style::kGap);
    const auto op = app.gizmo_operation();
    if (ImGui::RadioButton("Translate", op == GizmoOperation::Translate)) {
        app.set_gizmo_operation(GizmoOperation::Translate);
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("Rotate", op == GizmoOperation::Rotate)) {
        app.set_gizmo_operation(GizmoOperation::Rotate);
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("Scale", op == GizmoOperation::Scale)) {
        app.set_gizmo_operation(GizmoOperation::Scale);
    }

    ImGui::SameLine(0.0f, 2.0f * tool_style::kGap);
    const auto space = app.gizmo_space();
    if (ImGui::RadioButton("World", space == GizmoSpace::World)) {
        app.set_gizmo_space(GizmoSpace::World);
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("Local", space == GizmoSpace::Local)) {
        app.set_gizmo_space(GizmoSpace::Local);
    }

    // Second row, so a long message is never cut by the controls.
    draw_engine_menu(app);
    ImGui::SameLine();
    draw_split_view_menu(app);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", app.status_message().c_str());

    ImGui::End();
}

void draw_hierarchy_node(
    EditorApp& app,
    flecs::entity entity,
    const std::unordered_map<u64, std::vector<flecs::entity>>& children_map,
    const std::string& filter_lower) {
    const u64 eid = static_cast<u64>(entity.id());
    const std::string id_str = entity.name().c_str() ? std::string(entity.name().c_str()) : "";
    std::string label = id_str;
    if (entity.has<ecs::Name>()) {
        const auto& n = entity.get<ecs::Name>();
        if (!n.value.empty() && n.value != id_str) {
            label += " (" + n.value + ")";
        }
    }
    if (flecs::entity prefab = entity.target(flecs::IsA); prefab.is_valid()) {
        label += " [IsA: " + std::string(prefab.name().c_str()) + "]";
    }

    const auto child_it = children_map.find(eid);
    const bool has_children = (child_it != children_map.end() && !child_it->second.empty());

    const bool matches_self =
        filter_lower.empty() || to_lower(label).find(filter_lower) != std::string::npos;
    if (!matches_self && !has_children) {
        return;
    }

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
                               ImGuiTreeNodeFlags_DefaultOpen;
    if (!has_children) {
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    }
    if (app.selected_entity_id() == id_str) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }

    const bool open = ImGui::TreeNodeEx(
        reinterpret_cast<void*>(static_cast<uintptr_t>(eid)), flags, "%s", label.c_str());
    if (ImGui::IsItemClicked()) {
        app.select_entity(id_str);
    }
    const f32 label_x = ImGui::GetItemRectMin().x + ImGui::GetTreeNodeToLabelSpacing();
    if (ImGui::IsItemHovered() && label_x + ImGui::CalcTextSize(label.c_str()).x > ImGui::GetItemRectMax().x) {
        ImGui::SetTooltip("%s", label.c_str()); // the panel edge cuts it
    }

    if (has_children && open) {
        for (flecs::entity child : child_it->second) {
            draw_hierarchy_node(app, child, children_map, filter_lower);
        }
        ImGui::TreePop();
    }
}

void draw_scene_hierarchy_panel(EditorApp& app) {
    if (!ImGui::Begin("Scene Hierarchy")) {
        ImGui::End();
        return;
    }

    std::array<char, 128> filter_buf{};
    const auto& cur_filter = app.hierarchy_filter();
    const size_t copy_len = (std::min)(cur_filter.size(), filter_buf.size() - 1u);
    if (copy_len > 0) {
        std::memcpy(filter_buf.data(), cur_filter.data(), copy_len);
    }
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::InputTextWithHint("##hierarchy_filter", "Search entities...", filter_buf.data(),
                                 filter_buf.size())) {
        app.hierarchy_filter() = std::string(filter_buf.data());
    }
    ImGui::Separator();

    std::vector<flecs::entity> all_entities;
    app.runtime().world().raw().each([&](flecs::entity e) {
        if (detail::is_user_scene_entity(e)) {
            all_entities.push_back(e);
        }
    });
    std::sort(all_entities.begin(), all_entities.end(), [](flecs::entity a, flecs::entity b) {
        return a.id() < b.id();
    });

    std::vector<flecs::entity> roots;
    std::unordered_map<u64, std::vector<flecs::entity>> children_map;
    for (flecs::entity e : all_entities) {
        flecs::entity parent = e.target(flecs::ChildOf);
        if (parent.is_valid() && detail::is_user_scene_entity(parent)) {
            children_map[static_cast<u64>(parent.id())].push_back(e);
        } else {
            roots.push_back(e);
        }
    }

    ImGui::TextDisabled("Entities: %zu", all_entities.size());
    const std::string filter_lower = to_lower(app.hierarchy_filter());
    for (flecs::entity root : roots) {
        draw_hierarchy_node(app, root, children_map, filter_lower);
    }

    ImGui::End();
}

/// Numbers line up on their last digit.
void right_aligned(const std::string& text) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                         (std::max)(0.0f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(text.c_str()).x));
    ImGui::TextUnformatted(text.c_str());
}

void draw_profiler_panel(EditorApp& app) {
    if (!ImGui::Begin("GPU Profiler & Telemetry")) {
        ImGui::End();
        return;
    }

    const auto& rep = app.last_frame_report();
    const auto& stats = app.runtime().last_frame_stats();

    if (ImGui::Button("Refresh Profile (MCP)")) {
        app.defer_ui_action([&app] { (void)app.refresh_profiler(1); });
    }
    ImGui::TextWrapped("Frame #%llu | %ux%u | CPU: %.2f ms | GPU: %.2f ms | VRAM: %.0f MB",
                static_cast<unsigned long long>(rep.frame_index), rep.width, rep.height,
                rep.total_cpu_ms, rep.total_gpu_ms, rep.vram_used_mb);
    ImGui::TextWrapped(
        "Draws: %u | Passes: %u | Particles: %u | Validation Errors: %u | Physics Hash: 0x%llX",
        stats.draw_calls, stats.active_passes, stats.alive_particles, rep.validation_errors,
        static_cast<unsigned long long>(app.last_physics_state_hash()));
    ImGui::Separator();

    if (ImGui::BeginTable("PassTimingsTable", 5,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_ScrollY)) {
        ImGui::TableSetupColumn("Pass", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("GPU (ms)");
        ImGui::TableSetupColumn("Draw Calls");
        ImGui::TableSetupColumn("Triangles");
        ImGui::TableSetupColumn("Meshlets");
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
        for (int c = 0; c < ImGui::TableGetColumnCount(); ++c) {
            ImGui::TableSetColumnIndex(c);
            if (c == 0) ImGui::TextUnformatted(ImGui::TableGetColumnName(c));
            else right_aligned(ImGui::TableGetColumnName(c));
        }

        for (const auto& pass : rep.passes) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(pass.pass_name.c_str());
            ImGui::TableSetColumnIndex(1);
            right_aligned(std::format("{:.3f}", pass.gpu_time_ms));
            ImGui::TableSetColumnIndex(2);
            right_aligned(std::to_string(pass.draw_calls));
            ImGui::TableSetColumnIndex(3);
            right_aligned(std::to_string(pass.triangles));
            ImGui::TableSetColumnIndex(4);
            right_aligned(std::to_string(pass.meshlets));
        }
        ImGui::EndTable();
    }

    ImGui::End();
}

void draw_mcp_console_panel(EditorApp& app) {
    if (!ImGui::Begin("AI Bridge / MCP Live Console")) {
        ImGui::End();
        return;
    }

    // Phase H-a: credit of the live Poly Haven API (asset.search_polyhaven / fetch_polyhaven).
    ImGui::TextDisabled("Asset search: Powered by Poly Haven (polyhaven.com, CC0 assets)");
    if (ImGui::Button("tools/list")) {
        app.defer_ui_action([&app] {
            (void)app.execute_mcp_json_rpc(R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})");
        });
    }
    tool_style::same_line_if_fits(tool_style::button_width("scene.inspect"));
    if (ImGui::Button("scene.inspect")) {
        app.defer_ui_action([&app] {
            (void)app.execute_mcp_json_rpc(
                R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"scene.inspect","arguments":{}}})");
        });
    }
    tool_style::same_line_if_fits(tool_style::button_width("sim.step"));
    if (ImGui::Button("sim.step")) {
        app.defer_ui_action([&app] { (void)app.step_simulation_once(); });
    }
    tool_style::same_line_if_fits(tool_style::button_width("render.profile_frame"));
    if (ImGui::Button("render.profile_frame")) {
        app.defer_ui_action([&app] { (void)app.refresh_profiler(1); });
    }
    tool_style::same_line_if_fits(tool_style::button_width("script.reload"));
    if (ImGui::Button("script.reload")) {
        app.defer_ui_action([&app] { (void)app.reload_scripts(); });
    }
    tool_style::same_line_if_fits(tool_style::button_width("Clear"));
    if (ImGui::Button("Clear")) {
        app.clear_mcp_console();
    }
    tool_style::same_line_if_fits(ImGui::CalcTextSize("Live Sync Events: 000").x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Live Sync Events: %llu",
                        static_cast<unsigned long long>(app.live_sync_count()));

    std::array<char, 16384> req_buf{}; // fits multi-op scene.patch requests
    auto& input_str = app.mcp_input_buffer();
    const size_t copy_len = (std::min)(input_str.size(), req_buf.size() - 1u);
    if (copy_len > 0) {
        std::memcpy(req_buf.data(), input_str.data(), copy_len);
    }
    constexpr f32 kSendWidth = 112.0f;
    ImGui::SetNextItemWidth(-(kSendWidth + tool_style::kGap));
    const bool submitted = ImGui::InputText("##mcp_rpc_input", req_buf.data(), req_buf.size(),
                                            ImGuiInputTextFlags_EnterReturnsTrue);
    input_str = std::string(req_buf.data());
    ImGui::SameLine();
    if (ImGui::Button("Send RPC", ImVec2(kSendWidth, 0.0f)) || submitted) {
        if (!input_str.empty()) {
            app.defer_ui_action([&app, request = input_str] {
                (void)app.execute_mcp_json_rpc(request);
            });
        }
    }

    ImGui::Separator();
    ImGui::BeginChild("McpLogScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
    for (const auto& entry : app.mcp_console_log()) {
        if (entry.is_live_sync) {
            ImGui::TextColored(ImVec4(0.4f, 0.85f, 1.0f, 1.0f), "[LIVE SYNC] %s",
                               entry.label.c_str());
        } else if (entry.is_error) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "[MCP ERR] %s",
                               entry.label.c_str());
        } else {
            ImGui::TextColored(ImVec4(0.55f, 0.95f, 0.55f, 1.0f), "[MCP OK] %s",
                               entry.label.c_str());
        }
        if (!entry.response_json.empty()) {
            const std::string preview = entry.response_json.size() > 240
                                            ? (entry.response_json.substr(0, 240) + "...")
                                            : entry.response_json;
            ImGui::TextWrapped("%s", preview.c_str());
        }
    }
    ImGui::EndChild();

    ImGui::End();
}

} // namespace

void draw_editor_ui(EditorApp& app) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const f32 banner = draw_update_banner(app); // 0 without an update: the layout is then untouched
    const ImVec2 host_pos(viewport->WorkPos.x, viewport->WorkPos.y + banner);
    const ImVec2 host_size(viewport->WorkSize.x, (std::max)(viewport->WorkSize.y - banner, 1.0f));
    ImGui::SetNextWindowPos(host_pos);
    ImGui::SetNextWindowSize(host_size);
    ImGui::SetNextWindowViewport(viewport->ID);

    const ImGuiWindowFlags host_flags =
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
        ImGuiWindowFlags_NoBackground;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("YunRealEditorDockHost", nullptr, host_flags);
    ImGui::PopStyleVar(3);

    const ImGuiID dockspace_id = ImGui::GetID("YunRealEditorDockSpace");
    if (!app.dock_layout_initialized()) {
        app.dock_layout_initialized() = true;
        build_default_dock_layout(dockspace_id, viewport->WorkPos, viewport->WorkSize); // full size: dismissing the banner restores it exactly
    }
    ImGui::DockSpace(dockspace_id, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_None);
    ImGui::End();

    draw_transport_toolbar_panel(app);
    draw_scene_hierarchy_panel(app);
    draw_viewport_panel(app);
    draw_component_inspector_panel(app);
    draw_profiler_panel(app);
    draw_mcp_console_panel(app);
}

} // namespace yr::editor
