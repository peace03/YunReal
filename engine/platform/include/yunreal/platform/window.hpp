#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace yr::platform {

struct WindowDesc {
    std::string title = "YunReal Engine";
    u32 width = 1280;
    u32 height = 720;
    bool headless = false;
    bool resizable = true;
    bool hidpi = true;
    /// Accept input posted by another process (scripts/bg_input.ps1) without moving the real
    /// cursor or keyboard focus. Off by default; also enabled by env var YR_BG_INPUT=1.
    bool accept_injected_input = false;
};

/// Windows messages (WM_APP + n) understood when injected input is enabled.
///   kInjectedMouseMessage: wParam = button bits (1 left, 2 right), lParam = client x | y << 16
///   kInjectedKeyMessage:   wParam = virtual-key code, lParam = 1 key down / 0 key up
inline constexpr u32 kInjectedMouseMessage = 0x8000u + 0x11u;
inline constexpr u32 kInjectedKeyMessage = 0x8000u + 0x12u;
/// kInjectedWheelMessage: wParam = wheel delta as i16 in 1/120 notch units (WHEEL_DELTA, +120 =
///   one notch up/away from the user), lParam bit 0 = 1 horizontal wheel. The wheel happens at the
///   last injected mouse position and is queued in order with the mouse samples.
/// Modifiers travel as ordinary key messages (VK_SHIFT 0x10, VK_CONTROL 0x11, VK_MENU 0x12 and
/// the left/right variants 0xA0..0xA5). Ids 0x14 and above are reserved for text input.
inline constexpr u32 kInjectedWheelMessage = 0x8000u + 0x13u;

/// Mouse button bits in InjectedMouseSample::buttons / the mouse message wParam.
inline constexpr u32 kInjectedButtonLeft = 1u;
inline constexpr u32 kInjectedButtonRight = 2u;
inline constexpr u32 kInjectedButtonMiddle = 4u;
/// Modifier bits in InjectedInput::modifiers.
inline constexpr u32 kInjectedModShift = 1u;
inline constexpr u32 kInjectedModCtrl = 2u;
inline constexpr u32 kInjectedModAlt = 4u;
/// kInjectedTextMessage: wParam = ONE confirmed UTF-32 code point (no surrogates; the sender
/// splits UTF-16 pairs). Order is preserved; there is no IME composition state (see docs §6).
inline constexpr u32 kInjectedTextMessage = 0x8000u + 0x14u;

struct InjectedKey {
    i32 vk = 0; ///< Windows virtual-key code
    bool down = false;
};

struct InjectedMouseSample {
    f32 x = 0.0f;
    f32 y = 0.0f;
    u32 buttons = 0;
    f32 wheel_y = 0.0f; ///< vertical wheel notches at this sample (+ = up); 0 for a plain sample
    f32 wheel_x = 0.0f; ///< horizontal wheel notches
};

/// One injected event in arrival order. All kinds share ONE time-ordered stream
/// (InjectedInput::events) so "Ctrl down -> click -> Ctrl up" can never be reordered.
struct InjectedEvent {
    enum class Kind : u8 { Mouse, Key, Text };
    Kind kind = Kind::Mouse;
    InjectedMouseSample mouse{};
    InjectedKey key{};
    char32_t codepoint = 0;
};

/// Injected input collected since the last poll. The mouse stays "active" for ~1.5 s after the
/// last mouse message so a hover -> click sequence is seen as one continuous gesture.
/// Mouse samples are kept in order: a slow frame must not merge "press" and "release" into one.
struct InjectedInput {
    bool mouse_active = false;
    /// Everything since the last poll in ONE arrival-ordered stream (the source of truth). The
    /// per-kind vectors below are convenience views of the same events, filled by poll(); a
    /// hand-built InjectedInput may fill only those (InjectedReplayer then falls back to them).
    std::vector<InjectedEvent> events;
    std::vector<InjectedMouseSample> mouse_samples; ///< oldest first, since the last poll
    std::vector<InjectedKey> keys;                  ///< oldest first, since the last poll
    std::u32string text;                            ///< confirmed code points, in send order
    u32 modifiers = 0;                              ///< kInjectedMod* currently held
};

/// Window-message -> InjectedInput accumulator (the SDL hook feeds it; unit-testable without a
/// window). Order is preserved; wheel messages become mouse samples at the last position.
class InjectedInputBuffer {
public:
    /// Returns true when `message` is one of ours (and was consumed).
    bool push_message(u32 message, u64 wparam, i64 lparam, u64 now_ms);
    void poll(InjectedInput& out, u64 now_ms);

private:
    std::vector<InjectedEvent> events_;
    InjectedMouseSample last_{};
    u32 modifiers_ = 0;
    u64 mouse_ticks_ = 0;
    bool mouse_seen_ = false;
};

/// Replays an arrival-ordered InjectedEvent stream frame by frame (shared by editor and player).
/// Rule per frame: events are applied in order up to and including the first mouse event, so a
/// press and its release are never merged and keys/text keep their position relative to clicks
/// (a Ctrl down queued before a click is applied no later than the click; a Ctrl up queued
/// after it, no earlier). A queue without mouse events drains completely in one frame.
class InjectedReplayer {
public:
    /// Appends a poll's events (InjectedInput::events; the per-kind vectors if that is empty).
    void push(InjectedInput input);
    /// Pops this frame's events, in order, into `out` (cleared first).
    void step(std::vector<InjectedEvent>& out);
    /// True while the injected mouse owns the pointer: the platform says the gesture is active or
    /// mouse events are still queued. The real cursor must be ignored while true.
    [[nodiscard]] bool mouse_driven() const noexcept {
        return active_ || pending_mouse_ > 0 || stepped_mouse_;
    }
    /// Position/buttons of the last replayed mouse event (wheel always 0: delivered once in step()).
    [[nodiscard]] const InjectedMouseSample& mouse() const noexcept {
        return current_;
    }

private:
    std::deque<InjectedEvent> queue_;
    InjectedMouseSample current_{};
    std::size_t pending_mouse_ = 0;
    bool active_ = false;
    bool stepped_mouse_ = false; ///< this frame replayed a mouse event
};

