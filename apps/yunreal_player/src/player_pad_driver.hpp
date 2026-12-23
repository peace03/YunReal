#pragma once

// Item 234 / Phase G1.5: --virtual-pad <file> QA driver. Plays a command file on an SDL virtual
// gamepad (plus keyboard / mouse events through the same action system), across menus, loading and
// gameplay. One command per line:
//   wait <s> | tap <button> [s] | press|release <button> | axis <name> <v> | key <name> [s] |
//   mouse <dx> <dy> [s] | click <x> <y> | goto <x> <z> [timeout_s] | choose <node id> |
//   screen <flow screen> [timeout_s] | focus lost|gained | shot <path.png> | log <text...> | quit

#include "yunreal/core/result.hpp"
#include "yunreal/platform/input_actions.hpp"
#include "yunreal/platform/virtual_gamepad.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace yr::runtime {
class EngineRuntime;
}

namespace yr::player {

class PlayerHudOverlay;

class PadDriver {
public:
    /// What the driver asks the running player. Unset members: no script, no frontend.
    struct Host {
        std::function<Result<std::string>()> script_state; ///< gameplay script state JSON
        std::function<std::string()> screen;               ///< frontend screen on top ("title", ...)
        std::function<std::string()> audio;                ///< frontend audio snapshot
        std::function<void(bool focused)> focus;
        std::function<void(f32 x, f32 y)> click;           ///< 1280x720 frontend coordinates
        std::function<Result<void>(rhi::IRhiDevice&, rhi::TextureHandle, u32, u32)> draw_ui; ///< in captures
    };

    [[nodiscard]] static Result<std::unique_ptr<PadDriver>> create(const std::string& path,
                                                                   runtime::EngineRuntime& runtime,
                                                                   platform::InputActionSystem& input,
                                                                   Host host);

    /// Before every fixed step while playing; once per frame while the simulation is paused.
    void tick(f32 dt);
    /// Writes the queued `shot` (lit frame + HUD + frontend, 1920x1080).
    void capture_pending(PlayerHudOverlay& hud, u32 live_height);
    [[nodiscard]] bool quit_requested() const noexcept { return quit_; }

private:
    PadDriver(runtime::EngineRuntime& runtime, platform::InputActionSystem& input, Host host)
        : runtime_(runtime), input_(input), host_(std::move(host)) {}
    void go_to(const std::vector<std::string>& c, f32 dt);
    void choose(const std::string& id);
    void tap(platform::GamepadButton button, f32 seconds, f32 pause);
    void send_key(const std::string& name, bool down);

    runtime::EngineRuntime& runtime_;
    platform::InputActionSystem& input_;
    Host host_;
    std::unique_ptr<platform::VirtualGamepad> pad_;
    std::vector<std::vector<std::string>> commands_;
    usize next_ = 0;
    f32 wait_s_ = 0.0f;
    f32 elapsed_s_ = 0.0f; ///< time (goto, screen) or attempts (choose) of the current command
    f32 release_s_ = 0.0f;
    int release_button_ = -1;
    std::string release_key_;
    f32 mouse_left_s_ = 0.0f;
    f32 mouse_dx_ = 0.0f; ///< per second
    f32 mouse_dy_ = 0.0f;
    bool walking_ = false;
    f32 walk_yaw_deg_ = 0.0f;
    std::string shot_;
    bool quit_ = false;
};

} // namespace yr::player
