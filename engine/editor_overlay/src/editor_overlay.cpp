#include "yunreal/editor_overlay/editor_overlay.hpp"

#include "overlay_imgui_rhi.hpp"
#include "yunreal/editor_overlay/tool_style.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <glm/gtc/type_ptr.hpp>

namespace yr::editor_overlay {

namespace {

struct ScopedImGuiContext {
    ImGuiContext* prev = nullptr;
    explicit ScopedImGuiContext(ImGuiContext* next) noexcept : prev(ImGui::GetCurrentContext()) {
        ImGui::SetCurrentContext(next);
    }
    ~ScopedImGuiContext() noexcept { ImGui::SetCurrentContext(prev); }
};

[[nodiscard]] ImGuiKey map_key_name(std::string_view name) noexcept {
    if (name == "backspace") return ImGuiKey_Backspace;
    if (name == "return" || name == "enter") return ImGuiKey_Enter;
    if (name == "escape") return ImGuiKey_Escape;
    if (name == "tab") return ImGuiKey_Tab;
    if (name == "delete") return ImGuiKey_Delete;
    if (name == "left") return ImGuiKey_LeftArrow;
    if (name == "right") return ImGuiKey_RightArrow;
    if (name == "up") return ImGuiKey_UpArrow;
    if (name == "down") return ImGuiKey_DownArrow;
    if (name == "z") return ImGuiKey_Z;
    if (name == "y") return ImGuiKey_Y;
    if (name == "w") return ImGuiKey_W;
    if (name == "e") return ImGuiKey_E;
    if (name == "r") return ImGuiKey_R;
    if (name == "b") return ImGuiKey_B;
    if (name == "g") return ImGuiKey_G;
    if (name == "left ctrl" || name == "right ctrl") return ImGuiKey_LeftCtrl;
    if (name == "left shift" || name == "right shift") return ImGuiKey_LeftShift;
    return ImGuiKey_None;
}

} // namespace

struct EditorOverlay::GpuState {
    ImGuiContext* imgui_ctx = nullptr;
    detail::OverlayImGuiRhi imgui_rhi;
    DebugLineRenderer line_renderer;
    bool ctrl_held = false;
    bool shift_held = false;
};

EditorOverlay::EditorOverlay() = default;

EditorOverlay::~EditorOverlay() {
    if (gpu_ && gpu_->imgui_ctx) {
        ImGui::DestroyContext(gpu_->imgui_ctx);
        gpu_->imgui_ctx = nullptr;
    }
}

void EditorOverlay::set_shader_root(std::filesystem::path shader_root) {
    shader_root_ = std::move(shader_root);
}

bool EditorOverlay::is_gpu_initialized() const noexcept {
    return gpu_ != nullptr && gpu_->imgui_ctx != nullptr && gpu_->imgui_rhi.is_initialized();
}

void EditorOverlay::ensure_default_panels() {
    if (default_panels_installed_) return;
    default_panels_installed_ = true;
    register_panel(create_prefab_outliner_panel());
    register_panel(create_transform_gizmo_panel());
    register_panel(create_debug_draw_panel());
    register_panel(create_history_panel());
    register_panel(create_subsystem_inspector_panel());
    register_panel(create_grass_biome_panel());
    register_panel(create_lens_droplets_panel());
}

void EditorOverlay::register_panel(std::unique_ptr<IOverlayPanel> panel) {
    if (!panel) return;
    const std::string_view pid = panel->id();
    for (auto& existing : panels_) {
        if (existing && existing->id() == pid) {
            existing = std::move(panel);
            return;
        }
    }
    panels_.push_back(std::move(panel));
}

IOverlayPanel* EditorOverlay::find_panel(std::string_view id) noexcept {
    ensure_default_panels();
    for (auto& p : panels_) {
        if (p && p->id() == id) return p.get();
    }
    return nullptr;
}

Result<void> EditorOverlay::ensure_initialized(rhi::IRhiDevice& device) {
    if (is_gpu_initialized()) {
        return {};
    }
    ensure_default_panels();
    if (!gpu_) {
        gpu_ = std::make_unique<GpuState>();
    }
    if (!gpu_->imgui_ctx) {
        IMGUI_CHECKVERSION();
        gpu_->imgui_ctx = ImGui::CreateContext();
        if (!gpu_->imgui_ctx) {
            return make_error(ErrorCode::Unknown, "Failed to create EditorOverlay ImGui context.");
        }
        ScopedImGuiContext scope(gpu_->imgui_ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        tool_style::apply();
        (void)tool_style::add_font(*io.Fonts);
    }

    ScopedImGuiContext scope(gpu_->imgui_ctx);
    if (!gpu_->imgui_rhi.is_initialized()) {
        if (auto r = gpu_->imgui_rhi.initialize(device, shader_root_); !r) {
            return r;
        }
    }
    if (!gpu_->line_renderer.is_initialized()) {
        if (auto r = gpu_->line_renderer.initialize(device, shader_root_); !r) {
            return r;
        }
    }
    return {};
}

void EditorOverlay::shutdown(rhi::IRhiDevice* device) {
    if (!gpu_) return;
    if (device != nullptr) {
        gpu_->line_renderer.destroy(*device);
        if (gpu_->imgui_ctx) {
            ScopedImGuiContext scope(gpu_->imgui_ctx);
            gpu_->imgui_rhi.destroy(*device);
        }
    }
    if (gpu_->imgui_ctx) {
        ImGui::DestroyContext(gpu_->imgui_ctx);
        gpu_->imgui_ctx = nullptr;
    }
    gpu_.reset();
    placed_.clear();
    wants_mouse_ = false;
    wants_keyboard_ = false;
}

OverlayInputResult EditorOverlay::handle_event(const platform::Event& ev,
                                               prefab::CommandStack* commands) {
    OverlayInputResult out{};
    if (!enabled_) {
        return out;
    }

    if (gpu_ && gpu_->imgui_ctx) {
        ScopedImGuiContext scope(gpu_->imgui_ctx);
        ImGuiIO& io = ImGui::GetIO();
        switch (ev.type) {
        case platform::EventType::MouseMove:
            io.AddMousePosEvent(ev.mouse_x, ev.mouse_y);
            frame_input_.mouse_pos = {ev.mouse_x, ev.mouse_y};
            break;
        case platform::EventType::MouseButtonDown:
        case platform::EventType::MouseButtonUp: {
            const bool down = (ev.type == platform::EventType::MouseButtonDown);
            const int btn = (ev.key_code == 1) ? 0 : (ev.key_code == 3) ? 1 : (ev.key_code == 2) ? 2 : -1;
            if (btn >= 0) io.AddMouseButtonEvent(btn, down);
            frame_input_.mouse_pos = {ev.mouse_x, ev.mouse_y};
            if (btn == 0) {
                frame_input_.left_pressed = frame_input_.left_pressed || (down && !frame_input_.left_down);
                frame_input_.left_released = frame_input_.left_released || (!down && frame_input_.left_down);
                frame_input_.left_down = down;
            }
            break;
        }
        case platform::EventType::MouseWheel:
            io.AddMouseWheelEvent(ev.wheel_x, ev.wheel_y);
            break;
        case platform::EventType::KeyDown:
        case platform::EventType::KeyUp: {
            const bool down = (ev.type == platform::EventType::KeyDown);
            const ImGuiKey key = map_key_name(ev.key_name);
            if (key == ImGuiKey_LeftCtrl) {
                gpu_->ctrl_held = down;
                io.AddKeyEvent(ImGuiMod_Ctrl, down);
            } else if (key == ImGuiKey_LeftShift) {
                gpu_->shift_held = down;
                io.AddKeyEvent(ImGuiMod_Shift, down);
            } else if (key != ImGuiKey_None) {
                io.AddKeyEvent(key, down);
            }
            frame_input_.ctrl_held = gpu_->ctrl_held;

            if (down && !io.WantTextInput) {
                if (gpu_->ctrl_held && ev.key_name == "z" && commands) {
                    if (gpu_->shift_held) (void)commands->redo();
                    else (void)commands->undo();
                    out.consumed = true;
                } else if (gpu_->ctrl_held && ev.key_name == "y" && commands) {
                    (void)commands->redo();
                    out.consumed = true;
                } else if (!gpu_->ctrl_held) {
                    if (ev.key_name == "w") gizmo_.set_mode(GizmoMode::Translate);
                    else if (ev.key_name == "e") gizmo_.set_mode(GizmoMode::Rotate);
                    else if (ev.key_name == "r") gizmo_.set_mode(GizmoMode::Scale);
                    else if (ev.key_name == "b") gizmo_.set_mode(GizmoMode::Bounds);
                    else if (ev.key_name == "g") debug_flags_.depth_test = !debug_flags_.depth_test;
                }
            }
            break;
        }
        default:
            break;
        }
        wants_mouse_ = io.WantCaptureMouse || gizmo_.is_dragging();
        wants_keyboard_ = io.WantCaptureKeyboard;
        out.wants_mouse = wants_mouse_;
        out.wants_keyboard = wants_keyboard_;
        out.consumed = out.consumed || wants_mouse_ || wants_keyboard_;
    }
    return out;
}

/// Panel toggles, depth mode and the last status message.
void EditorOverlay::draw_top_bar(u32 width) {
    const ImGuiStyle& st = ImGui::GetStyle();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(static_cast<f32>(width), bar_height_));
    constexpr ImGuiWindowFlags kBarFlags =
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f)); // the bars are lower than any panel
    if (ImGui::Begin("##g2a_overlay_bar", nullptr, kBarFlags)) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "Overlay (F1)");
        // Wraps instead of being cut off on narrow viewports.
        for (auto& panel : panels_) {
            if (!panel) continue;
            tool_style::same_line_if_fits(tool_style::checkbox_width(panel->title().data()));
            bool vis = panel->visible();
            if (ImGui::Checkbox(panel->title().data(), &vis)) {
                panel->set_visible(vis);
            }
        }
        const char* depth = debug_flags_.depth_test ? "Depth: on" : "Depth: x-ray";
        tool_style::same_line_if_fits(ImGui::CalcTextSize("Depth: x-ray").x);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", depth);
        if (!status_message_.empty()) {
            tool_style::same_line_if_fits(ImGui::CalcTextSize(status_message_.c_str()).x);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(ImVec4(0.95f, 0.85f, 0.35f, 1.0f), "%s", status_message_.c_str());
        }
        bar_height_ = ImGui::GetCursorPosY() - st.ItemSpacing.y + st.WindowPadding.y;
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

