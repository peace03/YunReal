#pragma once

// Internals of Mixer: what crosses the thread boundary (commands, immutable mix / music data) and
// everything the render thread owns. Preallocated; the render side never allocates.

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/audio/mixer.hpp"

#include "hrtf_kernel.hpp"
#include "mix_dsp.hpp"
#include "spsc_ring.hpp"

#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace yr::audio {

inline constexpr u32 kMaxGroups = 64;
inline constexpr u32 kMaxRtpc = 64;
inline constexpr u32 kSwitchSlots = 4;
inline constexpr u32 kMaxStates = 16;
inline constexpr u32 kMaxDucks = 8;
inline constexpr u32 kMaxStems = 8;
inline constexpr u32 kImpulseTrigger = 0xFF;
inline constexpr f32 kOpenHz = 20000.0f;

struct SwitchValue {
    u32 state = 0;
    u32 value = 0;
};

// ---- immutable data published by pointer swap ----------------------------------------------------

struct MixData {
    struct BusState {
        std::array<f32, kBusCount> gain_db{};
        std::array<f32, kBusCount> lowpass_hz{};
    };
    struct Duck {
        u32 trigger = 0; ///< bus index or kImpulseTrigger
        u32 targets = 0; ///< bit per bus
        f32 amount_db = -6.0f, threshold = 0.0056f;
        f32 attack = 1.0f, release = 1.0f; ///< per block
        u32 hold_blocks = 0;
    };
    struct Group {
        u32 max_voices = 6;
        u32 cooldown_frames = 1440;
    };
    BusState trims;
    std::vector<BusState> snapshots;
    std::vector<std::string> snapshot_names;
    std::vector<f32> snapshot_fade_s;
    std::vector<Duck> ducks;
    std::array<Group, kMaxGroups> groups{};
    LimiterDesc limiter;
    f32 rtpc_smoothing_ms = 20.0f;
    u32 micro_fade_frames = 144;
    u32 max_instances = 48;
};

struct MusicData {
    struct Stem {
        i32 rtpc = -1;
        f32 gain = 1.0f;
        std::array<f32, 4> range{};
        f32 step = 1.0f; ///< smoothing per block
    };
    struct Segment {
        std::string name;
        u64 frames = 0;
        u32 bars = 1;
        i32 next = 0;
        std::array<const PcmAsset*, kMaxStems> clips{};
    };
    struct Transition {
        u32 quantize = 2; ///< 0 immediate, 1 beat, 2 bar, 3 segment
        u32 fade_frames = 2880;
        bool keep_position = false;
    };
    std::string name;
    f64 beat_frames = 24000.0;
    u32 beats_per_bar = 4;
    f32 gain = 1.0f;
    u32 start = 0;
    std::vector<Stem> stems;
    std::vector<Segment> segments;
    std::vector<Transition> transitions; ///< from * segments + to
    std::vector<std::shared_ptr<const PcmAsset>> assets;
    mutable std::atomic<u32> users{0};
};

// ---- commands ------------------------------------------------------------------------------------

struct MixCommand {
    enum class Type : u8 {
        Play, Stop, Position, Volume, Param, Occlusion, Rtpc, State, Snapshot, BusVolume, Listener, MusicPlay, MusicGoto, MusicStop
    };
    Type type = Type::Play;
    bool flag = false;
    u8 switch_count = 0;
    u32 id = 0;
    u32 index = 0;
    u32 frames = 0;
    u32 param_mask = 0;
    u64 seed = 0;
    f32 a = 0.0f, b = 0.0f;
    Vec3 v0{0.0f}, v1{0.0f}, v2{0.0f};
    std::array<f32, kMaxCueParams> params{};
    std::array<SwitchValue, kSwitchSlots> switches{};
    const MusicData* music = nullptr;
};

struct OcclusionUpdate {
    u32 id = 0;
    CueSpatial spatial;
};

// ---- render thread state ---------------------------------------------------------------------------

/// Fades one blend child: parameter slot (or kDistanceParam) and its range.
struct BlendMod {
    i8 param = -1;
    std::array<f32, 4> range{};
};
inline constexpr u32 kMaxBlendMods = 3;

