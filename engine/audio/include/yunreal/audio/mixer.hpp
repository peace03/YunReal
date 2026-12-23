#pragma once

// Phase G3-b bus mixer. The game thread loads cues / music and posts commands; the render thread
// owns every playing voice. Nothing the render thread touches is allocated, locked or parsed there:
//  - commands travel through a lock-free SPSC ring of plain structs,
//  - voices, buses and delay lines are preallocated,
//  - recipes are immutable and replaced by an atomic pointer swap; a playing sound keeps the recipe
//    it started with, and the game thread frees it when the last one ended.
// All control calls belong to one thread (the game thread) except compile_cue(), which any loading
// thread may run, and push_occlusion(), which belongs to the acoustics thread.

#include "yunreal/audio/mixer_config.hpp"
#include "yunreal/audio/sound_cue.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace yr::audio {

inline constexpr u32 kMixBlock = 128; ///< frames per render block (2.67 ms at 48 kHz)

using CueInstanceId = u32; ///< 0 = none

struct CuePlayParams {
    Vec3 position{0.0f};
    f32 volume = 1.0f;
    f32 pitch = 1.0f;
    u64 seed = 0;          ///< 0 = next of the mixer's own sequence
    u32 delay_frames = 0;
    std::vector<std::pair<std::string, f32>> params;           ///< blend parameters at the start
    std::vector<std::pair<std::string, std::string>> switches; ///< e.g. {"material", "metal"}
};

struct MixerStats {
    u32 active_instances = 0;
    u32 active_voices = 0;    ///< rendered layers
    u32 virtual_voices = 0;   ///< inaudible loops that only advance
    u64 plays = 0;
    u64 stolen = 0;           ///< sounds faded out for a new one
    u64 rejected = 0;         ///< new sounds quieter / less important than everything playing
    u64 cooldown_drops = 0;
    u64 ring_drops = 0;       ///< commands lost to a full ring
    u32 retired = 0;          ///< replaced recipes still waiting for their last voice
    f32 limiter_gain_db = 0.0f; ///< deepest reduction since the last stats() call
    std::array<f32, kBusCount> duck_db{};
    std::array<f32, kBusCount> bus_db{}; ///< RMS after the strip, dBFS
    std::string music_segment;
    u32 music_bar = 0;
    std::string snapshot;
};

/// Direction in listener space (right, up, forward) and extra gain / filter of one sound.
struct CueSpatial {
    f32 gain = 1.0f;
    f32 lowpass_hz = 20000.0f;
    Vec3 apparent_position{0.0f};
    bool moved = false; ///< apparent_position replaces the sound's own
};

/// Optional external binaural renderer (Steam Audio); called on the render thread with kMixBlock frames.
class IBinauralRenderer {
public:
    virtual ~IBinauralRenderer() = default;
    /// `slot` < kMaxInstances. `direction` is unit length in listener space (right, up, forward).
    virtual void process(u32 slot, bool restart, const Vec3& direction, const f32* mono, f32* stereo) = 0;
};

/// Optional room reverb for everything on the spatial paths; called on the render thread.
class IReverbRenderer {
public:
    virtual ~IReverbRenderer() = default;
    /// kMixBlock mono frames in; adds kMixBlock stereo frames to `stereo`.
    virtual void process_reverb(const f32* mono, f32* stereo) = 0;
};

class Mixer {
public:
    static constexpr u32 kMaxInstances = 64;
    static constexpr u32 kMaxVoices = 192;
    static constexpr u32 kMaxCues = 256;

    [[nodiscard]] static Result<std::unique_ptr<Mixer>> create(const MixerDesc& desc, u32 sample_rate);
    ~Mixer();
    Mixer(const Mixer&) = delete;
    Mixer& operator=(const Mixer&) = delete;