/// Error lines across the full width at the bottom, above every panel. Returns their height.
f32 EditorOverlay::draw_alerts(const std::vector<std::string>& alerts, f32 width, f32 height) {
    if (alerts.empty()) return 0.0f;
    const ImGuiStyle& st = ImGui::GetStyle();
    const f32 rows = static_cast<f32>(alerts.size());
    const f32 area = rows * ImGui::GetTextLineHeight() + (rows - 1.0f) * st.ItemSpacing.y + 2.0f * st.WindowPadding.y;
    ImGui::SetNextWindowPos(ImVec2(0.0f, height - area));
    ImGui::SetNextWindowSize(ImVec2(width, area));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f)); // the bars are lower than any panel
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.18f, 0.04f, 0.05f, 0.97f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.98f, 0.30f, 0.34f, 1.0f));
    if (ImGui::Begin("##overlay_alerts", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking)) {
        // A panel the user dragged down here goes below the message, not over it.
        ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        const f32 text_width = ImGui::GetContentRegionAvail().x;
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.78f, 0.78f, 1.0f));
        for (const std::string& line : alerts) {
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(text_width, ImGui::GetTextLineHeight()));
            ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), pos, ImGui::GetItemRectMax(), pos.x + text_width,
                                      line.data(), line.data() + line.size(), nullptr);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", line.c_str());
        }
        ImGui::PopStyleColor();
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
    return area;
}

