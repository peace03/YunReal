#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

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
};

/// Injected input collected since the last poll. The mouse stays "active" for ~1.5 s after the
/// last mouse message so a hover -> click sequence is seen as one continuous gesture.
/// Mouse samples are kept in order: a slow frame must not merge "press" and "release" into one.
struct InjectedInput {
    bool mouse_active = false;
    std::vector<InjectedMouseSample> mouse_samples; ///< oldest first, since the last poll
    std::vector<InjectedKey> keys;                  ///< oldest first, since the last poll
    std::u32string text;                            ///< confirmed code points, in send order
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
};

struct Event {
    EventType type = EventType::None;
    u32 width = 0;
    u32 height = 0;
    i32 key_code = 0;
    /// Lower-case key name for KeyDown/KeyUp ("w", "space", "left", "escape"); empty otherwise.
    std::string key_name;
    f32 mouse_x = 0.0f;
    f32 mouse_y = 0.0f;
};

/// Platform window abstraction (SDL3 backend in Phase 1; supports headless null window).
class IWindow {
public:
    virtual ~IWindow() = default;

    [[nodiscard]] virtual UVec2 framebuffer_size() const noexcept = 0;
    [[nodiscard]] virtual bool is_headless() const noexcept = 0;
    [[nodiscard]] virtual bool should_close() const noexcept = 0;
    virtual void poll_events(std::vector<Event>& out_events) = 0;
    /// Input injected by another process (needs WindowDesc::accept_injected_input). Default: none.
    virtual void poll_injected_input(InjectedInput& out) { out = {}; }
    [[nodiscard]] virtual void* native_handle() const noexcept = 0;

    /// Returns Vulkan instance extensions required by this window (empty if headless).
    [[nodiscard]] virtual std::vector<std::string> required_vulkan_extensions() const = 0;

    /// Creates a VkSurfaceKHR (returned as u64) for a given VkInstance handle.
    [[nodiscard]] virtual Result<u64> create_vulkan_surface(void* vk_instance) const = 0;
};

/// Creates a platform window or headless surface handle.
[[nodiscard]] Result<std::unique_ptr<IWindow>> create_window(const WindowDesc& desc);

} // namespace yr::platform
