#pragma once

// Item 234: SDL virtual gamepad, to drive the real SDL event -> InputActionSystem path without a
// physical pad (QA). Create it after the window; its events arrive through IWindow::poll_events.

#include "yunreal/core/result.hpp"
#include "yunreal/platform/window.hpp"

#include <memory>

namespace yr::platform {

class VirtualGamepad {
public:
    [[nodiscard]] static Result<std::unique_ptr<VirtualGamepad>> create();
    ~VirtualGamepad();
    VirtualGamepad(const VirtualGamepad&) = delete;
    VirtualGamepad& operator=(const VirtualGamepad&) = delete;

    void set_button(GamepadButton button, bool down);
    /// Sticks [-1, 1] (+y = down), triggers [0, 1].
    void set_axis(GamepadAxis axis, f32 value);

private:
    VirtualGamepad(void* joystick, u32 id) : joystick_(joystick), id_(id) {}
    void* joystick_ = nullptr;
    u32 id_ = 0;
};

} // namespace yr::platform
