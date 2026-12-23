#pragma once

// Phase G2-a: Interactive 3D Transform + Bounds Gizmo controller and imGuIZMO.quat v4.0
// quaternion orientation / light-direction manipulator. Emits mergeable prefab::EditCommands.

#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/editor_overlay/debug_line_batcher.hpp"
#include "yunreal/prefab/command_stack.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace yr::editor_overlay {

enum class GizmoMode : u8 {
    Translate = 0,
    Rotate = 1,
    Scale = 2,
    Bounds = 3,
};

enum class GizmoSpace : u8 {
    World = 0,
    Local = 1,
};

struct GizmoCamera {
    Mat4 view{1.0f};
    Mat4 proj{1.0f};
    Mat4 view_proj{1.0f};
    Vec3 position{0.0f, 0.0f, 0.0f};
    u32 width = 1280;
    u32 height = 720;
    bool valid = false;
};

struct GizmoInputState {
    Vec2 mouse_pos{0.0f, 0.0f};
    bool left_down = false;
    bool left_pressed = false;
    bool left_released = false;
    bool ctrl_held = false;
    bool ui_captured_mouse = false;
    u64 timestamp_ms = 0;
};

/// Result of dragging the interactive transform or bounds gizmo on one frame.
struct GizmoInteractionResult {
    bool hovered = false;
    bool dragging = false;
    bool modified = false;
    std::string active_axis_label;
};

/// Manages 3D viewport Transform (Translate/Rotate/Scale) and Bounds (6-face AABB/Collider)
/// gizmos plus embedded imGuIZMO.quat v4.0 quaternion orientation widgets.
class GizmoController {
public:
    void set_mode(GizmoMode mode) noexcept { mode_ = mode; }
    [[nodiscard]] GizmoMode mode() const noexcept { return mode_; }

    void set_space(GizmoSpace space) noexcept { space_ = space; }
    [[nodiscard]] GizmoSpace space() const noexcept { return space_; }

    void set_snap_enabled(bool snap) noexcept { snap_enabled_ = snap; }
    [[nodiscard]] bool snap_enabled() const noexcept { return snap_enabled_; }
    void set_translate_snap(f32 meters) noexcept { translate_snap_ = meters; }
    [[nodiscard]] f32 translate_snap() const noexcept { return translate_snap_; }
    void set_rotate_snap_deg(f32 deg) noexcept { rotate_snap_deg_ = deg; }
    [[nodiscard]] f32 rotate_snap_deg() const noexcept { return rotate_snap_deg_; }
    void set_scale_snap(f32 step) noexcept { scale_snap_ = step; }
    [[nodiscard]] f32 scale_snap() const noexcept { return scale_snap_; }

    [[nodiscard]] bool is_dragging() const noexcept { return dragging_handle_ >= 0; }
    [[nodiscard]] i32 hovered_handle() const noexcept { return hovered_handle_; }

    /// Ray-picks the closest visible scene entity at screen pixel `(mx, my)`.
    [[nodiscard]] std::string pick_entity(const ecs::World& world,
                                          const GizmoCamera& camera,
                                          Vec2 screen_pos) const;

    /// Updates hover/drag state for the selected entity and emits 3D overlay lines into `batcher`.
    /// Commits changes through `commands` with a continuous `merge_key` per drag session.
    [[nodiscard]] GizmoInteractionResult update_and_emit(
        ecs::World& world,
        std::string_view selected_entity_id,
        const GizmoCamera& camera,
        const GizmoInputState& input,
        DebugLineBatcher& batcher,
        prefab::CommandStack* commands = nullptr);

    /// Draws the embedded BrutPitt/imGuIZMO.quat v4.0 3D quaternion trackball widget for the
    /// selected entity's rotation (and directional light vector if the entity has DirectionalLight).
    /// Returns true if the user dragged the quaternion gizmo this frame.
    bool draw_quat_gizmo_panel_widget(ecs::World& world,
                                      std::string_view selected_entity_id,
                                      u64 timestamp_ms,
                                      prefab::CommandStack* commands = nullptr);

    /// Computes a world-space entity bounding box (center + half extents) from Collider or Transform.
    [[nodiscard]] static std::pair<Vec3, Vec3> entity_bounds(flecs::entity e);

private:
    GizmoMode mode_ = GizmoMode::Translate;
    GizmoSpace space_ = GizmoSpace::World;
    bool snap_enabled_ = false;
    f32 translate_snap_ = 0.25f;
    f32 rotate_snap_deg_ = 15.0f;
    f32 scale_snap_ = 0.1f;

    i32 hovered_handle_ = -1;
    i32 dragging_handle_ = -1;
    u64 drag_session_id_ = 0;
    Vec2 drag_start_mouse_{0.0f, 0.0f};
    Vec3 drag_origin_world_{0.0f, 0.0f, 0.0f};
    Vec3 drag_axis_world_{1.0f, 0.0f, 0.0f};
    ecs::Transform drag_start_transform_{};
    std::optional<ecs::Collider> drag_start_collider_{};
    std::string drag_before_json_;
    std::string drag_entity_id_;
};

} // namespace yr::editor_overlay
