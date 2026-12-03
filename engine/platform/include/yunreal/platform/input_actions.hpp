#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/platform/window.hpp"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace yr::platform {

/// Button: held / pressed-this-step. Axis: [-1, 1]. Delta: look movement consumed once per step.
enum class ActionKind : u8 { Button, Axis, Delta };
enum class InputDevice : u8 { KeyboardMouse, Gamepad };

/// Binding strings:
///   key:<name>              Event::key_name ("w", "space", "shift" = either shift, "ctrl", "alt")
///   mouse:left|right|middle buttons;  mouse:x | mouse:y  relative motion (Delta only)
///   pad:<button>            a b x y back guide start leftstick rightstick leftshoulder
///                           rightshoulder dpup dpdown dpleft dpright
///   pad:<axis>              leftx lefty rightx righty (deadzoned stick), lefttrigger righttrigger
///   pad:<stick axis>+|-     one half of a stick axis, e.g. pad:leftx+
/// A leading '-' negates the value for Axis/Delta actions ("-key:a" = -1 on a move_x axis).
struct ActionDef {
    std::string name;
    ActionKind kind = ActionKind::Button;
    std::vector<std::string> bindings;
};

struct InputSettings {
    f32 stick_inner_deadzone = 0.15f;
    f32 stick_outer_deadzone = 0.95f;
    f32 stick_curve = 1.5f;
    f32 trigger_deadzone = 0.05f;
    f32 button_press_threshold = 0.5f;   ///< analog source counts as held above this
    f32 button_release_threshold = 0.4f; ///< ...until it drops below this
    f32 mouse_sensitivity = 1.0f;        ///< Delta actions only
    f32 gamepad_sensitivity = 1.0f;      ///< Delta actions only
    bool invert_y = false;               ///< Delta actions only (mouse:y, pad:lefty/righty)
    f32 stick_look_speed = 600.0f;       ///< Delta units per second at full stick deflection
    f32 step_dt = 1.0f / 60.0f;          ///< fixed simulation step used for stick -> Delta
    /// Button actions that latch: each press flips action() on/off instead of holding it
    /// (input.toggle_actions accessibility setting). Change through set_toggle_actions().
    std::vector<std::string> toggle_actions;
};

/// Raw SDL axis value -> [-1, 1] (-32768 clamps to -1).
[[nodiscard]] f32 normalize_gamepad_axis(i16 raw) noexcept;
/// Circular deadzone (inner/outer) + exponent curve; output magnitude in [0, 1].
[[nodiscard]] Vec2 apply_stick_deadzone(Vec2 raw, const InputSettings& s) noexcept;
[[nodiscard]] f32 apply_trigger_deadzone(f32 raw, const InputSettings& s) noexcept;

struct RebindResult {
    std::string context;
    std::string action;
    std::string binding;                ///< empty when cancelled
    std::vector<std::string> conflicts; ///< other actions in the context already using it
    bool cancelled = false;
};

/// Raw platform events -> named actions. SDL-free; one active context at a time.
/// Per simulation step: read actions, then end_step() (edges and deltas are consumed there,
/// so a frame with no step accumulates and a frame with two steps sees them once).
class InputActionSystem {
public:
    InputSettings settings;

    /// Registers default bindings (idempotent; user overrides stay on top).
    void define(std::string_view context, std::vector<ActionDef> actions);
    /// Switches the active context. Buttons held at the switch must be released first.
    void set_context(std::string_view context);
    [[nodiscard]] const std::string& context() const noexcept { return context_; }

    void handle_event(const Event& ev);
    void end_step();

    [[nodiscard]] bool action(std::string_view name) const;
    [[nodiscard]] bool action_pressed(std::string_view name) const;
    [[nodiscard]] f32 action_axis(std::string_view name) const;
    [[nodiscard]] InputDevice last_device() const noexcept { return last_device_; }
    [[nodiscard]] std::vector<std::string> bindings_of(std::string_view name) const;

    /// Captures the next pressed key/button. `replace` names the binding to swap (its '-' sign
    /// is kept); empty replaces the bindings of the same device family. Escape cancels.
    void start_rebind(std::string_view context, std::string_view action, std::string_view replace = {});
    [[nodiscard]] bool is_rebinding() const noexcept { return rebind_.has_value(); }
    [[nodiscard]] std::optional<RebindResult> take_rebind_result();

    /// User overrides only: {"<context>":{"<action>":["key:e", ...]}}.
    [[nodiscard]] std::string overrides_json() const;
    [[nodiscard]] Result<void> load_overrides_json(std::string_view json);
    void reset_bindings() {
        overrides_.clear();
        latched_.clear();
    }

    /// Replaces InputSettings::toggle_actions; latches of actions no longer listed are released.
    void set_toggle_actions(std::vector<std::string> names);
    /// True while a toggle action is latched on.
    [[nodiscard]] bool latched(std::string_view name) const { return latched_.contains(name); }

private:
    struct Pad {
        f32 axes[static_cast<int>(GamepadAxis::Count)]{};
        std::set<std::string> held; ///< buttons + analog sources past the hysteresis threshold
    };
    struct PendingRebind {
        std::string context, action, replace;
    };
    using Bindings = std::map<std::string, std::vector<std::string>, std::less<>>;

    [[nodiscard]] const ActionDef* find(std::string_view name) const;
    [[nodiscard]] const std::vector<std::string>& effective(std::string_view context, const ActionDef& def) const;
    [[nodiscard]] bool held(std::string_view source) const;
    [[nodiscard]] f32 analog(std::string_view source) const;
    void source_down(const std::string& source);
    void source_up(const std::string& source);
    void update_pad_analog(Pad& pad);
    void apply_rebind(const std::string& source);
    [[nodiscard]] bool is_toggle(std::string_view name) const;
    /// Flips the latch of toggle Button actions in the active context that `source` just pressed
    /// (only when none of their other bindings was already held).
    void flip_toggles(const std::string& source);

    std::map<std::string, std::vector<ActionDef>, std::less<>> contexts_;
    std::map<std::string, Bindings, std::less<>> overrides_;
    std::string context_;
    std::set<std::string, std::less<>> keys_held_;
    std::map<u32, Pad> pads_;
    std::optional<u32> active_pad_;
    std::set<std::string, std::less<>> pressed_;    ///< went down since the last end_step
    std::set<std::string, std::less<>> suppressed_; ///< held at a context switch / rebind
    f32 mouse_dx_ = 0.0f;
    f32 mouse_dy_ = 0.0f;
    InputDevice last_device_ = InputDevice::KeyboardMouse;
    std::optional<PendingRebind> rebind_;
    std::optional<RebindResult> rebind_result_;
    std::set<std::string, std::less<>> latched_; ///< toggle actions currently on
};

} // namespace yr::platform
