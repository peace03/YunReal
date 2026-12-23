#pragma once

#include "yunreal/audio/acoustics.hpp"
#include "yunreal/audio/backend.hpp"
#include "yunreal/audio/mixer_config.hpp"
#include "yunreal/audio/sound_cue.hpp"
#include "yunreal/audio/steam_audio.hpp"
#include "yunreal/core/handle.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace yr::audio {

class Mixer;

/// Maps a clip id (AudioSource::clip / ctx.playSound) to a playable file path.
using ClipResolver = std::function<std::filesystem::path(std::string_view)>;

struct VoiceTag;
using VoiceHandle = Handle<VoiceTag>;

enum class AudioBackend {
    Default = 0,
    Null, // headless: no device, mixing is driven manually via render_pcm()
};

/// 2026 pipeline options (item 175). All default off; AudioListener fields of the same name are
/// OR-ed in every update(), so a scene can switch them on without re-initializing the engine.
struct AudioOptions {
    /// Game thread only gathers one snapshot per update() and hands it to a dedicated audio thread
    /// through a lock-free ring; inaudible / not-playing sources get no voice (lazy handles).
    bool async_pipeline = false;
    /// Listener-centric ray-traced acoustics over static box Colliders: occlusion with edge
    /// diffraction, early reflections and geometry-driven reverb.
    bool acoustics = false;
    /// HRTF binaural output (headphones) for spatial voices created while it is on; off = stereo pan.
    bool binaural = false;
    u32 acoustic_rays = 16; // listener rays per update, accumulated over time (4-64)
    /// Bus mixer (Phase G3-b): buses, ducking, snapshots, SoundCue, dynamic music and a true-peak
    /// limiter. Once on it stays on until shutdown(); a "cue:" clip switches it on by itself.
    bool mixer = false;
    /// Steam Audio (steam_audio.hpp; YR_ENABLE_STEAM_AUDIO builds only, turns the mixer on). The HRTF
    /// replaces the built-in one of binaural voices; the reverb ("trace" or a file baked by
    /// audio.bake_reverb) replaces ReverbZones and the geometric reverb.
    bool steam_hrtf = false;
    std::string steam_reverb;
};
struct AudioEngineDesc {
    AudioBackend backend = AudioBackend::Default;
    u32 sample_rate = 48000;
    u32 channels = 2;
    u32 max_voices = 64;
    u32 max_ambient_oneshots = 8; // AmbientOneShot voices beyond this are silently skipped
    u64 seed = 1;                 // AmbientOneShot RNG seed (deterministic schedule)
    AudioOptions options{};
    MixerDesc mixer = default_mixer_desc(); // used when the mixer is switched on
    /// Replaces the built-in device (console, platform API, capture). Empty = by `backend`.
    std::function<std::unique_ptr<IAudioBackend>()> backend_factory;
};

/// Occlusion of the straight path listener -> source in [0, 1] (1 = fully blocked).
/// Injected by the runtime (physics raycast) so yr_audio never links yr_physics. Always called on the
/// thread that calls update() (the game thread), also with the async pipeline (up to 8 queries per update).
using OcclusionQuery = std::function<f32(const Vec3& listener, const Vec3& source, u64 source_entity)>;

/// ECR-A02: footstep surface hardness (0-1) under a world position, < 0 when unknown (the
/// proc:footsteps clip keeps its own `hardness`). Injected by the runtime (terrain layers); called on
/// the update() thread for each proc:footsteps source.
using SurfaceHardnessQuery = std::function<f32(const Vec3& position)>;

/// Counters for tests and diagnostics.
struct AudioStats {
    u32 active_voices = 0;
    u64 oneshots_played = 0;
    u64 oneshots_skipped = 0;
    f32 reverb_wet = 0.0f;     // smoothed reverb send currently applied
    f32 reverb_decay_s = 0.0f; // smoothed decay time currently applied
    // Async pipeline / lazy handles (item 175).
    bool async_active = false;
    u32 virtual_sources = 0;      // ECS sources known but without a voice (inaudible / culled)
    u64 lazy_registrations = 0;   // voices created on entering the audible range
    u64 lazy_releases = 0;        // voices released on leaving it
    u64 frames_submitted = 0;     // snapshots pushed by the game thread
    u64 frames_applied = 0;       // snapshots applied (sync: inline, async: audio thread)
    u64 frames_coalesced = 0;     // snapshots merged because the ring was full
    u64 async_errors = 0;         // lazy-handle voices that failed to start on the audio thread
    f32 main_thread_ms = 0.0f;    // last update() cost on the calling thread
    f32 main_thread_ms_max = 0.0f;
    f32 apply_ms = 0.0f;          // last snapshot apply cost (audio thread when async)
    f32 apply_ms_max = 0.0f;
    // Acoustics (item 175).
    u32 acoustic_triangles = 0;
    f32 acoustic_rt60_s = 0.0f;   // geometric (Eyring) estimate around the listener
    f32 acoustic_enclosure = 0.0f; // fraction of listener rays that hit geometry
    f32 acoustic_absorption = 0.0f;
    u32 early_reflection_taps = 0;
    u32 occluded_voices = 0;
    u32 diffracted_voices = 0;
    u32 procedural_voices = 0;
    u32 binaural_voices = 0;
};

