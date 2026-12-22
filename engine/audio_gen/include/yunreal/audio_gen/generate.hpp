#pragma once

// Item 215 (Phase E5): gated generation. Each attempt renders, judges the raw output and the
// finished (DC-blocked, trimmed, normalised) audio with the WAV gate, and on a failure tries again
// with a new variation (SFX: next seed; TTS: speed nudge) up to `max_attempts`. Passing results go
// to the generation cache keyed by the request and the model hash, so a repeated request is a
// file copy. Speech is cached as a WAV + phoneme sidecar bundle (speech_cache.hpp), so a hit returns the
// same phonemes and spans as the first call. `inject_faults` corrupts the first N raw renders (tests / measurements of the loop).

#include "yunreal/audio_gen/sfx.hpp"
#include "yunreal/audio_gen/sfx_v2.hpp"
#include "yunreal/audio_gen/tts.hpp"
#include "yunreal/audio_gen/wav_gate.hpp"
#include "yunreal/core/result.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace yr::audio_gen {

struct GateAttempt {
    u32 index = 0;
    u64 seed = 0;
    f32 speed = 1.0f;
    std::string injected;       ///< fault injected into this raw render ("" = none)
    WavGateReport raw;
    WavGateReport final_report;
    bool pass = false;
};

struct GenerateOptions {
    u32 max_attempts = 3;
    bool use_cache = true;
    f32 peak_dbfs = -3.0f;
    bool sfx_v21 = false;                   ///< item 226: v2 SFX renders with the v2.1 options
    std::vector<std::string> inject_faults; ///< per attempt: "silence" | "clip" | "over_level" | ""
};

struct GeneratedAudio {
    audio::PcmSnapshot pcm;     ///< finished audio of the passing (or last) attempt
    bool pass = false;
    bool cache_hit = false;
    bool realigned = false;     ///< TTS cache hit whose phoneme sidecar was rebuilt without synthesis
    std::string cache_key;
    std::vector<GateAttempt> attempts;
    SfxRecipe recipe;           ///< SFX only (v1)
    SfxPresetV2 preset;         ///< SFX v2 only
    TtsResult tts;              ///< TTS only (pcm moved out)
};

/// Corrupts PCM in place like the WAV gate's defect classes (measurements and tests).
void inject_fault(audio::PcmSnapshot& pcm, std::string_view fault);

[[nodiscard]] Result<GeneratedAudio> generate_sfx(const SfxRecipe& recipe, u64 seed, const GenerateOptions& options);
/// Item 219: v2 recipe through the same gate / retry / cache loop (retries re-render with the next
/// seed; the cache key covers the whole preset, so edited presets never hit stale files).
[[nodiscard]] Result<GeneratedAudio> generate_sfx_v2(const SfxPresetV2& preset, u64 seed, const GenerateOptions& options);
[[nodiscard]] Result<GeneratedAudio> generate_speech(KokoroTts& tts, const TtsRequest& request,
                                                     const std::string& model_hash, const GenerateOptions& options);

} // namespace yr::audio_gen
