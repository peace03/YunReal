#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/editor/editor_types.hpp"
#include "yunreal/editor/engine_update.hpp"
#include "yunreal/editor/imgui_rhi_renderer.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <imgui.h>

#include <algorithm>
#include <deque>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::editor {

/// Collaborative YunReal Phase 4 live-sync editor integrating EngineRuntime,
/// Dear ImGui (docking), ImGuizmo, ImGuiRhiRenderer, and the 9-tool MCP registry.
/// Loads `font_path` (a TTF with Hangul, e.g. C:\Windows\Fonts\malgun.ttf) as the default font
/// with Latin + Hangul glyphs. Returns false and leaves ImGui's built-in font untouched if the
/// file is missing or unreadable. Must run before the font atlas is built.
bool load_korean_font(ImGuiIO& io, const std::filesystem::path& font_path, f32 pixel_size = 15.0f);

/// Merges a color emoji TTF (e.g. C:\Windows\Fonts\seguiemj.ttf, COLRv0) into the last-added font
/// via FreeType LoadColor. Returns false (no-op) if the file is missing or no base font exists.
/// Must run after the base font is added and before the atlas is built.
bool merge_emoji_font(ImGuiIO& io, const std::filesystem::path& font_path, f32 pixel_size = 15.0f);

class EditorApp {
public:
    EditorApp();
    ~EditorApp();

    EditorApp(const EditorApp&) = delete;
    EditorApp& operator=(const EditorApp&) = delete;
    EditorApp(EditorApp&&) = delete;
    EditorApp& operator=(EditorApp&&) = delete;

    [[nodiscard]] Result<void> initialize(const EditorConfig& config = {});
    void shutdown();

    [[nodiscard]] bool is_initialized() const noexcept {
        return initialized_;
    }

    [[nodiscard]] Result<ecs::SceneDocument> load_scene(const std::filesystem::path& scene_path);
    [[nodiscard]] Result<void> save_active_scene(const std::filesystem::path& override_path = {});
    [[nodiscard]] Result<void> resize(u32 width, u32 height);

    /// Steps hot-reload/simulation (when playing), renders 3D scene + ImGui + ImGuizmo,
    /// and submits to either `external_target` (swapchain) or the internal headless composite target.
    [[nodiscard]] Result<EditorFrameMetrics> tick_and_render_frame(
        rhi::TextureHandle external_target = {},
        rhi::Format target_format = rhi::Format::RGBA8_UNORM,
        f32 delta_seconds = 1.0f / 60.0f);

    /// Reads back the internal headless composite RGBA8 target.
    [[nodiscard]] Result<std::vector<u8>> readback_composite_rgba8() const;

    /// Saves the internal headless composite RGBA8 target as a PNG file on disk.
    [[nodiscard]] Result<void> export_composite_png(const std::filesystem::path& output_png) const;

    /// Selects an entity by its canonical scene ID / Flecs name.
    void select_entity(std::string_view entity_id);
    [[nodiscard]] const std::string& selected_entity_id() const noexcept {
        return selected_entity_id_;
    }

    /// Atomically patches an entity's Transform through MCP `scene.patch` live synchronization.
    [[nodiscard]] Result<std::string> patch_entity_transform(std::string_view entity_id,
                                                             const ecs::Transform& transform);

    /// Atomically patches any Glaze-serialized component JSON through MCP `scene.patch`.
    [[nodiscard]] Result<std::string> patch_entity_component_json(
        std::string_view entity_id,
        std::string_view component_key,
        std::string_view component_value_json);

    /// Executes a raw JSON-RPC 2.0 line against EngineRuntime's MCP registry and logs it.
    [[nodiscard]] std::string execute_mcp_json_rpc(std::string_view json_rpc_request);