struct ListenerState {
    Vec3 position{0.0f};
    Vec3 forward{0.0f, 0.0f, -1.0f};
    Vec3 up{0.0f, 1.0f, 0.0f};
    Vec3 velocity{0.0f};
};

enum class Attenuation {
    None = 0,
    Inverse,
    Linear,
    Exponential,
};

struct VoiceDesc {
    Vec3 position{0.0f};
    f32 volume = 1.0f;
    f32 pitch = 1.0f;
    bool looping = false;
    bool spatial = true;
    Attenuation attenuation = Attenuation::Inverse;
    f32 min_distance = 1.0f;
    f32 max_distance = 50.0f;
    f32 rolloff = 1.0f;
    f32 doppler_factor = 0.0f; // velocities come from update(); 0 = no doppler
    bool occlusion_enabled = false;
    f32 occlusion_lpf_min_hz = 800.0f;
    f32 occlusion_gain_db = -12.0f;
    f32 start_s = 0.0f; ///< item 239: files start at this position (looping: wrapped); tone / proc ignore it
    Bus bus = Bus::Sfx;  ///< used while the bus mixer is on
};

/// "inverse" | "linear" | "exponential" | "none" (unknown -> Inverse).
[[nodiscard]] Attenuation parse_attenuation(std::string_view name) noexcept;

/// Mixed PCM block (interleaved f32) used for headless snapshots and tests.
struct PcmSnapshot {
    u32 sample_rate = 0;
    u32 channels = 0;
    std::vector<f32> samples;
};

/// Item 219: a streaming one-shot voice synthesized block by block on the mixing thread.
class SynthVoice {
public:
    virtual ~SynthVoice() = default;
    /// Writes up to `frames` mono samples and returns how many; fewer means the sound has ended.
    /// Runs on the mixing thread: no allocation, no locks.
    virtual u32 render(f32* mono, u32 frames) = 0;
};

/// Item 219: synthesizer for clip ids "<scheme>:..." registered by a higher layer (the runtime
/// registers "modal" from yr_audio_gen). Called on the thread that creates the voice (the audio
/// thread with the async pipeline), so it must be thread-safe. Schemes nobody registered keep going
/// to the clip resolver as before.
using ClipSynthesizer = std::function<Result<std::unique_ptr<SynthVoice>>(std::string_view clip, u32 sample_rate)>;

