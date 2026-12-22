// Item 234: see player_play.hpp.
#include "player_play.hpp"

#include "player_hud.hpp"
#include "player_input.hpp"

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/runtime/engine_runtime.hpp"
#include "yunreal/script/luau_system.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <numbers>
#include <sstream>

namespace yr::player {

namespace play_detail { // Glaze needs external linkage
struct RayParams {
    std::array<f32, 3> from{};
    std::array<f32, 3> dir{};
    f32 max = 1.0f;
};
struct RayResult {
    bool hit = false;
    f32 distance = 0.0f;
};
struct Menu {
    bool menu = false;
    f32 cursor = 1.0f;
    glz::generic items; ///< array of ids ({} when empty)
};
} // namespace play_detail

namespace {

/// The only engine tools a gameplay script may call: no file paths, no scene edits.
constexpr std::array kTools{"character.drive",  "character.status", "forensics.scan",  "forensics.timeline",
                            "forensics.break",  "narrative.act",    "narrative.status", "camera.director",
                            "camera.status"};
constexpr std::array<std::string_view, 15> kButtons{
    "a", "b", "x", "y", "back", "guide", "start", "leftstick", "rightstick",
    "leftshoulder", "rightshoulder", "dpup", "dpdown", "dpleft", "dpright"};
constexpr std::array<std::string_view, 6> kAxes{"leftx", "lefty", "rightx", "righty", "lefttrigger", "righttrigger"};

[[nodiscard]] Result<std::string> call_tool(runtime::EngineRuntime& runtime, std::string_view tool,
                                            std::string_view params) {
    if (tool == "physics.raycast") {
        play_detail::RayParams p;
        if (glz::read_json(p, params)) return make_error(ErrorCode::ParseError, "physics.raycast parameters");
        play_detail::RayResult out;
        const auto* physics = runtime.physics_world();
        const Vec3 dir(p.dir[0], p.dir[1], p.dir[2]);
        if (physics != nullptr && glm::dot(dir, dir) > 1.0e-6f) {
            if (const auto hit = physics->raycast(Vec3(p.from[0], p.from[1], p.from[2]), glm::normalize(dir), p.max)) {
                out = {true, hit->distance};
            }
        }
        std::string json;
        (void)glz::write_json(out, json);
        return json;
    }
    if (std::ranges::find(kTools, tool) == kTools.end()) {
        return make_error(ErrorCode::InvalidArgument, "tool not available to gameplay scripts: " + std::string(tool));
    }
    auto result = runtime.mcp_registry().invoke(tool, params);
    if (!result) log_warn(std::string(tool) + ": " + result.error().message); // scripts often ignore it
    return result;
}

[[nodiscard]] f32 number(const std::vector<std::string>& c, usize i, f32 fallback = 0.0f) {
    return i < c.size() ? std::strtof(c[i].c_str(), nullptr) : fallback;
}

template <usize N> [[nodiscard]] int index_of(const std::array<std::string_view, N>& names, const std::string& name) {
    const auto it = std::ranges::find(names, name);
    return it == names.end() ? -1 : static_cast<int>(it - names.begin());
}

} // namespace

PlaySession::PlaySession(runtime::EngineRuntime& runtime) : runtime_(runtime) {}
PlaySession::~PlaySession() = default;

Result<std::unique_ptr<PlaySession>> PlaySession::create(const PlayerOptions& opts,
                                                         PlayerHostServices& host,
                                                         runtime::EngineRuntime& runtime) {
    std::unique_ptr<PlaySession> out(new PlaySession(runtime));
    auto system = script::LuauSystem::create(
        {}, {.input = &host.input, .call = [&runtime](std::string_view tool, std::string_view params) {
                 return call_tool(runtime, tool, params);
             }});
    if (!system) return std::unexpected(system.error());
    out->script_ = std::move(*system);
    if (!opts.input_bindings.empty()) {
        std::ifstream in(opts.input_bindings, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        if (!in) return make_error(ErrorCode::IoError, "cannot read " + opts.input_bindings);
        if (auto r = host.input.load_overrides_json(text.str()); !r) return std::unexpected(r.error());
    }
    if (auto r = out->script_->load_file(opts.play_script); !r) return std::unexpected(r.error());
    if (!opts.virtual_pad.empty()) {
        std::ifstream in(opts.virtual_pad);
        if (!in) return make_error(ErrorCode::IoError, "cannot read " + opts.virtual_pad);
        for (std::string line; std::getline(in, line);) {
            std::istringstream words(line);
            std::vector<std::string> command;
            for (std::string w; words >> w && !w.starts_with('#');) command.push_back(w);
            if (!command.empty()) out->commands_.push_back(std::move(command));
        }
        auto pad = platform::VirtualGamepad::create();
        if (!pad) return std::unexpected(pad.error());
        out->pad_ = std::move(*pad);
        log_info("Virtual gamepad attached (no physical pad needed): " + opts.virtual_pad);
    }
    return out;
}

void PlaySession::step(f32 dt) {
    reload_s_ += dt;
    if (reload_s_ >= 0.5f) { // hot swap on save; state survives
        reload_s_ = 0.0f;
        if (auto r = script_->reload_if_changed(); !r) log_warn(r.error().message);
        else if (*r) log_info("Gameplay script reloaded");
    }
    if (pad_) drive(dt);
    if (auto r = script_->update(runtime_.world(), dt); !r) {
        log_warn(r.error().message);
    }
}

std::vector<script::ScriptHudCommand> PlaySession::take_hud_commands() { return script_->take_hud_commands(); }

// QA driver. Commands: wait <s> | tap <button> [s] | press|release <button> | axis <name> <v> |
// goto <x> <z> [timeout_s] | choose <node id> | shot <path.png> | log <text...> | quit
void PlaySession::drive(f32 dt) {
    if (release_button_ >= 0 && (release_s_ -= dt) <= 0.0f) {
        pad_->set_button(static_cast<platform::GamepadButton>(release_button_), false);
        release_button_ = -1;
    }
    if (wait_s_ > 0.0f) {
        wait_s_ -= dt;
        return;
    }
    if (release_button_ >= 0 || !shot_.empty()) return;
    if (next_ >= commands_.size()) return;
    const auto& c = commands_[next_];
    const std::string& op = c[0];
    if (op == "goto") {
        // Camera-relative stick, the reference yaw latched while the stick is held (same rule as play.luau).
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
        goto_s_ += dt;
        if (dist < 0.3f || goto_s_ > number(c, 3, 12.0f)) {
            if (dist >= 0.3f) log_warn("virtual-pad goto gave up at " + std::to_string(p[0]) + " " + std::to_string(p[2]));
            pad_->set_axis(platform::GamepadAxis::LeftX, 0.0f);
            pad_->set_axis(platform::GamepadAxis::LeftY, 0.0f);
            walking_ = false;
            goto_s_ = 0.0f;
            wait_s_ = 0.6f;
            log_info("virtual-pad released at " + std::to_string(p[0]) + " " + std::to_string(p[2]));
            ++next_;
            return;
        }
        if (!walking_) {
            walking_ = true;
            walk_yaw_deg_ = camera.get<ecs::Transform>().rotation_euler_deg[1];
        }
        const f32 y = walk_yaw_deg_ * std::numbers::pi_v<f32> / 180.0f;
        const f32 nx = dx / dist;
        const f32 nz = dz / dist;
        pad_->set_axis(platform::GamepadAxis::LeftX, nx * std::cos(y) - nz * std::sin(y));
        pad_->set_axis(platform::GamepadAxis::LeftY, nx * std::sin(y) + nz * std::cos(y));
        return;
    }
    if (op == "choose" && c.size() > 1) { // open the menu, move to the id, confirm
        play_detail::Menu m;
        const auto state = script_->state_json();
        if (!state || glz::read<glz::opts{.error_on_unknown_keys = false}>(m, *state)) {
            ++next_;
            return;
        }
        std::vector<std::string> items;
        if (const auto* a = m.items.get_if<glz::generic::array_t>()) {
            for (const auto& v : *a) {
                if (const auto* s = v.get_if<std::string>()) items.push_back(*s);
            }
        }
        const auto tap = [&](platform::GamepadButton b) {
            pad_->set_button(b, true);
            release_button_ = static_cast<int>(b);
            release_s_ = 0.12f;
            wait_s_ = 0.3f;
        };
        goto_s_ += 1.0f; // attempts
        const auto it = std::ranges::find(items, c[1]);
        if (!m.menu && goto_s_ <= 2.0f) {
            tap(platform::GamepadButton::South);
        } else if (m.menu && it != items.end() && static_cast<int>(it - items.begin()) != static_cast<int>(m.cursor) - 1) {
            tap(platform::GamepadButton::DpadDown);
        } else {
            if (m.menu && it != items.end()) {
                tap(platform::GamepadButton::South);
            } else {
                log_warn("virtual-pad: choice not offered: " + c[1]);
                if (m.menu) tap(platform::GamepadButton::East);
            }
            goto_s_ = 0.0f;
            ++next_;
        }
        return;
    }
    ++next_;
    if (op == "wait") {
        wait_s_ = number(c, 1);
    } else if ((op == "tap" || op == "press" || op == "release") && c.size() > 1 && index_of(kButtons, c[1]) >= 0) {
        const int b = index_of(kButtons, c[1]);
        pad_->set_button(static_cast<platform::GamepadButton>(b), op != "release");
        if (op == "tap") {
            release_button_ = b;
            release_s_ = number(c, 2, 0.12f);
            wait_s_ = 0.25f;
        }
    } else if (op == "axis" && c.size() > 2 && index_of(kAxes, c[1]) >= 0) {
        pad_->set_axis(static_cast<platform::GamepadAxis>(index_of(kAxes, c[1])), number(c, 2));
    } else if (op == "shot" && c.size() > 1) {
        shot_ = c[1];
    } else if (op == "log") {
        std::string text = "virtual-pad:";
        for (usize i = 1; i < c.size(); ++i) text += " " + c[i];
        const auto state = script_->state_json();
        if (const flecs::entity me = runtime_.world().raw().lookup("SN4"); me.is_valid()) {
            const auto& p = me.get<ecs::Transform>().position;
            text += " SN4=" + std::to_string(p[0]) + "," + std::to_string(p[2]);
        }
        log_info(text + " state=" + (state ? *state : state.error().message));
    } else if (op == "quit") {
        quit_ = true;
    } else {
        log_warn("virtual-pad: unknown command " + op);
    }
}

void PlaySession::capture_pending(PlayerHudOverlay& hud, u32 live_height) {
    if (shot_.empty()) return;
    const std::filesystem::path path = std::filesystem::path(std::u8string(shot_.begin(), shot_.end()));
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    auto overlay = [&](rhi::IRhiDevice& device, rhi::TextureHandle target, u32 w, u32 h) {
        hud.set_camera(runtime_.camera_view());
        return hud.render(device, target, rhi::Format::RGBA8_UNORM, w, h,
                          static_cast<f32>(h) / static_cast<f32>(live_height));
    };
    if (auto r = runtime_.capture_screenshot(1920, 1080, path, overlay); !r) {
        log_warn("virtual-pad shot failed: " + r.error().message);
    } else {
        log_info("virtual-pad shot: " + shot_);
    }
    shot_.clear();
}

} // namespace yr::player
