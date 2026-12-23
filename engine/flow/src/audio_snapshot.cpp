#include "yunreal/flow/audio_snapshot.hpp"

#include "yunreal/audio/mixer.hpp"

#include <algorithm>
#include <cmath>

namespace yr::flow {

namespace {

[[nodiscard]] bool is_unit(f32 v) noexcept {
    return std::isfinite(v) && v >= 0.0f && v <= 1.0f;
}

} // namespace

AudioSnapshot make_gameplay_audio_snapshot() {
    return AudioSnapshot{
        .name = "gameplay",
        .master_scale = 1.0f,
        .music_scale = 1.0f,
        .sfx_scale = 1.0f,
        .voice_scale = 1.0f,
        .duck_factor = 1.0f,
        .lowpass_hz = 20000.0f,
        .muted = false,
        .ambience_params = {{"flow_duck", 0.0f}},
    };
}

AudioSnapshot make_menu_audio_snapshot() {
    return AudioSnapshot{
        .name = "menu",
        .master_scale = 0.90f,
        .music_scale = 0.85f,
        .sfx_scale = 0.70f,
        .voice_scale = 0.80f,
        .duck_factor = 0.90f,
        .lowpass_hz = 16000.0f,
        .muted = false,
        .ambience_params = {{"flow_duck", 0.15f}},
    };
}

AudioSnapshot make_pause_audio_snapshot() {
    return AudioSnapshot{
        .name = "pause",
        .master_scale = 0.65f,
        .music_scale = 0.50f,
        .sfx_scale = 0.25f,
        .voice_scale = 0.50f,
        .duck_factor = 0.45f,
        .lowpass_hz = 1800.0f,
        .muted = false,
        .ambience_params = {{"flow_duck", 0.75f}},
    };
}

AudioSnapshot make_focus_lost_audio_snapshot() {
    return AudioSnapshot{
        .name = "focus_lost",
        .master_scale = 0.0f,
        .music_scale = 0.0f,
        .sfx_scale = 0.0f,
        .voice_scale = 0.0f,
        .duck_factor = 0.0f,
        .lowpass_hz = 600.0f,
        .muted = true,
        .ambience_params = {{"flow_duck", 1.0f}},
    };
}

AudioSnapshot make_ending_audio_snapshot() {
    return AudioSnapshot{
        .name = "ending",
        .master_scale = 0.95f,
        .music_scale = 1.0f,
        .sfx_scale = 0.35f,
        .voice_scale = 1.0f,
        .duck_factor = 0.85f,
        .lowpass_hz = 18000.0f,
        .muted = false,
        .ambience_params = {{"flow_duck", 0.25f}},
    };
}

void AudioSnapshotController::set_user_volumes(f32 master, f32 music, f32 sfx, f32 voice) {
    if (std::isfinite(master)) user_master_ = std::clamp(master, 0.0f, 1.0f);
    if (std::isfinite(music)) user_music_ = std::clamp(music, 0.0f, 1.0f);
    if (std::isfinite(sfx)) user_sfx_ = std::clamp(sfx, 0.0f, 1.0f);
    if (std::isfinite(voice)) user_voice_ = std::clamp(voice, 0.0f, 1.0f);
    push_to_engine();
}

f32 AudioSnapshotController::effective_master_volume() const noexcept {
    if (current_.muted) return 0.0f;
    return std::clamp(user_master_ * current_.master_scale * current_.duck_factor, 0.0f, 1.0f);
}

Result<void> AudioSnapshotController::apply(const AudioSnapshot& snapshot) {
    if (fail_next_) {
        fail_next_ = false;
        return make_error(ErrorCode::Unknown, "Injected AudioSnapshotController apply failure.");
    }
    if (!is_unit(snapshot.master_scale) || !is_unit(snapshot.music_scale) ||
        !is_unit(snapshot.sfx_scale) || !is_unit(snapshot.voice_scale) ||
        !is_unit(snapshot.duck_factor) || !std::isfinite(snapshot.lowpass_hz) ||
        snapshot.lowpass_hz < 20.0f) {
        return make_error(ErrorCode::InvalidArgument, "Invalid AudioSnapshot values.");
    }
    current_ = snapshot;
    push_to_engine();
    return {};
}

void AudioSnapshotController::push_to_engine() {
    if (!engine_) return;
    if (audio::Mixer* mixer = engine_->mixer()) {
        // Bus mixer on: the user's sliders go to their buses and the screen picks a mix snapshot
        // (interpolated, with a real low-pass) instead of scaling the master.
        engine_->set_master_volume(current_.muted ? 0.0f : user_master_);
        mixer->set_bus_volume(audio::Bus::Bgm, user_music_);
        mixer->set_bus_volume(audio::Bus::Sfx, user_sfx_);
        mixer->set_bus_volume(audio::Bus::Ambient, user_sfx_);
        mixer->set_bus_volume(audio::Bus::Voice, user_voice_);
        (void)mixer->set_snapshot(current_.name == "pause" ? "pause" : "explore"); // absent from a custom mix: keep the current one
        for (const auto& [k, v] : current_.ambience_params) engine_->set_ambience_parameter(k, v);
        return;
    }
    engine_->set_master_volume(effective_master_volume());
    engine_->set_ambience_parameter("flow_lowpass_hz", current_.lowpass_hz);
    engine_->set_ambience_parameter("flow_music_gain", user_music_ * current_.music_scale);
    engine_->set_ambience_parameter("flow_sfx_gain", user_sfx_ * current_.sfx_scale);
    engine_->set_ambience_parameter("flow_voice_gain", user_voice_ * current_.voice_scale);
    for (const auto& [k, v] : current_.ambience_params) {
        if (std::isfinite(v)) engine_->set_ambience_parameter(k, v);
    }
}

} // namespace yr::flow
