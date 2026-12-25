#pragma once

// Phase G2-a: Pluggable panel interface for the light in-game edit/debug overlay, including a
// built-in adapter panel that plugs directly into the F3-A SubsystemInspector (yr::inspector).

#include "yunreal/core/types.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/editor_overlay/debug_line_batcher.hpp"
#include "yunreal/editor_overlay/gizmo_controller.hpp"
#include "yunreal/inspector/subsystem_inspector.hpp"
#include "yunreal/prefab/command_stack.hpp"
#include "yunreal/prefab/prefab_registry.hpp"

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::editor_overlay {

/// Live context passed into every visible IOverlayPanel during an ImGui frame.
struct OverlayFrameContext {
    ecs::World* world = nullptr;
    prefab::PrefabRegistry* prefabs = nullptr;
    prefab::CommandStack* commands = nullptr;
    inspector::SubsystemInspector* subsystem_inspector = nullptr;
    /// Optional callback invoked when the Subsystem Inspector panel needs F3-A lazily enabled.
    std::function<inspector::SubsystemInspector*()> ensure_subsystem_inspector{};
    /// Phase H-b camera.splash ("water" | "dust", intensity 0-1); empty = the buttons stay disabled.
    std::function<void(std::string_view kind, f32 intensity)> camera_splash{};
    GizmoController* gizmo = nullptr;
    DebugDrawFlags* debug_flags = nullptr;
    const DebugLineRenderStats* last_line_stats = nullptr;
    std::string* selected_entity_id = nullptr;
    std::string* status_message = nullptr;
    u64 timestamp_ms = 0;
    u32 viewport_width = 1280;
    u32 viewport_height = 720;
};

/// Where a panel opens. The overlay places docked panels; a floating one places its own window.
struct PanelDock {
    enum class Column : u8 { Floating, Left, Center, Right };
    Column column = Column::Floating;
    f32 height = 0.0f; ///< preferred; the column shrinks its panels when they do not all fit
};

struct OverlayRect {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 w = 0.0f;
    f32 h = 0.0f;
    bool operator==(const OverlayRect&) const = default;
};

/// One rectangle per entry of `docks` (empty for floating panels). `top_inset` is the height of the
/// toggle bar, `bottom_inset` that of the message area. Rectangles never overlap.
[[nodiscard]] std::vector<OverlayRect> layout_panels(std::span<const PanelDock> docks, f32 width, f32 height,
                                                     f32 top_inset, f32 bottom_inset);

/// Extensible panel contract. External modules (e.g., F3-A inspector, future G2-b/G2-c cutscene
/// timelines or script profilers) implement IOverlayPanel and register with EditorOverlay.
class IOverlayPanel {
public:
    virtual ~IOverlayPanel() = default;

    [[nodiscard]] virtual std::string_view id() const noexcept = 0;
    [[nodiscard]] virtual std::string_view title() const noexcept = 0;
    [[nodiscard]] virtual std::string_view category() const noexcept = 0;
    [[nodiscard]] virtual bool visible() const noexcept = 0;
    /// Docked panels name their ImGui window exactly title().
    [[nodiscard]] virtual PanelDock dock() const noexcept { return {}; }
    virtual void set_visible(bool visible) noexcept = 0;
    virtual void draw(OverlayFrameContext& ctx) = 0;
};

/// Built-in pluggable panel factories (created only when EditorOverlay is enabled).
[[nodiscard]] std::unique_ptr<IOverlayPanel> create_prefab_outliner_panel();
[[nodiscard]] std::unique_ptr<IOverlayPanel> create_transform_gizmo_panel();
[[nodiscard]] std::unique_ptr<IOverlayPanel> create_debug_draw_panel();
[[nodiscard]] std::unique_ptr<IOverlayPanel> create_history_panel();
/// Plugs directly into F3-A yr::inspector::SubsystemInspector (8 subsystems, live edit + undo).
[[nodiscard]] std::unique_ptr<IOverlayPanel> create_subsystem_inspector_panel();
/// Phase H-b (closed by default): grass biome presets + sliders, lens droplets + splash events.
[[nodiscard]] std::unique_ptr<IOverlayPanel> create_grass_biome_panel();
[[nodiscard]] std::unique_ptr<IOverlayPanel> create_lens_droplets_panel();

} // namespace yr::editor_overlay
