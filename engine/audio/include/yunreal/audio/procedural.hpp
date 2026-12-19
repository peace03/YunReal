#pragma once

// Format-agnostic procedural DSP graphs (item 175): wind, leaves, waves, rain, waterfall and
// footsteps synthesized without any WAV. A graph renders abstract mono signals; only the output
// stage picks the channel layout (mono for spatial/HRTF voices, decorrelated stereo for beds).
// Clip id grammar: "proc:<preset>[?<param>=<value>&...]" (also "gain", "seed" and "len").
// One-shot presets (impact, item 194) fire once at creation and end after "len" seconds (default
// ProceduralPresetInfo::one_shot_seconds), so their voices are reclaimed like a finished WAV.
// Parameters left out of the clip id are driven every update from the engine (see
// ProceduralParamInfo::binding): WindSettings, WaterSurface, SurfaceWetness, Waterfall and
// character movement.

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace yr::audio {

inline constexpr u32 kProceduralSlots = 4;

struct ProceduralParamInfo {
    std::string name;
    f32 default_value = 0.0f;
    f32 min_value = 0.0f;
    f32 max_value = 1.0f;
    std::string binding; // engine source, e.g. "WindSettings.strength"
};

struct ProceduralPresetInfo {
    std::string name;
    std::string description;
    bool stereo_bed = false; // true: meant as a non-spatial AmbientLayer bed
    std::vector<ProceduralParamInfo> params; // slot order (<= kProceduralSlots)
    f32 one_shot_seconds = 0.0f; // > 0: triggered once at creation, ends after this many seconds
};

[[nodiscard]] const std::vector<ProceduralPresetInfo>& procedural_presets();
[[nodiscard]] const ProceduralPresetInfo* find_procedural_preset(std::string_view name);

struct ProceduralSpec {
    std::string preset;
    std::array<f32, kProceduralSlots> values{};
    std::array<bool, kProceduralSlots> fixed{}; // set by the clip id: engine drive ignored
    f32 gain = 1.0f;
    u64 seed = 1;
    f32 length_s = 0.0f; ///< > 0: the voice ends after this many seconds (one-shot presets)
};

/// Parses "proc:<preset>?k=v&..." (the "proc:" prefix is optional). Unknown preset / parameter or
/// a non-finite value is an InvalidArgument error.
[[nodiscard]] Result<ProceduralSpec> parse_procedural_clip(std::string_view clip);

/// One running graph instance. Thread-safe drive inputs (atomics) for the game/audio thread;
/// render() is called from the mixing thread only.
class ProceduralGraph {
public:
    ProceduralGraph();
    ~ProceduralGraph();
    ProceduralGraph(const ProceduralGraph&) = delete;
    ProceduralGraph& operator=(const ProceduralGraph&) = delete;

    /// `channels` 1 builds the mono graph (spatial voices), 2+ the decorrelated stereo bed.
    [[nodiscard]] static Result<std::unique_ptr<ProceduralGraph>> create(const ProceduralSpec& spec,
                                                                         u32 sample_rate,
                                                                         u32 channels = 1);

    /// Engine-driven parameter (ignored for slots fixed by the clip id).
    void set_drive(u32 slot, f32 value);
    /// Footstep / impact trigger (counted; one impulse per call at the next block).
    void trigger();
    /// Renders `frames` interleaved frames of `channels` (1 = mono, 2 = stereo, >2: L/R alternate).
    void render(f32* out, u32 frames, u32 channels);
    [[nodiscard]] u32 node_count() const noexcept;
    [[nodiscard]] const ProceduralSpec& spec() const noexcept;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

/// Offline render (MCP preview, tests): `drive` overrides the slots not fixed by the clip id,
/// `trigger_hz` > 0 fires trigger() at that rate (footsteps).
[[nodiscard]] Result<PcmSnapshot> render_procedural(std::string_view clip,
                                                    f32 seconds,
                                                    u32 sample_rate = 48000,
                                                    u32 channels = 2,
                                                    const std::vector<f32>& drive = {},
                                                    f32 trigger_hz = 0.0f);

/// Writes interleaved f32 PCM as a 16-bit WAV (MCP preview output).
[[nodiscard]] Result<void> write_wav16(const std::filesystem::path& path, const PcmSnapshot& pcm);

/// Simple analysis for previews: RMS, peak and spectral centroid (Hz) of the left channel.
struct PcmAnalysis {
    f32 rms = 0.0f;
    f32 peak = 0.0f;
    f32 spectral_centroid_hz = 0.0f;
};
[[nodiscard]] PcmAnalysis analyze_pcm(const PcmSnapshot& pcm);

} // namespace yr::audio
