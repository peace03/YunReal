#include "gamepad_internal.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/platform/input_actions.hpp"
#include "yunreal/platform/virtual_gamepad.hpp"

#include <algorithm>
#include <string>

namespace yr::platform::detail {

static_assert(static_cast<int>(GamepadButton::DpadRight) == SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
static_assert(static_cast<int>(GamepadButton::Start) == SDL_GAMEPAD_BUTTON_START);
static_assert(static_cast<int>(GamepadAxis::RightTrigger) == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);

SdlGamepads::SdlGamepads() {
    initialized_ = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    if (!initialized_) {
        log_warn(std::string("Gamepad subsystem unavailable: ") + SDL_GetError());
    }
}

SdlGamepads::~SdlGamepads() {
    for (auto& [id, pad] : pads_) {
        SDL_CloseGamepad(pad);
    }
    pads_.clear();
    if (initialized_) {
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    }
}

bool SdlGamepads::translate(const SDL_Event& ev, std::vector<Event>& out) {
    switch (ev.type) {
    case SDL_EVENT_GAMEPAD_ADDED: { // also sent for pads already connected at init
        const SDL_JoystickID id = ev.gdevice.which;
        if (!pads_.contains(id)) {
            if (SDL_Gamepad* pad = SDL_OpenGamepad(id)) {
                pads_.emplace(id, pad);
                out.push_back(Event{.type = EventType::GamepadConnected, .gamepad_id = id});
            } else {
                log_warn(std::string("SDL_OpenGamepad failed: ") + SDL_GetError());
            }
        }
        return true;
    }
    case SDL_EVENT_GAMEPAD_REMOVED: {
        const SDL_JoystickID id = ev.gdevice.which;
        if (auto it = pads_.find(id); it != pads_.end()) {
            SDL_CloseGamepad(it->second);
            pads_.erase(it);
            if (last_used_ == id) last_used_ = 0;
            out.push_back(Event{.type = EventType::GamepadDisconnected, .gamepad_id = id});
        }
        return true;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        // Paddles etc., or a late event from a pad we never opened / already closed.
        if (ev.gbutton.button >= static_cast<u8>(GamepadButton::Count) || !pads_.contains(ev.gbutton.which)) {
            return true;
        }
        last_used_ = ev.gbutton.which;
        out.push_back(Event{
            .type = ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ? EventType::GamepadButtonDown
                                                             : EventType::GamepadButtonUp,
            .gamepad_id = ev.gbutton.which,
            .gamepad_button = ev.gbutton.button,
        });
        return true;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (ev.gaxis.axis >= static_cast<u8>(GamepadAxis::Count) || !pads_.contains(ev.gaxis.which)) return true;
        last_used_ = ev.gaxis.which;
        out.push_back(Event{
            .type = EventType::GamepadAxis,
            .gamepad_id = ev.gaxis.which,
            .gamepad_axis = ev.gaxis.axis,
            .gamepad_value = normalize_gamepad_axis(ev.gaxis.value),
        });
        return true;
    default:
        return false;
    }
}

void SdlGamepads::rumble(f32 low_freq, f32 high_freq, u32 duration_ms) {
    SDL_JoystickID id = last_used_;
    if (id == 0 && !pads_.empty()) id = pads_.begin()->first;
    const auto it = pads_.find(id);
    if (it == pads_.end()) return;
    const auto motor = [](f32 v) { return static_cast<Uint16>(std::clamp(v, 0.0f, 1.0f) * 65535.0f); };
    (void)SDL_RumbleGamepad(it->second, motor(low_freq), motor(high_freq), duration_ms);
}

} // namespace yr::platform::detail

namespace yr::platform {

Result<std::unique_ptr<VirtualGamepad>> VirtualGamepad::create() {
    // A QA window is usually not focused; a physical pad keeps the SDL default.
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "YunReal virtual gamepad";
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    SDL_Joystick* joystick = id != 0 ? SDL_OpenJoystick(id) : nullptr;
    if (joystick == nullptr) {
        return make_error(ErrorCode::Unknown, std::string("Virtual gamepad: ") + SDL_GetError());
    }
    std::unique_ptr<VirtualGamepad> out(new VirtualGamepad(joystick, id));
    out->set_axis(GamepadAxis::LeftTrigger, 0.0f);
    out->set_axis(GamepadAxis::RightTrigger, 0.0f);
    return out;
}

VirtualGamepad::~VirtualGamepad() {
    SDL_CloseJoystick(static_cast<SDL_Joystick*>(joystick_));
    SDL_DetachVirtualJoystick(id_);
}

void VirtualGamepad::set_button(GamepadButton button, bool down) {
    (void)SDL_SetJoystickVirtualButton(static_cast<SDL_Joystick*>(joystick_), static_cast<int>(button), down);
}

void VirtualGamepad::set_axis(GamepadAxis axis, f32 value) {
    const bool trigger = axis == GamepadAxis::LeftTrigger || axis == GamepadAxis::RightTrigger;
    const f32 v = std::clamp(value, -1.0f, 1.0f);
    const auto raw = static_cast<Sint16>(trigger ? std::max(v, 0.0f) * 65535.0f - 32768.0f : v * 32767.0f);
    (void)SDL_SetJoystickVirtualAxis(static_cast<SDL_Joystick*>(joystick_), static_cast<int>(axis), raw);
}

} // namespace yr::platform