void EditorOverlay::draw_panels(OverlayFrameContext& ctx, f32 bottom_inset, OverlayFrameStats& stats) {
    std::vector<IOverlayPanel*> shown;
    std::vector<PanelDock> docks;
    for (auto& panel : panels_) {
        if (!panel || !panel->visible()) continue;
        shown.push_back(panel.get());
        docks.push_back(panel->dock());
    }
    const std::vector<OverlayRect> rects =
        layout_panels(docks, static_cast<f32>(ctx.viewport_width), static_cast<f32>(ctx.viewport_height), bar_height_,
                      bottom_inset);
    for (usize i = 0; i < shown.size(); ++i) {
        if (docks[i].column != PanelDock::Column::Floating) {
            const OverlayRect& r = rects[i];
            const auto it = placed_.find(std::string(shown[i]->id()));
            // A window that is not where it was put was moved by the user: it stays there.
            bool moved = false;
            if (it != placed_.end()) {
                if (const ImGuiWindow* w = ImGui::FindWindowByName(shown[i]->title().data()); w != nullptr) {
                    const OverlayRect& p = it->second;
                    moved = std::abs(w->Pos.x - p.x) > 1.0f || std::abs(w->Pos.y - p.y) > 1.0f ||
                            std::abs(w->SizeFull.x - p.w) > 1.0f || std::abs(w->SizeFull.y - p.h) > 1.0f;
                }
            }
            if (!moved && (it == placed_.end() || it->second != r)) {
                ImGui::SetNextWindowPos(ImVec2(r.x, r.y));
                ImGui::SetNextWindowSize(ImVec2(r.w, r.h));
                placed_[std::string(shown[i]->id())] = r;
            }
        }
        shown[i]->draw(ctx);
        // A panel with nothing to show opens no window: its placement must not reach the next one.
        ImGui::GetCurrentContext()->NextWindowData.ClearFlags();
        ++stats.visible_panels;
    }
}

