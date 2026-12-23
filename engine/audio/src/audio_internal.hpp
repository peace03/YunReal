#pragma once

// Shared AudioEngine::Impl for the audio_*.cpp files.
// miniaudio.h is header-only here; MINIAUDIO_IMPLEMENTATION lives in backend_miniaudio.cpp.
//
// Item 175 single pipeline: update() = gather (calling thread, ECS -> FrameInput, audio_gather.cpp)
// + apply (FrameInput -> voices / nodes). Synchronous mode applies inline; the async pipeline
// pushes the FrameInput through a lock-free ring to the audio thread (audio_async.cpp).
// Ownership: GameSide + the pipeline's building frame belong to the calling thread, everything
// else in Impl belongs to whichever thread applies (never both at once).

#include "yunreal/audio/acoustics.hpp"
#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/audio/mixer.hpp"
#include "yunreal/audio/procedural.hpp"
#include "yunreal/core/rng.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <miniaudio.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace yr::audio {

inline constexpr u64 kNoEnd = (std::numeric_limits<u64>::max)();
inline constexpr u32 kLazyBit = 0x80000000u; // VoiceHandle.index of an async (lazy) handle
inline constexpr u32 kCueBit = 0x40000000u;  // VoiceHandle.index of a SoundCue (mixer instance)
inline constexpr u32 kCueIdMask = 0x3FFFFFFFu;
inline bool is_cue(VoiceHandle h) { return (h.index & (kLazyBit | kCueBit)) == kCueBit; }

