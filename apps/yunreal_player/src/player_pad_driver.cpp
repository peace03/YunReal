// Phase G1.5: see player_pad_driver.hpp.
#include "player_pad_driver.hpp"

#include "player_hud.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <sstream>

namespace yr::player {

namespace pad_detail { // Glaze needs external linkage
struct ScriptState {
    bool menu = false;
    bool free_look = false;
    f32 cursor = 1.0f;
    glz::generic items; ///< array of ids ({} when empty)
};
} // namespace pad_detail

namespace {

constexpr std::array<std::string_view, 15> kButtons{
    "a", "b", "x", "y", "back", "guide", "start", "leftstick", "rightstick",
    "leftshoulder", "rightshoulder", "dpup", "dpdown", "dpleft", "dpright"};
constexpr std::array<std::string_view, 6> kAxes{"leftx", "lefty", "rightx", "righty", "lefttrigger", "righttrigger"};

[[nodiscard]] f32 number(const std::vector<std::string>& c, usize i, f32 fallback = 0.0f) {
    return i < c.size() ? std::strtof(c[i].c_str(), nullptr) : fallback;
}

template <usize N>
[[nodiscard]] int index_of(const std::array<std::string_view, N>& names, const std::string& name) {
    const auto it = std::ranges::find(names, name);
    return it == names.end() ? -1 : static_cast<int>(it - names.begin());
}

[[nodiscard]] std::optional<pad_detail::ScriptState> read_state(const PadDriver::Host& host) {
    if (!host.script_state) return std::nullopt;
    const auto json = host.script_state();
    pad_detail::ScriptState out;
    if (!json || glz::read<glz::opts{.error_on_unknown_keys = false}>(out, *json)) return std::nullopt;
    return out;
}

} // namespace

Result<std::unique_ptr<PadDriver>> PadDriver::create(const std::string& path, runtime::EngineRuntime& runtime,
                                                     platform::InputActionSystem& input, Host host) {
    std::unique_ptr<PadDriver> out(new PadDriver(runtime, input, std::move(host)));
    std::ifstream in(path);
    if (!in) return make_error(ErrorCode::IoError, "cannot read " + path);
    for (std::string line; std::getline(in, line);) {
        std::istringstream words(line);
        std::vector<std::string> command;
        for (std::string w; words >> w && !w.starts_with('#');) command.push_back(w);
        if (!command.empty()) out->commands_.push_back(std::move(command));
    }
    auto pad = platform::VirtualGamepad::create();
    if (!pad) return std::unexpected(pad.error());
    out->pad_ = std::move(*pad);
    log_info("Virtual gamepad attached (no physical pad needed): " + path);
    return out;
}

void PadDriver::tap(platform::GamepadButton button, f32 seconds, f32 pause) {
    pad_->set_button(button, true);
    release_button_ = static_cast<int>(button);
    release_s_ = seconds;
    wait_s_ = pause;
}

void PadDriver::send_key(const std::string& name, bool down) {
    platform::Event ev;
    ev.type = down ? platform::EventType::KeyDown : platform::EventType::KeyUp;
    ev.key_name = name;
    input_.handle_event(ev);
}

void PadDriver::tick(f32 dt) {
    if ((release_button_ >= 0 || !release_key_.empty()) && (release_s_ -= dt) <= 0.0f) {
        if (release_button_ >= 0) pad_->set_button(static_cast<platform::GamepadButton>(release_button_), false);
        if (!release_key_.empty()) send_key(release_key_, false);
        release_button_ = -1;
        release_key_.clear();
    }
    if (mouse_left_s_ > 0.0f) {
        const f32 t = std::min(dt, mouse_left_s_);
        mouse_left_s_ -= dt;
        input_.handle_event({.type = platform::EventType::MouseMove, .mouse_dx = mouse_dx_ * t, .mouse_dy = mouse_dy_ * t});
        return;
    }
    if (wait_s_ > 0.0f) {
        wait_s_ -= dt;
        return;
    }
    if (release_button_ >= 0 || !release_key_.empty() || !shot_.empty() || next_ >= commands_.size()) return;
    const std::vector<std::string>& c = commands_[next_];
    const std::string& op = c[0];
    if (op == "goto") return go_to(c, dt);
    if (op == "choose" && c.size() > 1) return choose(c[1]);
    if (op == "screen" && c.size() > 1) { // wait for a frontend screen
        elapsed_s_ += dt;
        const std::string now = host_.screen ? host_.screen() : std::string{};
        if (now != c[1] && elapsed_s_ < number(c, 2, 60.0f)) return;
        if (now != c[1]) log_warn("virtual-pad: screen '" + c[1] + "' did not come, still on '" + now + "'");
        else log_info("virtual-pad: screen " + now + " after " + std::to_string(elapsed_s_) + " s");
        elapsed_s_ = 0.0f;
        wait_s_ = 0.2f;
        ++next_;
        return;
    }
    ++next_;
    if (op == "wait") {
        wait_s_ = number(c, 1);
    } else if ((op == "tap" || op == "press" || op == "release") && c.size() > 1 && index_of(kButtons, c[1]) >= 0) {
        const auto b = static_cast<platform::GamepadButton>(index_of(kButtons, c[1]));
        if (op == "tap") tap(b, number(c, 2, 0.12f), 0.25f);
        else pad_->set_button(b, op == "press");
    } else if (op == "key" && c.size() > 1) {
        send_key(c[1], true);
        release_key_ = c[1];
        release_s_ = number(c, 2, 0.12f);
        wait_s_ = 0.25f;
    } else if (op == "mouse" && c.size() > 2) {
        mouse_left_s_ = std::max(number(c, 3, 0.5f), 0.02f);
        mouse_dx_ = number(c, 1) / mouse_left_s_;
        mouse_dy_ = number(c, 2) / mouse_left_s_;
    } else if (op == "click" && c.size() > 2) {
        if (host_.click) host_.click(number(c, 1), number(c, 2));
        wait_s_ = 0.25f;
    } else if (op == "focus" && c.size() > 1) {
        if (host_.focus) host_.focus(c[1] == "gained");
    } else if (op == "axis" && c.size() > 2 && index_of(kAxes, c[1]) >= 0) {
        pad_->set_axis(static_cast<platform::GamepadAxis>(index_of(kAxes, c[1])), number(c, 2));
    } else if (op == "shot" && c.size() > 1) {
        shot_ = c[1];
    } else if (op == "log") {
        std::string text = "virtual-pad:";
        for (usize i = 1; i < c.size(); ++i) text += " " + c[i];
        if (host_.screen) text += " screen=" + host_.screen();
        if (host_.audio) text += " audio=" + host_.audio();
        text += " contexts=";
        for (const std::string& name : input_.context_stack()) text += name + ",";
        for (const char* name : {"SN4", "Camera"}) {
            const flecs::entity e = runtime_.world().raw().lookup(name);
            if (!e.is_valid()) continue;
            const auto& t = e.get<ecs::Transform>();
            text += std::string(" ") + name + "=" + std::to_string(t.position[0]) + "," + std::to_string(t.position[2]) +
                    " rot=" + std::to_string(t.rotation_euler_deg[0]) + "," + std::to_string(t.rotation_euler_deg[1]);
        }
        const auto state = host_.script_state ? host_.script_state() : Result<std::string>(std::string("-"));
        log_info(text + " state=" + (state ? *state : state.error().message));
    } else if (op == "quit") {
        quit_ = true;
    } else {
        log_warn("virtual-pad: unknown command " + op);
    }
}

/// Camera-relative stick, by the rule of play.luau: the yaw is latched while the stick is held,
/// or live once the player has turned the camera.
void PadDriver::go_to(const std::vector<std::string>& c, f32 dt) {
    const flecs::world& w = runtime_.world().raw();
    const flecs::entity me = w.lookup("SN4");
    const flecs::entity camera = w.lookup("Camera");
    if (!me.is_valid() || !camera.is_valid()) {
        ++next_;
        return;
    }
    const auto& p = me.get<ecs::Transform>().position;
    const f32 dx = number(c, 1) - p[0];
    const f32 dz = number(c, 2) - p[2];
    const f32 dist = std::sqrt(dx * dx + dz * dz);
    elapsed_s_ += dt;
    const std::string at = std::to_string(p[0]) + " " + std::to_string(p[2]);
    if (dist < 0.3f || elapsed_s_ > number(c, 3, 12.0f)) {
        if (dist >= 0.3f) log_warn("virtual-pad goto gave up at " + at);
        pad_->set_axis(platform::GamepadAxis::LeftX, 0.0f);
        pad_->set_axis(platform::GamepadAxis::LeftY, 0.0f);
        walking_ = false;
        elapsed_s_ = 0.0f;
        wait_s_ = 0.6f;
        log_info("virtual-pad released at " + at);
        ++next_;
        return;
    }
    const auto state = read_state(host_);
    if (!walking_ || (state && state->free_look)) {
        walking_ = true;
        walk_yaw_deg_ = camera.get<ecs::Transform>().rotation_euler_deg[1];
    }
    const f32 y = walk_yaw_deg_ * std::numbers::pi_v<f32> / 180.0f;
    const f32 nx = dx / dist;
    const f32 nz = dz / dist;
    pad_->set_axis(platform::GamepadAxis::LeftX, nx * std::cos(y) - nz * std::sin(y));
    pad_->set_axis(platform::GamepadAxis::LeftY, nx * std::sin(y) + nz * std::cos(y));
}

/// Opens the script's menu, moves to the id, confirms.
void PadDriver::choose(const std::string& id) {
    const auto state = read_state(host_);
    if (!state) {
        ++next_;
        return;
    }
    std::vector<std::string> items;
    if (const auto* a = state->items.get_if<glz::generic::array_t>()) {
        for (const auto& v : *a) {
            if (const auto* s = v.get_if<std::string>()) items.push_back(*s);
        }
    }
    using Button = platform::GamepadButton;
    elapsed_s_ += 1.0f; // attempts
    const auto it = std::ranges::find(items, id);
    if (!state->menu && elapsed_s_ <= 2.0f) return tap(Button::South, 0.12f, 0.3f);
    if (state->menu && it != items.end()) {
        if (static_cast<int>(it - items.begin()) != static_cast<int>(state->cursor) - 1) {
            return tap(Button::DpadDown, 0.12f, 0.3f);
        }
        tap(Button::South, 0.12f, 0.3f);
    } else {
        log_warn("virtual-pad: choice not offered: " + id);
        if (state->menu) tap(Button::East, 0.12f, 0.3f);
    }
    elapsed_s_ = 0.0f;
    ++next_;
}

void PadDriver::capture_pending(PlayerHudOverlay& hud, u32 live_height) {
    if (shot_.empty()) return;
    const std::filesystem::path path = std::filesystem::path(std::u8string(shot_.begin(), shot_.end()));
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    auto overlay = [&](rhi::IRhiDevice& device, rhi::TextureHandle target, u32 w, u32 h) -> Result<void> {
        hud.set_camera(runtime_.camera_view());
        return runtime_.draw_ui_layer(target, true, [&]() -> Result<void> { // Phase I-4: as present_frame does
            if (auto r = hud.render(device, target, rhi::Format::RGBA8_UNORM, w, h,
                                    static_cast<f32>(h) / static_cast<f32>(live_height)); !r) {
                return r;
            }
            return host_.draw_ui ? host_.draw_ui(device, target, w, h) : Result<void>{};
        });
    };
    if (auto r = runtime_.capture_screenshot(1920, 1080, path, overlay); !r) {
        log_warn("virtual-pad shot failed: " + r.error().message);
    } else {
        log_info("virtual-pad shot: " + shot_);
    }
    shot_.clear();
}

} // namespace yr::player