Result<OverlayFrameStats> EditorOverlay::render(rhi::IRhiDevice& device,
                                                const OverlayRenderParams& params) {
    OverlayFrameStats stats{};
    if (!enabled_) {
        // Strict zero-cost path when off: zero GPU work, zero ImGui work, 0 pixel diff.
        return stats;
    }
    if (!params.color_target.is_valid() || params.width == 0u || params.height == 0u) {
        return stats;
    }
    if (auto init = ensure_initialized(device); !init) {
        return std::unexpected(init.error());
    }

    // 1. Collect debug lines & update 3D viewport gizmo.
    line_batcher_.clear();
    if (params.world != nullptr) {
        if (debug_flags_.physics) {
            (void)collect_physics_debug_lines(*params.world, params.physics_world, line_batcher_);
        }
        if (debug_flags_.navmesh) {
            (void)collect_navmesh_debug_lines(params.navmesh, line_batcher_);
        }
        if (debug_flags_.lights) {
            (void)collect_light_debug_lines(*params.world, line_batcher_);
        }
        if (debug_flags_.bounds && gizmo_.mode() != GizmoMode::Bounds) {
            (void)collect_bounds_debug_lines(*params.world, selected_entity_id_, line_batcher_);
        }
    }

    frame_input_.timestamp_ms = params.timestamp_ms;
    frame_input_.ui_captured_mouse = wants_mouse_ && !gizmo_.is_dragging();

    GizmoInteractionResult gizmo_res{};
    if (params.world != nullptr && params.camera.valid) {
        gizmo_res = gizmo_.update_and_emit(*params.world, selected_entity_id_, params.camera,
                                           frame_input_, line_batcher_, params.commands);
        // Ray-pick on viewport click when neither UI nor gizmo handled it.
        if (frame_input_.left_pressed && !frame_input_.ui_captured_mouse &&
            !gizmo_res.hovered && !gizmo_res.dragging) {
            const std::string picked = gizmo_.pick_entity(*params.world, params.camera, frame_input_.mouse_pos);
            if (!picked.empty()) {
                selected_entity_id_ = picked;
            }
        }
    }

    if (line_batcher_.total_segments() > 0u && params.camera.valid) {
        std::array<f32, 16> vp_arr{};
        std::memcpy(vp_arr.data(), glm::value_ptr(params.camera.view_proj), sizeof(vp_arr));
        auto line_res = gpu_->line_renderer.render(
            device, params.color_target, params.color_format, params.depth_target,
            params.width, params.height, vp_arr, line_batcher_,
            debug_flags_.depth_test, debug_flags_.line_width_px);
        if (!line_res) return std::unexpected(line_res.error());
        last_line_stats_ = *line_res;
        stats.lines = *line_res;
    } else {
        last_line_stats_ = {};
    }

    // 2. Render Dear ImGui 1.93.1 + imGuIZMO.quat v4.0 panels over the scene.
    ScopedImGuiContext scope(gpu_->imgui_ctx);
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<f32>(params.width), static_cast<f32>(params.height));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    io.DeltaTime = (params.dt > 1e-5f && params.dt < 0.5f) ? params.dt : (1.0f / 60.0f);

    ImGui::NewFrame();

    draw_top_bar(params.width);
    const f32 alert_height =
        draw_alerts(params.alerts, static_cast<f32>(params.width), static_cast<f32>(params.height));

    OverlayFrameContext fctx{
        .world = params.world,
        .prefabs = params.prefabs,
        .commands = params.commands,
        .subsystem_inspector = params.subsystem_inspector,
        .ensure_subsystem_inspector = params.ensure_subsystem_inspector,
        .camera_splash = params.camera_splash,
        .gizmo = &gizmo_,
        .debug_flags = &debug_flags_,
        .last_line_stats = &last_line_stats_,
        .selected_entity_id = &selected_entity_id_,
        .status_message = &status_message_,
        .timestamp_ms = params.timestamp_ms,
        .viewport_width = params.width,
        .viewport_height = params.height,
    };

    draw_panels(fctx, alert_height, stats);

    ImGui::Render();
    wants_mouse_ = io.WantCaptureMouse || gizmo_res.dragging || gizmo_res.hovered;
    wants_keyboard_ = io.WantCaptureKeyboard;
    frame_input_.left_pressed = false;
    frame_input_.left_released = false;

    auto ui_res = gpu_->imgui_rhi.render(device, params.color_target, params.color_format,
                                         params.width, params.height, ImGui::GetDrawData());
    if (!ui_res) return std::unexpected(ui_res.error());

    stats.rendered = true;
    stats.imgui_vertices = ui_res->vertex_count;
    stats.imgui_indices = ui_res->index_count;
    stats.imgui_draw_calls = ui_res->draw_calls;
    stats.gizmo_hovered = gizmo_res.hovered;
    stats.gizmo_dragging = gizmo_res.dragging;
    return stats;
}

} // namespace yr::editor_overlay
