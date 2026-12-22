#pragma once

// Item 235 (Phase G1-b): Audio mix snapshot and rollback-safe snapshot controller
// driving yr::audio::AudioEngine for atomic screen stack transitions.

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <map>
#include <string>
#include <string_view>

namespace yr::flow {

struct AudioSnapshot {
    std::string name = "default";
    f32 master_scale = 1.0f; ///< multiplier applied on top of user master volume [0..1]
    f32 music_scale = 1.0f;  ///< [0..1]
    f32 sfx_scale = 1.0f;    ///< [0..1]
    f32 voice_scale = 1.0f;  ///< [0..1]
    f32 duck_factor = 1.0f;  ///< pause/modal ducking multiplier [0..1]
    f32 lowpass_hz = 20000.0f;
    bool muted = false;
    std::map<std::string, f32, std::less<>> ambience_params;

    [[nodiscard]] bool operator==(const AudioSnapshot&) const = default;
};

[[nodiscard]] AudioSnapshot make_gameplay_audio_snapshot();
[[nodiscard]] AudioSnapshot make_menu_audio_snapshot();
[[nodiscard]] AudioSnapshot make_pause_audio_snapshot();
[[nodiscard]] AudioSnapshot make_focus_lost_audio_snapshot();
[[nodiscard]] AudioSnapshot make_ending_audio_snapshot();

/// Applies and captures AudioSnapshot state on top of an optional yr::audio::AudioEngine.
/// Supports validation and fault-injection hooks so atomic transactions can be verified.
class AudioSnapshotController {
public:
    explicit AudioSnapshotController(audio::AudioEngine* engine = nullptr) : engine_(engine) {}

    void set_engine(audio::AudioEngine* engine) noexcept { engine_ = engine; }
    void set_user_volumes(f32 master, f32 music, f32 sfx, f32 voice);

    [[nodiscard]] const AudioSnapshot& current() const noexcept { return current_; }
    [[nodiscard]] f32 effective_master_volume() const noexcept;

    /// Validates and applies `snapshot`. Returns InvalidArgument on non-finite / out-of-range
    /// values without mutating `current_` or the audio engine.
    [[nodiscard]] Result<void> apply(const AudioSnapshot& snapshot);

    /// Test hook: when set, the next apply() fails cleanly without mutating state.
    void fail_next_apply_for_test(bool enable) noexcept { fail_next_ = enable; }

private:
    void push_to_engine();

    audio::AudioEngine* engine_ = nullptr;
    f32 user_master_ = 1.0f;
    f32 user_music_ = 0.8f;
    f32 user_sfx_ = 0.9f;
    f32 user_voice_ = 1.0f;
    AudioSnapshot current_ = make_menu_audio_snapshot();
    bool fail_next_ = false;
};

} // namespace yr::flow
