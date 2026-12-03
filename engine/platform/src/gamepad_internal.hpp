#pragma once

#include "yunreal/platform/window.hpp"

#include <SDL3/SDL.h>
#include <unordered_map>
#include <vector>

namespace yr::platform::detail {

/// Owns the SDL gamepad subsystem and the opened pads of one window (hot-plug + rumble).
class SdlGamepads {
public:
    SdlGamepads();
    ~SdlGamepads();
    SdlGamepads(const SdlGamepads&) = delete;
    SdlGamepads& operator=(const SdlGamepads&) = delete;

    /// Translates a gamepad SDL event; returns false for anything else.
    bool translate(const SDL_Event& ev, std::vector<Event>& out);
    /// Rumbles the most recently used pad (no-op without one).
    void rumble(f32 low_freq, f32 high_freq, u32 duration_ms);

private:
    bool initialized_ = false;
    std::unordered_map<SDL_JoystickID, SDL_Gamepad*> pads_;
    SDL_JoystickID last_used_ = 0;
};

} // namespace yr::platform::detail