    /// Invokes MCP `render.profile_frame`, `sim.step`, or `script.reload` with live console logging.
    [[nodiscard]] Result<ai_bridge::FrameReport> refresh_profiler(u32 frames = 1);
    [[nodiscard]] Result<runtime::SimStepResult> step_simulation_once();
    [[nodiscard]] Result<runtime::ScriptReloadSummary> reload_scripts();

    [[nodiscard]] runtime::EngineRuntime& runtime() noexcept {
        return runtime_;
    }
    [[nodiscard]] const runtime::EngineRuntime& runtime() const noexcept {
        return runtime_;
    }
    [[nodiscard]] ImGuiRhiRenderer& renderer() noexcept {
        return renderer_;
    }
    [[nodiscard]] rhi::TextureHandle composite_target() const noexcept {
        return composite_target_;
    }
    [[nodiscard]] const EditorConfig& config() const noexcept {
        return config_;
    }
    [[nodiscard]] const EditorFrameMetrics& last_metrics() const noexcept {
        return last_metrics_;
    }
    [[nodiscard]] const ai_bridge::FrameReport& last_frame_report() const noexcept {
        return last_frame_report_;
    }
    [[nodiscard]] const std::vector<McpConsoleEntry>& mcp_console_log() const noexcept {
        return mcp_console_log_;
    }
    [[nodiscard]] u64 live_sync_count() const noexcept {
        return live_sync_count_;
    }
    [[nodiscard]] u64 last_physics_state_hash() const noexcept {
        return last_physics_state_hash_;
    }
    [[nodiscard]] const std::string& status_message() const noexcept {
        return status_message_;
    }
    void set_status_message(std::string msg);

    [[nodiscard]] bool is_playing() const noexcept {
        return playing_;
    }
    void set_playing(bool playing) noexcept {
        playing_ = playing;
    }

    [[nodiscard]] AovChannel active_aov() const noexcept {
        return active_aov_;
    }
    void set_active_aov(AovChannel aov) noexcept {
        active_aov_ = aov;
    }

    // Split view (editor_split_view.cpp). runtime().set_debug_view() chooses the left side; Off = no split.
    [[nodiscard]] f32 split_position() const noexcept {
        return split_position_;
    }
    void set_split_position(f32 position) noexcept {
        split_position_ = std::clamp(position, 0.0f, 1.0f);
    }
    /// Writes the left view and the final render of one frame as an offline comparison page and returns
    /// its path. An empty `output` = captures/split_compare/ under the working directory.
    [[nodiscard]] Result<std::filesystem::path> export_split_compare(const std::filesystem::path& output = {});

    [[nodiscard]] GizmoOperation gizmo_operation() const noexcept {
        return gizmo_op_;
    }
    void set_gizmo_operation(GizmoOperation op) noexcept {
        gizmo_op_ = op;
    }

    [[nodiscard]] GizmoSpace gizmo_space() const noexcept {
        return gizmo_space_;
    }
    void set_gizmo_space(GizmoSpace space) noexcept {
        gizmo_space_ = space;
    }

    [[nodiscard]] bool& dock_layout_initialized() noexcept {
        return dock_layout_initialized_;
    }
    [[nodiscard]] std::string& hierarchy_filter() noexcept {
        return hierarchy_filter_;
    }
    [[nodiscard]] std::string& mcp_input_buffer() noexcept {
        return mcp_input_buffer_;
    }
    void mark_gizmo_drawn() noexcept {
        frame_gizmo_drawn_ = true;
    }
    void clear_mcp_console() {
        mcp_console_log_.clear();
    }

    /// Input posted by another process (see platform::InjectedInput): queued as ONE ordered event
    /// stream and replayed by apply_injected_input (platform::InjectedReplayer rules).
    void set_injected_input(platform::InjectedInput input) {
        injected_replayer_.push(std::move(input));
    }

    /// Queues an action that may re-render the runtime (MCP calls, profiling) to run after
    /// the current ImGui frame is submitted, so texture handles already recorded into the
    /// ImDrawList (e.g. the viewport AOV) are not destroyed mid-frame.
    void defer_ui_action(std::function<void()> action) {
        deferred_ui_actions_.push_back(std::move(action));
    }

