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
};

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
    [[nodiscard]] virtual void* native_handle() const noexcept = 0;

    /// Returns Vulkan instance extensions required by this window (empty if headless).
    [[nodiscard]] virtual std::vector<std::string> required_vulkan_extensions() const = 0;

    /// Creates a VkSurfaceKHR (returned as u64) for a given VkInstance handle.
    [[nodiscard]] virtual Result<u64> create_vulkan_surface(void* vk_instance) const = 0;
};

/// Creates a platform window or headless surface handle.
[[nodiscard]] Result<std::unique_ptr<IWindow>> create_window(const WindowDesc& desc);

} // namespace yr::platform