/// Lower-case key name matching Event::key_name / script ctx.isKeyDown ("w", "left", "space",
/// "escape", "return"); empty for unmapped virtual keys.
[[nodiscard]] std::string injected_key_name(i32 vk);

enum class EventType {
    None = 0,
    Quit,
    Resize,
    KeyDown,
    KeyUp,
    MouseMove,
    MouseButtonDown,
    MouseButtonUp,
    MouseWheel, ///< real wheel: wheel_x / wheel_y in notches (+y = away from the user)
    GamepadButtonDown,   ///< gamepad_id, gamepad_button
    GamepadButtonUp,     ///< gamepad_id, gamepad_button
    GamepadAxis,         ///< gamepad_id, gamepad_axis, gamepad_value
    GamepadConnected,    ///< gamepad_id
    GamepadDisconnected, ///< gamepad_id (consumers must release that pad's held state)
    FocusLost,           ///< the window lost keyboard focus (alt-tab)
    FocusGained,         ///< the window got keyboard focus back
};

/// Gamepad button index (Event::gamepad_button), same order as SDL_GamepadButton.
enum class GamepadButton : u8 {
    South, East, West, North, Back, Guide, Start, LeftStick, RightStick,
    LeftShoulder, RightShoulder, DpadUp, DpadDown, DpadLeft, DpadRight, Count,
};
/// Gamepad axis index (Event::gamepad_axis), same order as SDL_GamepadAxis.
enum class GamepadAxis : u8 { LeftX, LeftY, RightX, RightY, LeftTrigger, RightTrigger, Count };

struct Event {
    EventType type = EventType::None;
    u32 width = 0;
    u32 height = 0;
    i32 key_code = 0;
    /// Lower-case key name for KeyDown/KeyUp ("w", "space", "left", "escape"); empty otherwise.
    std::string key_name;
    f32 mouse_x = 0.0f;
    f32 mouse_y = 0.0f;
    f32 wheel_x = 0.0f;
    f32 wheel_y = 0.0f;
    /// Relative motion for MouseMove (meaningful in relative mouse mode).
    f32 mouse_dx = 0.0f;
    f32 mouse_dy = 0.0f;
    u32 gamepad_id = 0;     ///< stable per-connection id (SDL joystick instance id)
    u8 gamepad_button = 0;  ///< GamepadButton
    u8 gamepad_axis = 0;    ///< GamepadAxis
    f32 gamepad_value = 0.0f; ///< sticks [-1, 1] (+y = down), triggers [0, 1]; no deadzone applied
};

/// Windowed, borderless desktop fullscreen, or exclusive fullscreen (closest display mode).
enum class WindowMode : u8 { Windowed, Borderless, Fullscreen };

/// Sleeps `ns` nanoseconds with sub-millisecond accuracy (SDL_DelayPrecise; spins the tail).
void precise_sleep(u64 ns);

/// Platform window abstraction (SDL3 backend in Phase 1; supports headless null window).
class IWindow {
public:
    virtual ~IWindow() = default;

    /// Drawable size in pixels; 0x0 while the window is minimized (nothing to render or present).
    [[nodiscard]] virtual UVec2 framebuffer_size() const noexcept = 0;
    [[nodiscard]] virtual bool is_headless() const noexcept = 0;
    [[nodiscard]] virtual bool should_close() const noexcept = 0;
    virtual void poll_events(std::vector<Event>& out_events) = 0;
    /// Input injected by another process (needs WindowDesc::accept_injected_input). Default: none.
    virtual void poll_injected_input(InjectedInput& out) { out = {}; }
    [[nodiscard]] virtual void* native_handle() const noexcept = 0;

    /// Relative (locked, hidden cursor) mouse mode. Default: unsupported no-op.
    virtual void set_relative_mouse_mode(bool enabled) { (void)enabled; }
    [[nodiscard]] virtual bool relative_mouse_mode() const noexcept { return false; }

    /// Switches windowed / borderless / exclusive fullscreen. Headless: no-op. The framebuffer
    /// size changes asynchronously; the swapchain follows through the normal resize path.
    virtual void set_window_mode(WindowMode mode) { (void)mode; }
    [[nodiscard]] virtual WindowMode window_mode() const noexcept { return WindowMode::Windowed; }
    /// Client size in window units, applied in windowed mode (remembered for the next return to
    /// windowed mode otherwise). Headless: no-op.
    virtual void set_size(u32 width, u32 height) {
        (void)width;
        (void)height;
    }

    /// Rumbles the most recently used gamepad (motor strengths in [0, 1]). Default: no-op.
    virtual void rumble(f32 low_freq, f32 high_freq, u32 duration_ms) {
        (void)low_freq;
        (void)high_freq;
        (void)duration_ms;
    }

    /// Returns Vulkan instance extensions required by this window (empty if headless).
    [[nodiscard]] virtual std::vector<std::string> required_vulkan_extensions() const = 0;

    /// Creates a VkSurfaceKHR (returned as u64) for a given VkInstance handle.
    [[nodiscard]] virtual Result<u64> create_vulkan_surface(void* vk_instance) const = 0;
};

/// Creates a platform window or headless surface handle.
[[nodiscard]] Result<std::unique_ptr<IWindow>> create_window(const WindowDesc& desc);

} // namespace yr::platform
