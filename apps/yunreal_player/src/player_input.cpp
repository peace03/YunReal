#include "player_input.hpp"

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/runtime/engine_runtime.hpp"
#include "yunreal/script/script_engine.hpp"

#include <glaze/glaze.hpp>

#include <cmath>
#include <cstdlib>

namespace yr::player {

namespace {

[[nodiscard]] std::optional<f64> setting_number(const PlayerHostServices& host, std::string_view key) {
    if (!host.store) {
        return std::nullopt;
    }
    const auto raw = host.store->get_setting(key);
    f64 v = 0.0;
    if (!raw || glz::read_json(v, *raw) || !std::isfinite(v)) {
        return std::nullopt;
    }
    return v;
}

[[nodiscard]] bool user_data_dir_overridden() {
    char* value = nullptr;
    std::size_t len = 0;
    const bool set = _dupenv_s(&value, &len, "YR_USER_DATA_DIR") == 0 && value != nullptr && *value != '\0';
    std::free(value);
    return set;
}

} // namespace

void open_user_store(const PlayerOptions& opts, bool headless, PlayerHostServices& host) {
    if (opts.project_name.empty() || (headless && !user_data_dir_overridden())) {
        return;
    }
    auto store = platform::UserStore::open(opts.project_name);
    if (!store) {
        yr::log_warn("User data disabled (saves/settings will not persist): " + describe(store.error()));
        return;
    }
    host.store = std::move(*store);
}

void apply_video_settings(const PlayerHostServices& host, PlayerOptions& opts) {
    auto size = [&](std::string_view key, bool from_cli, u32& out) {
        const auto v = setting_number(host, key);
        if (!from_cli && v && *v >= 16.0 && *v <= 16384.0 && *v == std::floor(*v)) {
            out = static_cast<u32>(*v);
        }
    };
    size("video.width", opts.width_from_cli, opts.width);
    size("video.height", opts.height_from_cli, opts.height);
}

void attach_host_services(PlayerHostServices& host, runtime::EngineRuntime& runtime, f32 fixed_dt) {
    host.input.settings.step_dt = fixed_dt;
    if (auto* scripts = runtime.script_engine()) {
        scripts->set_host_services(host.store ? &*host.store : nullptr, &host.input);
    }
    sync_host_settings(host, runtime);
}

Result<void> step_paused_frame(PlayerHostServices& host,
                               runtime::EngineRuntime& runtime,
                               f32 frame_dt,
                               f32 fixed_dt) {
    struct RestoreStepDt {
        platform::InputActionSystem& input;
        f32 fixed_dt;
        ~RestoreStepDt() { input.settings.step_dt = fixed_dt; }
    } restore{host.input, fixed_dt};
    host.input.settings.step_dt = frame_dt;
    return runtime.step_paused(frame_dt);
}

bool sync_host_settings(PlayerHostServices& host, runtime::EngineRuntime& runtime) {
    const platform::UserStore* store = host.store ? &*host.store : nullptr;
    std::string sig = settings_signature(store);
    if (sig == host.settings_signature) {
        return false;
    }
    host.settings_signature = std::move(sig);
    host.settings = read_player_settings(store);
    if (auto* audio = runtime.audio_engine(); audio != nullptr && store != nullptr && !host.frontend_owns_audio) {
        audio->set_master_volume(host.settings.master_volume);
    }
    runtime.set_motion_blur_allowed(host.settings.motion_blur);
    runtime.set_camera_comfort(host.settings.comfort);
    // Replaces the whole list, so an emptied or deleted setting releases every latch.
    host.input.set_toggle_actions(host.settings.toggle_actions);
    return true;
}

bool escape_quits(runtime::EngineRuntime& runtime, const PlayerHostServices& host) {
    const auto* scripts = runtime.script_engine();
    return scripts == nullptr || (scripts->quit_on_escape() && !host.input.is_rebinding());
}

void feed_injected_key(PlayerHostServices& host, const std::string& name, bool down) {
    platform::Event ev;
    ev.type = down ? platform::EventType::KeyDown : platform::EventType::KeyUp;
    ev.key_name = name;
    host.input.handle_event(ev);
}

} // namespace yr::player
