#pragma once

// Phase G3-b: data of the bus mixer and the dynamic music player. Plain aggregates read from JSON
// (glaze); Mixer compiles them into immutable structs before the render thread sees them.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace yr::audio {

enum class Bus : u8 { Master = 0, Bgm, Sfx, Voice, Ambient };
inline constexpr u32 kBusCount = 5;
/// "master" | "bgm" | "sfx" | "voice" | "ambient"; anything else is an error.
[[nodiscard]] Result<Bus> parse_bus(std::string_view name);
[[nodiscard]] const char* bus_name(Bus bus) noexcept;

struct BusMix {
    f32 gain_db = 0.0f;
    f32 lowpass_hz = 20000.0f;
};

/// Named mix state. Buses it does not list go to 0 dB / open filter.
struct MixSnapshotDesc {
    std::string name;
    f32 fade_s = 0.5f; ///< interpolation time (dB linear, cutoff logarithmic)
    std::map<std::string, BusMix> buses;
};

/// Sidechain: while `trigger` is loud, `targets` are pulled down to `amount_db`.
struct DuckRule {
    std::string trigger = "voice"; ///< a bus name (level detector), or "impulse" (cues with duck_impulse)
    std::vector<std::string> targets{"bgm", "ambient"};
    f32 amount_db = -6.0f;     ///< -4 .. -8
    f32 attack_ms = 10.0f;     ///< 5 .. 15, time to 90% of the change
    f32 release_ms = 400.0f;   ///< 200 .. 600, time to 90% of the recovery
    f32 hold_ms = 120.0f;      ///< bridges the gaps between words
    f32 threshold_db = -45.0f; ///< trigger bus level (dBFS RMS)
};

/// Voice group: how many sounds of one kind may overlap.
struct VoiceGroupDesc {
    std::string name;
    u32 max_voices = 6;       ///< 4 .. 8 is the useful range
    f32 cooldown_ms = 30.0f;  ///< 20 .. 80: a retrigger of the same cue inside it is dropped
};

struct LimiterDesc {
    bool enabled = true;
    f32 ceiling_dbtp = -1.0f;
    f32 lookahead_ms = 1.5f;
    f32 release_ms = 80.0f;
    bool soft_clip = true;     ///< rounds peaks above `soft_knee_db` before the limiter
    f32 soft_knee_db = 0.0f;
};

struct MixerDesc {
    u32 schema_version = 1;
    std::map<std::string, BusMix> buses; ///< static bus trims
    std::vector<MixSnapshotDesc> snapshots;
    std::vector<DuckRule> ducks;
    std::vector<VoiceGroupDesc> groups;
    LimiterDesc limiter;
    f32 rtpc_smoothing_ms = 20.0f; ///< 10 .. 30
    f32 micro_fade_ms = 3.0f;      ///< 2 .. 5, steal / stop / jump
    u32 max_instances = 48;        ///< audible sounds over all groups (<= 56)
};

/// explore / tension / pause snapshots, dialogue and explosion ducking, a few groups.
[[nodiscard]] MixerDesc default_mixer_desc();
[[nodiscard]] Result<MixerDesc> parse_mixer_json(std::string_view json);

// ---- dynamic music -------------------------------------------------------------------------------

/// Vertical layer: its gain follows a parameter over `range` = {fade-in start, full, full, fade-out end}.
struct MusicStemDesc {
    std::string name;
    f32 gain_db = 0.0f;
    std::string param = "intensity";
    std::array<f32, 4> range{0.0f, 0.0f, 1.0f, 1.0f};
    f32 fade_s = 0.5f;
};

/// Horizontal section, `bars` long. A clip may be longer: its tail rings over the next section.
struct MusicSegmentDesc {
    std::string name;
    u32 bars = 4;
    std::vector<std::string> clips; ///< one per stem, "" = silent
    std::string next;               ///< section that follows by itself; "" = repeats
};

struct MusicTransitionDesc {
    std::string from = "*";
    std::string to = "*";
    std::string quantize = "bar"; ///< immediate | beat | bar | segment
    f32 fade_ms = 60.0f;
    bool keep_position = false;   ///< enter at the same bar instead of the start
};

struct MusicDesc {
    u32 schema_version = 1;
    std::string name;
    f32 bpm = 120.0f;
    u32 beats_per_bar = 4;
    f32 target_lufs = -18.0f; ///< the loudest section with every stem up is normalised to this; 0 = off
    std::vector<MusicStemDesc> stems;
    std::vector<MusicSegmentDesc> segments;
    std::vector<MusicTransitionDesc> transitions;
    std::string start; ///< first section, "" = segments[0]
};

[[nodiscard]] Result<MusicDesc> parse_music_json(std::string_view json);

} // namespace yr::audio
