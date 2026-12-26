// Item 234: see player_play.hpp.
#include "player_play.hpp"

#include "player_input.hpp"

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/hot_reload/hot_reloader.hpp"
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/runtime/engine_runtime.hpp"
#include "yunreal/script/luau_system.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <array>
#include <fstream>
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
struct EndingParams {
    std::string id;
    std::map<std::string, std::string> params;
};
struct SubtitleParams {
    std::string key;
    f32 seconds = 4.0f;
};
struct ShownResult {
    bool shown = false;
};
} // namespace play_detail

namespace {

/// The only engine tools a gameplay script may call: no file paths, no scene edits.
constexpr std::array kTools{"character.drive",  "character.status", "forensics.scan",  "forensics.timeline",
                            "forensics.break",  "narrative.act",    "narrative.status", "camera.director",
                            "camera.status",    "camera.look",
                            "sequence.play",    "sequence.control", "sequence.status", // item 239
                            "trigger.status",   "trigger.teleport",
                            "surface_fx.set",   "screen_fx.set", // Phase I-4
                            "screen_fx.shockwave", "screen_fx.transition",
                            "render.set_style_preset", "render.get_style_preset", "camera.set_projection",
                            "camera.rig",       "camera.impulse",   "camera.optics"}; // Phase K

[[nodiscard]] Result<std::string> call_tool(runtime::EngineRuntime& runtime, std::string_view tool,
                                            std::string_view params, const PlaySession::Frontend& frontend) {
    if (tool == "game.ending" || tool == "game.subtitle") { // frontend screens
        play_detail::ShownResult out;
        const std::string buffer(params);
        if (tool == "game.ending") {
            play_detail::EndingParams p;
            if (glz::read_json(p, buffer)) return make_error(ErrorCode::ParseError, "game.ending parameters");
            if ((out.shown = static_cast<bool>(frontend.ending))) frontend.ending(std::move(p.id), std::move(p.params));
        } else {
            play_detail::SubtitleParams p;
            if (glz::read_json(p, buffer)) return make_error(ErrorCode::ParseError, "game.subtitle parameters");
            if ((out.shown = static_cast<bool>(frontend.subtitle))) frontend.subtitle(p.key, p.seconds);
        }
        std::string json;
        (void)glz::write_json(out, json);
        return json;
    }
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

} // namespace

PlaySession::PlaySession(runtime::EngineRuntime& runtime) : runtime_(runtime) {}
PlaySession::~PlaySession() {
    if (auto* reloader = runtime_.hot_reloader()) reloader->remove_group("luau");
}

Result<std::unique_ptr<PlaySession>> PlaySession::create(const PlayerOptions& opts,
                                                         PlayerHostServices& host,
                                                         runtime::EngineRuntime& runtime,
                                                         Frontend frontend,
                                                         std::string_view saved_state) {
    std::unique_ptr<PlaySession> out(new PlaySession(runtime));
    auto system = script::LuauSystem::create(
        {}, {.input = &host.input, .call = [&runtime, frontend = std::move(frontend)](std::string_view tool, std::string_view params) {
                 return call_tool(runtime, tool, params, frontend);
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
    if (!saved_state.empty()) {
        if (auto r = out->script_->restore_state(saved_state); !r) return std::unexpected(r.error());
    }
    if (auto r = out->script_->load_file(opts.play_script); !r) return std::unexpected(r.error());
    out->watch_script(path_from_utf8(opts.play_script));
    return out;
}

void PlaySession::watch_script(const std::filesystem::path& path) {
    auto* reloader = runtime_.hot_reloader();
    if (reloader == nullptr) return;
    reloader->set_group("luau", [this, path](std::span<const std::string>) -> Result<hot_reload::Commit> {
        std::ifstream in(path, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        if (!in) return make_error(ErrorCode::IoError, "cannot read the script");
        const std::string name = path.filename().string();
        if (auto r = script::LuauSystem::check_syntax(text.str(), name); !r) return std::unexpected(r.error());
        return hot_reload::Commit([this, source = text.str(), name] { return script_->load(source, name); });
    });
    reloader->set_node("luau:script", "luau", {{.file = path, .node = {}}});
}

void PlaySession::step(f32 dt) {
    if (runtime_.hot_reloader() == nullptr) reload_s_ += dt; // else --hot-reload swaps it
    if (reload_s_ >= 0.5f) { // hot swap on save; state survives
        reload_s_ = 0.0f;
        if (auto r = script_->reload_if_changed(); !r) log_warn(r.error().message);
        else if (*r) log_info("Gameplay script reloaded");
    }
    if (auto r = script_->update(runtime_.world(), dt); !r) {
        log_warn(r.error().message);
    }
}

std::vector<script::ScriptHudCommand> PlaySession::take_hud_commands(u32 fb_height) {
    auto commands = script_->take_hud_commands();
    const f32 scale = static_cast<f32>(fb_height) / 720.0f;
    for (script::ScriptHudCommand& c : commands) {
        c.x *= scale;
        c.y *= scale;
        c.size *= scale;
    }
    return commands;
}

Result<std::string> PlaySession::state_json() const { return script_->state_json(); }

} // namespace yr::player