    // ---- loading (game thread unless noted) ----
    void set_clip_resolver(std::function<std::filesystem::path(std::string_view)> resolver);
    /// Clips "<scheme>:..." are produced by `loader`. Built in: files, "tone:", "proc:".
    void set_loader(std::string scheme, CuePcmLoader loader);
    /// Validates, decodes and flattens. Any thread; nothing is visible to the renderer yet.
    [[nodiscard]] Result<std::shared_ptr<CompiledCue>> compile_cue(const CueDesc& desc);
    /// Makes the cue playable, or replaces the running version (hot reload).
    [[nodiscard]] Result<void> publish_cue(std::shared_ptr<CompiledCue> cue);
    [[nodiscard]] Result<void> load_cue(const CueDesc& desc);
    [[nodiscard]] Result<void> load_cue_json(std::string_view json);
    [[nodiscard]] bool has_cue(std::string_view name) const;
    [[nodiscard]] std::vector<std::string> cue_names() const;
    /// Bus trims, snapshots, ducking, groups and limiter; playing sounds go on.
    [[nodiscard]] Result<void> configure(const MixerDesc& desc);

    // ---- sounds ----
    [[nodiscard]] Result<CueInstanceId> play(std::string_view cue, const CuePlayParams& params = {});
    /// "cue:<name>[?volume=..&pitch=..&seed=..&<param>=<number>&<switch>=<word>]".
    [[nodiscard]] Result<CueInstanceId> play_clip(std::string_view clip, CuePlayParams params = {});
    void stop(CueInstanceId id); ///< micro fade
    void set_position(CueInstanceId id, const Vec3& position);
    void set_volume(CueInstanceId id, f32 volume);
    void set_param(CueInstanceId id, std::string_view name, f32 value);
    [[nodiscard]] bool playing(CueInstanceId id) const; ///< as of the last update()
    struct Probe {
        CueInstanceId id = 0;
        Vec3 position{0.0f};
    };
    /// Spatial sounds that are still playing (for occlusion queries).
    void probes(std::vector<Probe>& out) const;
    /// Result of an occlusion query (control thread).
    void set_occlusion(CueInstanceId id, const CueSpatial& spatial);
    /// The same from the acoustics thread.
    void push_occlusion(CueInstanceId id, const CueSpatial& spatial);

    // ---- mix ----
    void set_rtpc(std::string_view name, f32 value);                    ///< global parameter
    void set_state(std::string_view name, std::string_view value);      ///< global switch
    [[nodiscard]] Result<void> set_snapshot(std::string_view name, f32 fade_s = -1.0f);
    void set_bus_volume(Bus bus, f32 linear); ///< user setting, on top of trims and snapshots
    void set_listener(const Vec3& position, const Vec3& forward, const Vec3& up, bool binaural);
    /// Replaces the built-in Brown-Duda model (nullptr = back to it). Must outlive the mixer.
    void set_binaural_renderer(IBinauralRenderer* renderer);
    /// nullptr = none. Must outlive the mixer.
    void set_reverb_renderer(IReverbRenderer* renderer);

    // ---- music ----
    [[nodiscard]] Result<void> load_music(const MusicDesc& desc);
    [[nodiscard]] Result<void> play_music(std::string_view name, f32 fade_ms = 400.0f);
    /// Quantised jump by the transition table of the running track.
    [[nodiscard]] Result<void> music_goto(std::string_view segment);
    void stop_music(f32 fade_ms = 800.0f);

    /// Once per frame: frees replaced recipes and forgets finished sounds.
    void update();
    [[nodiscard]] MixerStats stats() const;
    [[nodiscard]] u32 sample_rate() const noexcept;

    // ---- render thread ----
    /// Mixes the cue voices of the next kMixBlock frames into the buses.
    void begin_block();
    /// Bus strip for `samples` (stereo): adds the bus' cue audio, applies gain / ducking / filter.
    /// Called once per bus and path (spatial goes to the reverb send, direct does not) every block.
    void process_bus(Bus bus, bool spatial, f32* samples);
    /// Master strip, soft clip and true-peak limiter on the finished stereo block.
    void finish_block(f32* samples);
    /// The three calls above without an AudioEngine (tests, offline renders). Stereo.
    void render(f32* out, u32 frames);

    struct Impl;

private:
    Mixer();
    std::unique_ptr<Impl> impl_;
};

/// Offline render of one cue for previews: plays it `count` times, `spacing_s` apart.
[[nodiscard]] Result<PcmSnapshot> render_cue(Mixer& mixer, std::string_view cue, const CuePlayParams& params,
                                             f32 seconds, u32 count = 1, f32 spacing_s = 0.5f);

} // namespace yr::audio