inline bool finite_v(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

struct HrtfNode;
struct EarlyReflectionNode;

/// ma_data_source over a ProceduralGraph (audio_proc_source.cpp).
struct ProcSource {
    ma_data_source_base base{};
    std::unique_ptr<ProceduralGraph> graph;
    u32 channels = 1;
    u32 rate = 48000;
    u64 total_frames = 0; ///< item 194 one-shot length (0 = endless)
    u64 cursor = 0;
    std::unique_ptr<SynthVoice> synth; ///< item 219: streaming synthesized one-shot (graph == nullptr)
};
[[nodiscard]] Result<std::unique_ptr<ProcSource>> make_proc_source(std::string_view clip, u32 rate, u32 channels);
void destroy_proc_source(ProcSource* src);
/// Item 219: a one-shot source over a streaming synthesized voice (mono, played as `channels`).
[[nodiscard]] Result<std::unique_ptr<ProcSource>> make_synth_source(std::unique_ptr<SynthVoice> voice, u32 rate, u32 channels);

struct MixNodes; // audio_mixer.cpp
struct MixNodesDeleter {
    void operator()(MixNodes* n) const;
};
[[nodiscard]] ma_node* hrtf_base(HrtfNode& n);

struct HrtfDeleter {
    void operator()(HrtfNode* n) const;
};
struct ProcDeleter {
    void operator()(ProcSource* s) const { destroy_proc_source(s); }
};

struct Voice {
    ma_sound sound{};
    ma_waveform wave{};
    ma_lpf_node lpf{}; // occlusion / acoustics filter, only when has_lpf
    std::unique_ptr<ProcSource, ProcDeleter> proc;
    std::unique_ptr<HrtfNode, HrtfDeleter> hrtf;
    bool has_lpf = false;
    bool is_tone = false;
    bool alive = false;
    u32 steam_slot = Mixer::kMaxInstances; // after the slots of the cues
    bool dying = false;  // mixer on: stop() fades out for a few ms before the slot is reused
    Bus mix_bus = Bus::Sfx;
    u32 generation = 1;
    u64 end_frame = kNoEnd; // engine time at which a finite tone is finished

    // Environment state (update()).
    u64 entity_id = 0;
    bool spatial = true;
    f32 base_volume = 1.0f;
    f32 doppler_factor = 0.0f;
    f32 max_distance = 50.0f;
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

    // Acoustics (item 175).
    f32 acoustic_timer = 0.0f;
    bool acoustic_sampled = false;
    f32 path_gain = 1.0f, path_gain_target = 1.0f;
    f32 path_log_hz = 0.0f, path_log_hz_target = 0.0f;
    Vec3 apparent{0.0f}, apparent_target{0.0f};
    bool path_occluded = false, path_diffracted = false;
    u32 steps_seen = 0;
};

/// world bus: spatial voices -> splitter -> {endpoint (dry), lpf -> reverb (tail), delay (early),
/// early reflection taps (acoustics)}.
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

// ---- FrameInput (one snapshot per update) -----------------------------------------------------

struct SourceConfig {
    u64 entity = 0;
    std::string clip;
    std::filesystem::path path; // resolved on the calling thread (empty for tone:/proc:)
    VoiceDesc desc;
    bool play_on_start = true;
};

struct SourceInput {
    u64 entity = 0;
    Vec3 position{0.0f};
    f32 occlusion = -1.0f; // calling-thread query sample (async), -1 = none this frame
    std::array<f32, kProceduralSlots> drive{};
    u32 drive_mask = 0; // bit s: drive[s] valid
    u32 steps = 0;      // footstep counter
};

struct ZoneInput {
    Vec3 center{0.0f};
    bool sphere = false;
    Vec3 half_extents{5.0f};
    f32 radius = 5.0f, blend_distance_m = 2.0f;
    i32 priority = 0;
    f32 decay_time_s = 1.5f, early_delay_ms = 20.0f, early_gain = 0.3f, lowpass_hz = 8000.0f, wet = 0.35f;
};

struct LayerConfig {
    u64 entity = 0;
    std::string clip;
    std::filesystem::path path;
    std::string parameter;
};

struct LayerInput {
    u64 entity = 0;
    f32 volume = 1.0f, range_min = 0.0f, range_max = 1.0f, fade_width = 0.1f, fade_seconds = 1.0f;
    std::array<f32, kProceduralSlots> drive{};
    u32 drive_mask = 0;
};

struct OneShotConfig {
    u64 entity = 0;
    u64 seed_key = 0;
    std::vector<std::string> clips;
    std::vector<std::filesystem::path> paths;
    std::string parameter;
};

struct OneShotInput {
    u64 entity = 0;
    f32 interval_min_s = 5.0f, interval_max_s = 15.0f, radius_min_m = 5.0f, radius_max_m = 20.0f;
    f32 volume = 1.0f, pitch_jitter = 0.1f, range_min = 0.0f, range_max = 1.0f;
};

struct Command {
    enum class Kind : u8 { PlayClip, PlayTone, PlayWav, Stop, SetPosition, SetVolume, SetEcsPlaying, SetParameter };
    Kind kind = Kind::PlayClip;
    u32 lazy = 0;
    VoiceDesc desc;
    std::string text;               // clip id / parameter name
    std::filesystem::path path;     // resolved file
    f32 a = 0.0f, b = 0.0f;
    u64 entity = 0;
    bool flag = false;
    Vec3 position{0.0f};
};

struct FrameInput {
    // Transient: rebuilt by every gather.
    f32 dt = 0.0f;
    bool full = false; // update() (environment + ambience) vs sync_from_ecs()
    bool listener_found = false;
    ListenerState listener;
    f32 listener_volume = 1.0f;
    AudioOptions options;
    std::vector<SourceInput> sources;
    std::vector<ZoneInput> zones;
    std::vector<LayerInput> layers;
    std::vector<OneShotInput> oneshots;
    // Durable: kept until applied (a coalesced frame accumulates them).
    std::vector<SourceConfig> source_configs;
    std::vector<u64> removed_sources;
    std::vector<LayerConfig> layer_configs;
    std::vector<u64> removed_layers;
    std::vector<OneShotConfig> oneshot_configs;
    std::vector<u64> removed_oneshots;
    std::vector<Command> commands;
    std::vector<AcousticBox> geometry_boxes; // static box Colliders (when geometry_changed)
    std::shared_ptr<const std::vector<AcousticMesh>> geometry_meshes; // ECR-A01 (when geometry_changed)
    bool geometry_changed = false;
    std::vector<Mixer::Probe> cue_probes; // SoundCues that need an acoustic path

    void clear_transient() {
        dt = 0.0f;
        full = false;
        listener_found = false;
        sources.clear();
        zones.clear();
        layers.clear();
        oneshots.clear();
    }
    void clear_all() {
        clear_transient();
        source_configs.clear();
        removed_sources.clear();
        layer_configs.clear();
        removed_layers.clear();
        oneshot_configs.clear();
        removed_oneshots.clear();
        commands.clear();
        geometry_boxes.clear();
        geometry_meshes.reset();
        geometry_changed = false;
    }
};

/// Calling-thread mirror of what the apply side already knows (registration happens once).
struct GameSide {
    struct SourceMirror {
        u64 frame = 0;
        Vec3 last_position{0.0f};
        bool has_last = false;
        f32 stride_accum = 0.0f;
        u32 steps = 0;
        f32 occlusion_timer = 0.0f;
        bool occlusion_enabled = false;
        u8 proc_kind = 0; // 0 none, else 1 + preset index
        f32 stride = 0.75f;
        std::string cue_clip; // "cue:.." sources: played by the mixer, never an engine voice
        CueInstanceId cue_id = 0;
        f32 cue_volume = 1.0f, cue_pitch = 1.0f;
    };
    std::unordered_map<u64, bool> cue_requests; // set_ecs_voice_playing before the first gather
    bool mixer_failed = false;
    bool steam_failed = false;
    f32 probe_timer = 0.0f;
    u32 probe_cursor = 0;
    std::unordered_map<u64, SourceMirror> sources;
    std::unordered_map<u64, u64> layers;   // entity -> frame seen
    std::unordered_map<u64, u64> oneshots; // entity -> frame seen
    std::unordered_map<u64, u8> layer_proc;
    u64 frame = 0;
    u32 occlusion_cursor = 0;
    u64 geometry_hash = 0;
    u32 geometry_check = 0;
    std::shared_ptr<const std::vector<AcousticMesh>> static_meshes; // ECR-A01, set_static_acoustic_meshes
    u64 static_meshes_version = 0;
    u32 next_lazy = 1;
    u64 submitted = 0, coalesced = 0;
    f32 main_ms = 0.0f, main_ms_max = 0.0f;
};

struct AsyncPipeline; // audio_async.cpp
struct AsyncPipelineDeleter {
    void operator()(AsyncPipeline* p) const;
};

struct AudioEngine::Impl {
    AudioEngineDesc desc;
    ma_engine engine{};
    bool initialized = false;
    std::atomic<f32> master_volume{1.0f};
    f32 listener_volume = 1.0f; // AudioListener.master_volume (multiplied with master_volume)
    std::vector<std::unique_ptr<Voice>> voices; // stable addresses for ma_sound
    std::vector<u32> free_slots;
    std::unordered_map<u64, VoiceHandle> ecs_voices; // entity id -> voice
    ClipResolver clip_resolver;
    // Item 219: clip synthesizers by scheme (set from the game thread, read where voices start).
    std::mutex synth_mutex;
    std::vector<std::pair<std::string, ClipSynthesizer>> synthesizers;
    std::atomic<bool> any_synthesizer{false}; // lock-free "nothing registered" fast path
    [[nodiscard]] ClipSynthesizer find_synthesizer(std::string_view clip);
    [[nodiscard]] Result<VoiceHandle> play_synth(const ClipSynthesizer& synth, std::string_view clip, const VoiceDesc& desc);
    std::unordered_set<u64> pending_starts; // set_ecs_voice_playing(true) waiting for next sync

    // Environment.
    ListenerState listener;
    Vec3 listener_last_position{0.0f};
    bool listener_has_last = false;
    OcclusionQuery occlusion_query;
    SurfaceHardnessQuery surface_hardness_query;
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

    // Item 175: apply-side registries.
    AudioOptions options;      // set_options() (OR-ed with the listener flags per frame)
    AudioOptions frame_options; // effective options of the frame being applied
    std::unordered_map<u64, SourceConfig> source_configs;
    std::unordered_map<u64, LayerConfig> layer_configs;
    std::unordered_map<u64, OneShotConfig> oneshot_configs;
    std::unordered_set<u64> virtual_sources; // lazy: wants to play, no voice (out of range)
    std::unordered_map<u64, u64> virtual_since; // looping virtual source -> engine frame it began
    std::unordered_map<u32, VoiceHandle> lazy_map;
    AcousticGeometry geometry;
    AcousticTracer tracer;
    u32 acoustic_cursor = 0;
    f32 acoustic_trace_timer = 0.0f;
    RoomEstimate room;
    bool room_valid = false;

    // Calling thread.
    GameSide game;
    std::unique_ptr<FrameInput> sync_frame; // reused by synchronous updates
    std::unique_ptr<AsyncPipeline, AsyncPipelineDeleter> async;

    // Phase G3-b (audio_mixer.cpp). `mixer`, cue_* and game_listener belong to the calling thread.
    std::unique_ptr<IAudioBackend> device;
    std::unique_ptr<MixNodes, MixNodesDeleter> mix_nodes;
    std::unique_ptr<Mixer> mixer;
    std::unique_ptr<SteamAudio> steam;     // calling thread; created once, freed after the graph
    std::string steam_probe_file;          // calling thread
    std::atomic<SteamAudio*> live_steam{nullptr};
    std::atomic<IBinauralRenderer*> steam_hrtf{nullptr};
    std::atomic<bool> steam_reverb_on{false};
    std::atomic<MixNodes*> routing{nullptr};
    std::atomic<Mixer*> live_mixer{nullptr};
    bool voices_routed = false; // applying thread
    u32 cue_path_cursor = 0;    // applying thread
    ListenerState game_listener;
    std::map<std::string, CuePcmLoader> cue_loaders;
    std::vector<std::pair<std::string, std::filesystem::path>> cue_files;
    // Render thread.
    Mixer* block_mixer = nullptr; // set while the graph is read for a mixer block
    std::array<f32, kMixBlock * 2> fifo{};
    u32 fifo_left = 0;
    static constexpr u32 kGraphBlock = 480;  // miniaudio node cache; see render()
    std::vector<f32> direct_fifo;            // mixer off: rest of the last block (sized in initialize())
    u32 direct_left = 0;

    ~Impl() { shutdown(); }

    [[nodiscard]] Result<void> enable_mixer(const MixerDesc& d);
    void update_steam(FrameInput& in); ///< calling thread: follows the options
    void render(f32* out, u32 frames); ///< render thread
    void route_to_bus(Voice& v);
    void sync_bus_routing();
    [[nodiscard]] ma_node* env_input();
    [[nodiscard]] Result<void> ensure_cue(std::string_view clip);
    [[nodiscard]] Result<VoiceHandle> play_cue(std::string_view clip, const VoiceDesc& d);
    bool set_cue_playing(u64 entity, bool playing); ///< false: not a known cue source
    /// True when the source is a cue (nothing goes to the applying thread).
    bool gather_cue(u64 entity, const ecs::AudioSource& src, const Vec3& pos, GameSide::SourceMirror& mir, bool fresh);
    void update_mixer(FrameInput& in);
    void update_cue_paths(const FrameInput& in);

    void shutdown();
    static void release(Voice& v);
    Voice* find(VoiceHandle h);
    bool finished(Voice& v);
    std::optional<u32> acquire_slot();
    void configure(Voice& v, const VoiceDesc& d);
    void set_volume(Voice& v, f32 volume); ///< item 239
    void apply_engine_volume();

    [[nodiscard]] std::filesystem::path resolve(std::string_view clip) const;
    [[nodiscard]] Result<VoiceHandle> play_tone(f32 frequency_hz, f32 duration_sec, const VoiceDesc& desc);
    /// `prototype` != nullptr: ma_sound_init_copy (decoded once, shared); else init from file.
    [[nodiscard]] Result<VoiceHandle> play_file(const std::filesystem::path& path,
                                                const VoiceDesc& desc,
                                                ma_uint32 flags,
                                                const ma_sound* prototype = nullptr);
    [[nodiscard]] Result<VoiceHandle> play_proc(std::string_view clip, const VoiceDesc& desc);
    /// tone: / proc: / file (path already resolved when non-empty).
    [[nodiscard]] Result<VoiceHandle> play_any(std::string_view clip,
                                               const std::filesystem::path& path,
                                               const VoiceDesc& desc,
                                               ma_uint32 flags = MA_SOUND_FLAG_DECODE);
    void stop(VoiceHandle h);
    [[nodiscard]] bool use_binaural(const VoiceDesc& d) const;
    [[nodiscard]] bool acoustics_on() const;

    // audio_gather.cpp (calling thread)
    void gather(ecs::World& world, f32 dt, bool full, FrameInput& out);
    [[nodiscard]] VoiceHandle new_lazy_handle();

    // audio_ecs.cpp (applying thread)
    [[nodiscard]] Result<void> apply(FrameInput& in);
    [[nodiscard]] Result<void> apply_sources(const FrameInput& in);
    void apply_commands(FrameInput& in);
    [[nodiscard]] VoiceHandle resolve_handle(VoiceHandle h) const;

    // audio_graph.cpp
    void init_env_bus();
    /// Attaches a fresh voice to the world bus (spatial) with an optional occlusion LPF / HRTF.
    void route_voice(Voice& v, const VoiceDesc& d);
    void update_motion(f32 dt);
    void update_occlusion(f32 dt, bool use_query);
    void update_reverb(const FrameInput& in, f32 dt);
    void update_early_reflections();

    // audio_acoustics.cpp
    void update_acoustics(f32 dt);
    void update_spatial_output();

    // audio_ambience.cpp
    [[nodiscard]] f32 parameter_value(const std::string& name) const;
    [[nodiscard]] Result<void> update_ambience(const FrameInput& in, f32 dt);
    void reset_ambience();

    // audio_async.cpp
    void start_async();
    void stop_async();
    [[nodiscard]] bool async_running() const;
    /// Calling thread: frame to append commands to (async) or nullptr (sync: execute now).
    [[nodiscard]] FrameInput* command_frame();
    /// Async: hands the building frame to the audio thread (or coalesces when the ring is full).
    void submit();
    void flush();
};

/// Equal-power gain of a layer for parameter value `p` (edges are sin/cos ramps of `fade_width`
/// centred on range_min / range_max, so adjacent layers sum to unit power).
[[nodiscard]] f32 ambient_gain(f32 p, f32 range_min, f32 range_max, f32 fade_width);

} // namespace yr::audio