/// miniaudio-based 3D audio engine (miniaudio types are hidden behind Impl).
class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;
    AudioEngine(AudioEngine&&) noexcept;
    AudioEngine& operator=(AudioEngine&&) noexcept;

    [[nodiscard]] Result<void> initialize(const AudioEngineDesc& desc = {});
    void shutdown();

    void set_listener(const ListenerState& listener);
    /// Master gain applied to the whole mix (settings `audio.master_volume`), clamped to [0, 1].
    /// Non-finite values are ignored. Kept across initialize()/shutdown().
    void set_master_volume(f32 volume);
    [[nodiscard]] f32 master_volume() const noexcept;
    [[nodiscard]] Result<VoiceHandle> play_tone(f32 frequency_hz,
                                                f32 duration_sec,
                                                const VoiceDesc& desc = {});
    [[nodiscard]] Result<VoiceHandle> play_wav(const std::filesystem::path& wav_path,
                                               const VoiceDesc& desc = {});
    [[nodiscard]] Result<void> set_voice_position(VoiceHandle voice, const Vec3& position);
    /// Item 239: gain of a playing voice (sequencer fades).
    [[nodiscard]] Result<void> set_voice_volume(VoiceHandle voice, f32 volume);
    /// Item 239: playback position (s) in the clip; nullopt when the voice ended or the async pipeline
    /// owns it.
    [[nodiscard]] std::optional<f32> voice_time(VoiceHandle voice) const;
    void stop(VoiceHandle voice);

    /// Clip id -> path mapping used by play_clip (and ECS voices). Empty = use the id as a path.
    void set_clip_resolver(ClipResolver resolver);
    /// Item 219: clip ids starting with "<scheme>:" play the synthesizer's PCM (one-shot). An empty
    /// function removes the scheme.
    void set_clip_synthesizer(std::string scheme, ClipSynthesizer synthesizer);

    /// One-shot playback by clip id: "tone:<hz>" plays a generated sine, "proc:<preset>[?k=v&..]"
    /// a procedural DSP graph (procedural.hpp, no file), anything else is resolved through the
    /// clip resolver and played as a WAV. With the async pipeline the handle is lazy: the voice is
    /// created on the audio thread and load errors only show up in the log/stats.
    [[nodiscard]] Result<VoiceHandle> play_clip(std::string_view clip, const VoiceDesc& desc = {});

    // ---- Phase G3-b bus mixer (calling thread) ----
    /// Switches the mixer on, or reconfigures it. Needs a stereo output.
    [[nodiscard]] Result<void> enable_mixer(const MixerDesc& desc);
    [[nodiscard]] Result<void> enable_mixer(); ///< with AudioEngineDesc::mixer; no-op when already on
    [[nodiscard]] Mixer* mixer() const noexcept; ///< nullptr while it is off
    /// "cue:<name>[?..]": play_clip() and AudioSource play SoundCue files found by the clip resolver.
    /// This loads one ahead of its first use.
    [[nodiscard]] Result<void> preload_cue(std::string_view clip);
    /// Produces the PCM of "<scheme>:.." clips inside cues (offline synthesis); survives shutdown().
    void set_cue_loader(std::string scheme, CuePcmLoader loader);
    /// Cue id -> file, for hot reload.
    [[nodiscard]] const std::vector<std::pair<std::string, std::filesystem::path>>& loaded_cue_files() const noexcept;
    /// Bakes the reverb of the geometry the acoustics see (box Colliders and static meshes of `world`).
    /// Blocks for the whole bake; game thread.
    [[nodiscard]] Result<SteamBake> bake_reverb(ecs::World& world, const SteamBakeDesc& desc);
    [[nodiscard]] SteamAudioStats steam_stats() const; ///< zeros while Steam Audio is off
    [[nodiscard]] BackendStats backend_stats() const;
    [[nodiscard]] const char* backend_name() const;

    /// Starts/stops the ECS-managed voice of an AudioSource entity.
    void set_ecs_voice_playing(u64 entity_id, bool playing);

    /// Starts voices for ECS AudioSource entities and tracks the AudioListener entity.
    /// Final engine gain = master_volume() * AudioListener.master_volume.
    [[nodiscard]] Result<void> sync_from_ecs(ecs::World& world);

    /// sync_from_ecs + per-frame environment: doppler velocities (position delta / dt, > 100 m/s
    /// treated as a teleport), occlusion (~10 Hz per voice, smoothed), ReverbZone blending,
    /// AmbientLayer fades and AmbientOneShot scheduling.
    [[nodiscard]] Result<void> update(ecs::World& world, f32 dt);

    void set_occlusion_query(OcclusionQuery query);
    void set_surface_hardness_query(SurfaceHardnessQuery query);
    /// ECR-A01: static triangle geometry (mesh colliders, terrain) the acoustics add to the box
    /// Colliders, world space. Replaces the previous set; empty clears it. Game thread.
    void set_static_acoustic_meshes(std::vector<AcousticMesh> meshes);
    /// Mixer parameter read by AmbientLayer / AmbientOneShot ("altitude" is built in).
    void set_ambience_parameter(std::string_view name, f32 value);
    [[nodiscard]] AudioStats stats() const;

    /// Mixes `frame_count` frames offline (null backend) and returns the interleaved PCM.
    /// With the async pipeline it first waits for the audio thread (flush), so tests stay exact.
    [[nodiscard]] Result<PcmSnapshot> render_pcm(u32 frame_count);
    /// Device-thread style mix into `out` (frame_count * channels floats) without waiting for the
    /// audio thread: benchmarks pace this like a sound card to count deadline misses (xruns).
    [[nodiscard]] Result<void> render_into(f32* out, u32 frame_count);

    /// Options applied in addition to the AudioListener flags (see AudioOptions).
    void set_options(const AudioOptions& options);
    [[nodiscard]] AudioOptions options() const;
    /// Blocks until the audio thread applied every submitted snapshot (no-op when synchronous).
    void flush();

    struct Impl; // opaque (audio_internal.hpp)

private:
    std::unique_ptr<Impl> impl_;
};

/// Reads and parses a SoundCue file.
[[nodiscard]] Result<CueDesc> load_cue_file(const std::filesystem::path& path);

} // namespace yr::audio
