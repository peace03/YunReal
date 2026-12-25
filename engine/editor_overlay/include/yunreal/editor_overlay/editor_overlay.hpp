#pragma once

// Phase G2-a: Light in-game edit & debug overlay (Dear ImGui 1.93.1 + imGuIZMO.quat v4.0 +
// hardware depth-tested debug line batcher + pluggable F3-A Subsystem Inspector panel).
//
// ZERO-COST GUARANTEE WHEN OFF:
// Default constructed with enabled = false. While disabled:
//  - No ImGui context is created
//  - No shaders are compiled and no Vulkan pipelines/buffers/textures are allocated
//  - render() and handle_event() return immediately without touching ECS, physics, or GPU
//  - Produces 0 pixel difference and 0.00 ms runtime overhead.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/editor_overlay/debug_line_batcher.hpp"
#include "yunreal/editor_overlay/gizmo_controller.hpp"
#include "yunreal/editor_overlay/overlay_panel.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/prefab/command_stack.hpp"
#include "yunreal/prefab/prefab_registry.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace yr::editor_overlay {

struct OverlayRenderParams {
    ecs::World* world = nullptr;
    prefab::PrefabRegistry* prefabs = nullptr;
    prefab::CommandStack* commands = nullptr;
    const physics::PhysicsWorld* physics_world = nullptr;
    const nav::NavMesh* navmesh = nullptr;
    inspector::SubsystemInspector* subsystem_inspector = nullptr;
    std::function<inspector::SubsystemInspector*()> ensure_subsystem_inspector{};
    std::function<void(std::string_view kind, f32 intensity)> camera_splash{}; ///< Lens Droplets buttons
    GizmoCamera camera{};
    rhi::TextureHandle color_target{};
    rhi::Format color_format = rhi::Format::RGBA8_UNORM;
    rhi::TextureHandle depth_target{};
    u32 width = 1280;
    u32 height = 720;
    f32 dt = 1.0f / 60.0f;
    u64 timestamp_ms = 0;
    /// Errors to keep on screen (e.g. hot reload), one line each. They get their own area at the bottom;
    /// the panels make room.
    std::vector<std::string> alerts;
};

struct OverlayFrameStats {
    bool rendered = false;
    DebugLineRenderStats lines{};
    u32 imgui_vertices = 0;
    u32 imgui_indices = 0;
    u32 imgui_draw_calls = 0;
    u32 visible_panels = 0;
    bool gizmo_hovered = false;
    bool gizmo_dragging = false;
};

struct OverlayInputResult {
    bool consumed = false;
    bool wants_mouse = false;
    bool wants_keyboard = false;
};

/// Lightweight in-game edit & debug overlay. Disabled by default (zero GPU/CPU cost).
class EditorOverlay {
public:
    EditorOverlay();
    ~EditorOverlay();

    EditorOverlay(const EditorOverlay&) = delete;
    EditorOverlay& operator=(const EditorOverlay&) = delete;

    void set_shader_root(std::filesystem::path shader_root);

    /// Toggles the overlay on/off. Turning on does lazy GPU/ImGui init on the next render().
    void set_enabled(bool enabled) noexcept { enabled_ = enabled; }
    [[nodiscard]] bool is_enabled() const noexcept { return enabled_; }
    void toggle_enabled() noexcept { enabled_ = !enabled_; }

    /// Releases all GPU resources and destroys the ImGui context cleanly.
    void shutdown(rhi::IRhiDevice* device);

    /// Registers a custom pluggable panel (or replaces one with the same id).
    void register_panel(std::unique_ptr<IOverlayPanel> panel);
    [[nodiscard]] IOverlayPanel* find_panel(std::string_view id) noexcept;
    [[nodiscard]] const std::vector<std::unique_ptr<IOverlayPanel>>& panels() const noexcept {
        return panels_;
    }

    /// Feeds a platform event when enabled; immediate no-op when disabled.
    [[nodiscard]] OverlayInputResult handle_event(const platform::Event& ev,
                                                  prefab::CommandStack* commands = nullptr);

    /// Renders debug lines (with depth-test toggle), 3D gizmos, and Dear ImGui 1.93.1 +
    /// imGuIZMO.quat v4.0 panels over `params.color_target`. Immediate no-op when disabled.
    [[nodiscard]] Result<OverlayFrameStats> render(rhi::IRhiDevice& device,
                                                   const OverlayRenderParams& params);

    [[nodiscard]] GizmoController& gizmo() noexcept { return gizmo_; }
    [[nodiscard]] const GizmoController& gizmo() const noexcept { return gizmo_; }
    [[nodiscard]] DebugDrawFlags& debug_flags() noexcept { return debug_flags_; }
    [[nodiscard]] const DebugDrawFlags& debug_flags() const noexcept { return debug_flags_; }
    [[nodiscard]] DebugLineBatcher& line_batcher() noexcept { return line_batcher_; }

    void select_entity(std::string entity_id) { selected_entity_id_ = std::move(entity_id); }
    [[nodiscard]] const std::string& selected_entity_id() const noexcept { return selected_entity_id_; }
    [[nodiscard]] const std::string& status_message() const noexcept { return status_message_; }
    [[nodiscard]] bool wants_mouse() const noexcept { return enabled_ && wants_mouse_; }
    [[nodiscard]] bool wants_keyboard() const noexcept { return enabled_ && wants_keyboard_; }
    [[nodiscard]] bool is_gpu_initialized() const noexcept;

private:
    struct GpuState;

    void draw_top_bar(u32 width);
    [[nodiscard]] f32 draw_alerts(const std::vector<std::string>& alerts, f32 width, f32 height);
    void draw_panels(OverlayFrameContext& ctx, f32 bottom_inset, OverlayFrameStats& stats);

    [[nodiscard]] Result<void> ensure_initialized(rhi::IRhiDevice& device);
    void ensure_default_panels();

    bool enabled_ = false;
    bool default_panels_installed_ = false;
    bool wants_mouse_ = false;
    bool wants_keyboard_ = false;
    f32 bar_height_ = 40.0f; ///< top bar, grows by a row when the toggles wrap
    std::unordered_map<std::string, OverlayRect> placed_; ///< last rectangle given to each docked panel

    std::filesystem::path shader_root_;
    GizmoController gizmo_;
    DebugDrawFlags debug_flags_;
    DebugLineBatcher line_batcher_;
    DebugLineRenderStats last_line_stats_;
    GizmoInputState frame_input_;
    std::string selected_entity_id_;
    std::string status_message_;
    std::vector<std::unique_ptr<IOverlayPanel>> panels_;
    std::unique_ptr<GpuState> gpu_;
};

} // namespace yr::editor_overlay
