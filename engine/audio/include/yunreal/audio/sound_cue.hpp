#pragma once

// Phase G3-b SoundCue: a recursive JSON tree that describes one game sound.
//
//   wave      plays a clip
//   layer     plays every child
//   random    plays one child by weight, never one of the last `no_repeat` picks
//   switch    plays the child whose `when` equals the value of `param` ("" = default)
//   blend     plays every child; `range` fades each one over the value of `param`
//   sequence  plays the children one after another (`delay_ms` after the previous one's start, or its
//             end with `after_end`)
//
// compile_cue() turns the tree into an immutable CompiledCue (flat nodes, decoded PCM). The render
// thread walks it when the sound starts, so jitter and sequence delays land on exact samples.

#include "yunreal/audio/mixer_config.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace yr::audio {

struct PcmSnapshot;

struct CueNodeDesc {
    std::string type = "wave";
    std::string clip;              ///< wave: file, "tone:<hz>?s=", "proc:..", or a registered "<scheme>:.."
    std::string role = "body";     ///< sub | transient | core | body | tail (band split)
    f32 volume_db = 0.0f;
    f32 volume_jitter_db = 0.0f;   ///< +- per play
    f32 pitch_st = 0.0f;           ///< semitones
    f32 pitch_jitter_st = 0.0f;    ///< +- per play
    f32 delay_ms = 0.0f;
    std::array<f32, 2> jitter_ms{0.0f, 0.0f}; ///< extra random delay [min, max], sample accurate
    f32 lowpass_hz = 0.0f;         ///< 0 = off
    f32 lowpass_jitter_oct = 0.0f; ///< +- octaves per play
    f32 highpass_hz = 0.0f;
    f32 lufs = 0.0f;               ///< wave: loudness normalisation target, 0 = keep the level
    /// wave: [attack, hold, decay to -60 dB]; decay 0 = no envelope. Baked into the PCM at load, before lufs.
    std::array<f32, 3> envelope_ms{0.0f, 0.0f, 0.0f};
    u32 seed = 0;                  ///< decorrelates this layer
    bool loop = false;
    // As a child:
    f32 weight = 1.0f;             ///< of random
    std::string when;              ///< of switch
    std::array<f32, 4> range{0.0f, 0.0f, 1.0f, 1.0f}; ///< of blend: fade-in start, full, full, fade-out end
    bool after_end = false;        ///< of sequence
    // As a parent:
    std::string param;             ///< switch: state name; blend: parameter name ("distance" is built in)
    u32 no_repeat = 1;             ///< random
    std::vector<CueNodeDesc> children;
};

struct CueParamDesc {
    std::string name;
    f32 value = 0.0f;           ///< until the game sets it
    f32 smoothing_ms = 0.0f;    ///< 0 = MixerDesc::rtpc_smoothing_ms
    bool global = false;        ///< follows Mixer::set_rtpc(name) instead of the instance
};

struct CueDesc {
    u32 schema_version = 1;
    std::string name;
    std::string bus = "sfx";
    std::string group;          ///< voice group; "" = the cue itself with the default limits
    i32 priority = 50;          ///< higher survives stealing
    f32 volume_db = 0.0f;
    bool spatial = true;
    f32 min_distance = 1.0f;
    f32 max_distance = 60.0f;
    bool duck_impulse = false;  ///< fires the "impulse" duck rules (big explosions)
    f32 crossover_hz = 100.0f;  ///< 80 .. 120: high-pass of core / body / tail while a sub layer plays
    std::vector<CueParamDesc> params;
    CueNodeDesc root;
};

[[nodiscard]] Result<CueDesc> parse_cue_json(std::string_view json);

/// Clip id -> PCM at `sample_rate`. Runs on the loading thread, never while rendering.
using CuePcmLoader = std::function<Result<PcmSnapshot>(std::string_view clip, u32 sample_rate)>;

// ---- compiled form (immutable once published) ------------------------------------------------------

struct PcmAsset {
    std::vector<f32> samples; ///< interleaved, 1 or 2 channels, plus guard frames for interpolation
    u32 channels = 1;
    u32 frames = 0;
    bool loop = false;
    f32 lufs = -120.0f;
};

enum class CueNodeType : u8 { Wave, Layer, Random, Switch, Blend, Sequence };
enum class CueRole : u8 { Sub, Transient, Core, Body, Tail };

inline constexpr u32 kMaxCueParams = 8;
inline constexpr u32 kMaxCueNodes = 128;
inline constexpr u32 kMaxCueDepth = 12;
inline constexpr u32 kMaxNoRepeat = 4;
inline constexpr i8 kDistanceParam = -2; ///< built-in "distance" (m)

struct CompiledNode {
    CueNodeType type = CueNodeType::Wave;
    CueRole role = CueRole::Body;
    bool loop = false;
    bool after_end = false;
    i8 param = -1;
    u8 no_repeat = 0;
    u16 first_child = 0;
    u16 child_count = 0;
    u16 random_state = 0;      ///< index into CompiledCue::random
    u32 when = 0;              ///< hash, 0 = default
    u32 state = 0;             ///< switch: hash of the state name
    u32 seed = 0;
    f32 weight = 1.0f;
    f32 gain = 1.0f;
    f32 volume_jitter_db = 0.0f;
    f32 pitch_st = 0.0f;
    f32 pitch_jitter_st = 0.0f;
    f32 delay_s = 0.0f;
    std::array<f32, 2> jitter_s{0.0f, 0.0f};
    f32 lowpass_hz = 0.0f;
    f32 lowpass_jitter_oct = 0.0f;
    f32 highpass_hz = 0.0f;
    std::array<f32, 4> range{};
    const PcmAsset* asset = nullptr;
};

struct CompiledCue {
    struct Param {
        std::string name;
        f32 value = 0.0f;
        f32 smoothing_ms = 0.0f;
        i32 global = -1; ///< Mixer rtpc slot
    };
    /// Shuffle memory: written by the render thread only.
    struct RandomState {
        std::array<u16, kMaxNoRepeat> last{};
        u32 count = 0;
    };
    std::string name;
    Bus bus = Bus::Sfx;
    u32 group = 0;
    i32 priority = 50;
    f32 gain = 1.0f;
    bool spatial = true;
    bool duck_impulse = false;
    bool has_loop = false;
    f32 min_distance = 1.0f;
    f32 max_distance = 60.0f;
    f32 crossover_hz = 100.0f;
    std::vector<Param> params;
    std::vector<CompiledNode> nodes; ///< [0] = root, children contiguous
    std::vector<std::shared_ptr<const PcmAsset>> assets;
    mutable std::vector<RandomState> random;
    mutable std::atomic<u32> users{0}; ///< playing instances (render thread)
    u32 slot = 0;
    u32 version = 1;
};

/// FNV-1a of a switch value (never 0 for a non-empty string).
[[nodiscard]] u32 cue_hash(std::string_view value) noexcept;

} // namespace yr::audio
