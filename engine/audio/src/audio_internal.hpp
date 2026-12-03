#pragma once

// Shared AudioEngine::Impl for audio_engine.cpp / audio_graph.cpp / audio_ambience.cpp.
// miniaudio.h is header-only here; MINIAUDIO_IMPLEMENTATION lives in audio_engine.cpp.

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/core/rng.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <miniaudio.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace yr::audio {

inline constexpr u64 kNoEnd = (std::numeric_limits<u64>::max)();

inline bool finite_v(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

struct Voice {
    ma_sound sound{};
    ma_waveform wave{};
    ma_lpf_node lpf{}; // occlusion filter, only when has_lpf
    bool has_lpf = false;
    bool is_tone = false;
    bool alive = false;
    u32 generation = 1;
    u64 end_frame = kNoEnd; // engine time at which a finite tone is finished

    // Environment state (update()).
    u64 entity_id = 0;
    bool spatial = true;
    f32 base_volume = 1.0f;
    f32 doppler_factor = 0.0f;
    Vec3 position{0.0f};
    Vec3 last_position{0.0f};
    bool has_last_position = false;
    f32 occlusion_min_hz = 800.0f;
    f32 occlusion_gain_db = -12.0f;
    f32 occlusion = 0.0f;
    f32 occlusion_target = 0.0f;
    f32 occlusion_timer = 0.0f;
    bool occlusion_sampled = false;
    f32 lpf_cutoff = 0.0f;
};

/// world bus: spatial voices -> splitter -> {endpoint (dry), lpf -> reverb (tail), delay (early)}.
struct EnvBus;
void destroy_env_bus(EnvBus* bus);
struct EnvBusDeleter {
    void operator()(EnvBus* bus) const { destroy_env_bus(bus); }
};

struct ZoneMix {
    f32 wet = 0.0f;
    f32 early_gain = 0.0f;
    f32 decay_s = 1.5f;
    f32 lowpass_hz = 8000.0f;
};

struct LayerState {
    VoiceHandle voice{};
    f32 gain = 0.0f;
    bool failed = false;
};

struct OneShotState {
    Rng rng;
    f64 next_time = 0.0;
};

struct AudioEngine::Impl {
    AudioEngineDesc desc;
    ma_engine engine{};
    bool initialized = false;
    f32 master_volume = 1.0f;
    f32 listener_volume = 1.0f; // AudioListener.master_volume (multiplied with master_volume)
    std::vector<std::unique_ptr<Voice>> voices; // stable addresses for ma_sound
    std::vector<u32> free_slots;
    std::unordered_map<u64, VoiceHandle> ecs_voices; // entity id -> voice
    ClipResolver clip_resolver;
    std::unordered_set<u64> pending_starts; // set_ecs_voice_playing(true) waiting for next sync

    // Environment.
    ListenerState listener;
    Vec3 listener_last_position{0.0f};
    bool listener_has_last = false;
    OcclusionQuery occlusion_query;
    std::unique_ptr<EnvBus, EnvBusDeleter> bus;
    ZoneMix zone_mix;
    bool zone_mix_valid = false;

    // Ambience.
    std::unordered_map<std::string, f32> parameters;
    std::unordered_map<u64, LayerState> layers;
    std::unordered_map<u64, OneShotState> oneshots;
    std::vector<VoiceHandle> oneshot_voices;
    std::unordered_map<std::string, std::unique_ptr<ma_sound>> prototypes; // nullptr = failed
    f64 ambience_time = 0.0;
    AudioStats stats;

    ~Impl() { shutdown(); }

    void shutdown();
    static void release(Voice& v);
    Voice* find(VoiceHandle h);
    bool finished(Voice& v);
    std::optional<u32> acquire_slot();
    void configure(Voice& v, const VoiceDesc& d);
    void apply_engine_volume();

    [[nodiscard]] std::filesystem::path resolve(std::string_view clip) const;
    [[nodiscard]] Result<VoiceHandle> play_tone(f32 frequency_hz, f32 duration_sec, const VoiceDesc& desc);
    /// `prototype` != nullptr: ma_sound_init_copy (decoded once, shared); else init from file.
    [[nodiscard]] Result<VoiceHandle> play_file(const std::filesystem::path& path,
                                                const VoiceDesc& desc,
                                                ma_uint32 flags,
                                                const ma_sound* prototype = nullptr);
    void stop(VoiceHandle h);

    // audio_graph.cpp
    void init_env_bus();
    /// Attaches a fresh voice to the world bus (spatial) with an optional occlusion LPF.
    void route_voice(Voice& v, const VoiceDesc& d);
    void update_motion(f32 dt);
    void update_occlusion(f32 dt);
    void update_reverb(ecs::World& world, f32 dt);

    // audio_ambience.cpp
    [[nodiscard]] f32 parameter_value(const std::string& name) const;
    [[nodiscard]] Result<void> update_ambience(ecs::World& world, f32 dt);
    void reset_ambience();
};

/// Equal-power gain of a layer for parameter value `p` (edges are sin/cos ramps of `fade_width`
/// centred on range_min / range_max, so adjacent layers sum to unit power).
[[nodiscard]] f32 ambient_gain(f32 p, f32 range_min, f32 range_max, f32 fade_width);

} // namespace yr::audio