struct MixVoice {
    bool active = false;
    bool loop = false;
    bool hp_on = false, lp_on = false;
    bool band_split = false;  ///< core / body / tail: crossover high-pass while a sub plays
    CueRole role = CueRole::Body;
    u8 mod_count = 0;
    u32 instance = 0;
    const PcmAsset* asset = nullptr;
    f64 cursor = 0.0;
    f64 step = 1.0;
    u32 delay = 0;            ///< frames until the first sample
    f32 gain = 1.0f;          ///< fixed part
    f32 level = -1.0f;        ///< gain at the end of the last block (< 0 = not started)
    f32 split_mix = 0.0f;
    std::array<BlendMod, kMaxBlendMods> mods{};
    dsp::SvfCoeffs hp, lp, split;
    std::array<dsp::SvfState, 2> hp_state{}, lp_state{}, split_state{};
};

struct MixInstance {
    enum class State : u8 { Free, Playing, Fading };
    State state = State::Free;
    bool virtualized = false;
    bool restart_binaural = true;
    u32 id = 0;
    const CompiledCue* cue = nullptr;
    u64 start_frame = 0;
    u32 voices = 0;
    f32 volume = 1.0f;
    Vec3 position{0.0f};
    std::array<f32, kMaxCueParams> param{}, param_target{};
    std::array<SwitchValue, kSwitchSlots> switches{};
    u32 switch_count = 0;
    CueSpatial occlusion;
    f32 occ_gain = 1.0f, occ_log_hz = 0.0f;
    f32 distance = 0.0f;
    f32 fade = 1.0f;          ///< micro fade envelope
    f32 level = -1.0f;        ///< gain at the end of the last block (< 0 = snap)
    f32 audible = 0.0f;       ///< estimated loudness for stealing
    std::array<f32, 2> pan{-1.0f, -1.0f};
    dsp::SvfState occ_lp;
    HrtfKernel hrtf;
};

struct BusStrip {
    f32 gain = -1.0f;         ///< at the end of the last block (< 0 = snap)
    f32 lp_mix = 0.0f;
    std::array<dsp::SvfState, 2> lp{};
};

struct MusicDeck {
    const MusicData* track = nullptr;
    u32 segment = 0;
    u64 pos = 0;
    f32 gain = 0.0f, step = 0.0f; ///< linear fade per frame
    std::array<f32, kMaxStems> stem{}; ///< smoothed stem gains
    [[nodiscard]] bool active() const { return track != nullptr; }
};

using StereoBlock = std::array<f32, kMixBlock * 2>;

struct RenderState {
    f32 rate = 48000.0f;
    u64 frame = 0;
    std::array<MixVoice, Mixer::kMaxVoices> voices{};
    std::array<MixInstance, Mixer::kMaxInstances> instances{};
    std::array<u64, Mixer::kMaxCues> last_play{}; ///< frame + 1 of the last start, per cue slot
    std::array<bool, kMaxGroups> group_sub{};
    std::array<f32, kMaxRtpc> rtpc{}, rtpc_target{};
    std::array<SwitchValue, kMaxStates> states{};

    Vec3 ear{0.0f}, right{1.0f, 0.0f, 0.0f}, up{0.0f, 1.0f, 0.0f}, front{0.0f, 0.0f, -1.0f};
    bool binaural = false;
    std::array<f32, kMixBlock> reverb_send{}; ///< mono sum of the spatial buses, after their strips

    // Buses: cue audio of this block, per bus and path (0 direct, 1 spatial).
    std::array<std::array<StereoBlock, 2>, kBusCount> bus_in{};
    std::array<std::array<BusStrip, 2>, kBusCount> strips{};
    BusStrip master;
    std::array<f32, kBusCount> user_volume{1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    std::array<f32, kBusCount> trigger_level{}; ///< RMS before the strip, last block
    std::array<f64, kBusCount> trigger_acc{}, out_acc{};
    MixData::BusState from{}, now{};
    i32 snapshot = -1;
    f32 snapshot_t = 1.0f, snapshot_step = 1.0f;
    std::array<f32, kMaxDucks> duck_env{};
    std::array<u32, kMaxDucks> duck_hold{};
    std::array<f32, kBusCount> duck_db{};
    bool impulse = false;
    dsp::TruePeakLimiter limiter;
    const MixData* mix = nullptr;

    // Music.
    std::array<MusicDeck, 3> decks{};
    u32 deck = 0;
    i32 music_target = -1;
};

struct AtomicStats {
    std::atomic<u32> instances{0}, voices{0}, virtual_voices{0};
    std::atomic<u64> plays{0}, stolen{0}, rejected{0}, cooldown{0};
    std::atomic<f32> limiter_min{1.0f};
    std::array<std::atomic<f32>, kBusCount> duck_db{}, bus_db{};
    std::atomic<u32> music_pos{0xFFFFFFFFu}; ///< segment << 16 | bar
};

struct Mixer::Impl {
    u32 rate = 48000;