    // Engine update (editor_update_panel.cpp)
    void check_for_updates(bool manual);
    void poll_update_check();
    [[nodiscard]] bool update_check_running() const noexcept {
        return update_checker_.running();
    }
    [[nodiscard]] const UpdateStatus& update_status() const noexcept {
        return update_status_;
    }
    [[nodiscard]] bool update_banner_visible() const noexcept {
        return update_status_.state == UpdateState::Available && !update_dismissed_;
    }
    void dismiss_update() noexcept {
        update_dismissed_ = true;
    }
    [[nodiscard]] const std::optional<UpdateReport>& update_report() const noexcept {
        return update_report_;
    }
    void dismiss_update_report() {
        defer_ui_action([this] { update_report_.reset(); });
    }
    /// Compares the live world with the scene file on disk (also true while a simulation has moved things).
    [[nodiscard]] bool has_unsaved_scene_changes() const;
    void refresh_update_unsaved() {
        update_unsaved_ = has_unsaved_scene_changes();
    }
    [[nodiscard]] bool update_unsaved() const noexcept {
        return update_unsaved_;
    }
    /// Starts update_engine.ps1 and asks the main loop to exit; the editor keeps running on failure.
    [[nodiscard]] Result<void> start_engine_update(bool save_scene);
    [[nodiscard]] bool exit_requested() const noexcept {
        return exit_requested_;
    }

private:
    [[nodiscard]] Result<void> recreate_composite_target(u32 width, u32 height);
    void ensure_valid_selection();
    void handle_live_sync_event(std::string_view event_name, std::string_view payload_json);
    void append_console_entry(McpConsoleEntry entry);
    void sync_frame_report_from_stats(const runtime::RuntimeFrameStats& stats);

    EditorConfig config_{};
    runtime::EngineRuntime runtime_;
    ImGuiRhiRenderer renderer_;
    ImGuiContext* imgui_context_ = nullptr;
    bool sdl3_backend_initialized_ = false;
    bool initialized_ = false;
    bool dock_layout_initialized_ = false;

    rhi::TextureHandle composite_target_{};
    u32 composite_width_ = 0;
    u32 composite_height_ = 0;

    bool playing_ = false;
    AovChannel active_aov_ = AovChannel::Lit;
    f32 split_position_ = 0.5f; ///< divider, share of the viewport width
    GizmoOperation gizmo_op_ = GizmoOperation::Translate;
    GizmoSpace gizmo_space_ = GizmoSpace::World;

    std::string selected_entity_id_;
    std::string hierarchy_filter_;
    std::string mcp_input_buffer_;
    std::string status_message_ = "Ready";

    u64 frame_counter_ = 0;
    u64 live_sync_count_ = 0;
    u64 last_physics_state_hash_ = 0;
    bool frame_gizmo_drawn_ = false;
    EditorFrameMetrics last_metrics_{};
    ai_bridge::FrameReport last_frame_report_{};
    std::vector<McpConsoleEntry> mcp_console_log_;
    std::vector<std::function<void()>> deferred_ui_actions_;
    UpdateChecker update_checker_;
    UpdateStatus update_status_{};
    std::optional<UpdateReport> update_report_;
    bool update_check_manual_ = false;
    bool update_dismissed_ = false;
    bool update_unsaved_ = false;
    bool exit_requested_ = false;
    platform::InjectedReplayer injected_replayer_;
    std::vector<platform::InjectedEvent> injected_frame_events_;
    u32 injected_prev_buttons_ = 0;
    bool injected_prev_active_ = false;
    u32 injected_applied_mods_ = 0; ///< kInjectedMod* after the key events applied so far
    void apply_injected_input();
    void apply_injected_key(const platform::InjectedKey& key);
};

} // namespace yr::editor