    // Render side.
    std::unique_ptr<RenderState> r = std::make_unique<RenderState>();
    AtomicStats stats;
    std::atomic<u64> epoch{0}; ///< odd while a block is rendered
    std::array<std::atomic<const CompiledCue*>, kMaxCues> slots{};
    std::atomic<const MixData*> mix{nullptr};
    std::atomic<IBinauralRenderer*> binaural{nullptr};
    std::atomic<IReverbRenderer*> reverb{nullptr};
    SpscRing<MixCommand, 1024> commands;
    SpscRing<OcclusionUpdate, 256> occlusion;
    SpscRing<u32, 1024> ended; ///< render -> game: finished instance ids
    StereoBlock fifo{};        ///< rest of the last block for render()
    u32 fifo_left = 0;

    // Game side.
    struct Live {
        Vec3 position{0.0f};
        const CompiledCue* cue = nullptr; ///< compare only
        u32 slot = 0;
        bool spatial = true;
    };
    template <typename T>
    struct Retired {
        std::shared_ptr<const T> data;
        u64 epoch = 0;
    };
    mutable std::mutex load_mutex; ///< names, loaders and the asset cache (loading threads)
    std::map<std::string, u32, std::less<>> cue_slots, group_slots, rtpc_slots;
    std::unordered_map<u32, u32> state_slots; ///< name hash -> slot
    std::map<std::string, CuePcmLoader, std::less<>> loaders;
    std::function<std::filesystem::path(std::string_view)> resolver;
    std::map<std::string, std::weak_ptr<const PcmAsset>> asset_cache;
    std::vector<std::shared_ptr<const CompiledCue>> cues; ///< by slot
    std::shared_ptr<const MixData> mix_data;
    std::map<std::string, std::shared_ptr<const MusicData>, std::less<>> tracks;
    std::shared_ptr<const MusicData> track;
    std::vector<Retired<CompiledCue>> old_cues;
    std::vector<Retired<MixData>> old_mix;
    std::vector<std::shared_ptr<const MusicData>> old_tracks;
    std::unordered_map<u32, Live> live;
    std::array<bool, kMaxRtpc> rtpc_seen{};
    u32 next_id = 1;
    u64 next_seed = 1;
    u64 ring_drops = 0;
    std::string snapshot_name;

    // mixer_control.cpp
    bool post(const MixCommand& c);
    [[nodiscard]] i32 rtpc_slot(std::string_view name); ///< load_mutex held
    [[nodiscard]] u32 group_slot(const std::string& name); ///< load_mutex held
    void collect();

    // cue_compile.cpp
    [[nodiscard]] Result<std::shared_ptr<const PcmAsset>> load_asset(const std::string& clip, bool mono, bool loop, f32 lufs,
                                                                            const std::array<f32, 3>& envelope_ms = {});

    // mixer_render.cpp (render thread)
    void run_commands();
    void start_cue(const MixCommand& c);
    void end_instance(MixInstance& in);
    void fade_out(MixInstance& in);
    void render_instance(u32 index);
    void update_mix();
    // mixer_voice.cpp
    struct Span {
        f32 start = 0.0f, end = 0.0f; ///< s after the start of the cue
    };
    /// Expands a node into voices.
    Span spawn(u32 instance, const CompiledCue& cue, u32 node, f32 at_s, f32 gain, f32 pitch_st,
              const std::array<BlendMod, kMaxBlendMods>& mods, u8 mod_count, u64 seed);
    [[nodiscard]] f32 mod_gain(const MixInstance& in, const BlendMod& m) const;
    /// Adds one block of a voice to `out` (mono or stereo). False when it ended.
    bool render_voice(MixVoice& v, const MixInstance& in, bool split, f32* out, u32 channels);
    // mixer_music.cpp
    void music_command(const MixCommand& c);
    void render_music();
    void start_deck(const MusicData* track, u32 segment, u64 pos, u32 fade_frames);
};

/// Equal-power trapezoid over {fade-in start, full, full, fade-out end}.
[[nodiscard]] f32 range_gain(const std::array<f32, 4>& range, f32 v);
/// Validates and resolves names; needs the rtpc / group tables of `impl`.
[[nodiscard]] Result<std::shared_ptr<const MixData>> compile_mix(const MixerDesc& desc, Mixer::Impl& impl);
[[nodiscard]] Result<std::shared_ptr<const MusicData>> compile_music(const MusicDesc& desc, Mixer::Impl& impl);

} // namespace yr::audio
