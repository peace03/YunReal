#pragma once

// Phase G3-b, SFX tier 1: a vocal-tract model for grunts, growls, screams and breaths (own code, no
// model, no sample). Source-filter: a glottal flow derivative with an open, a closing and a return
// phase (jitter = period noise, shimmer = amplitude noise, subharmonic = alternating cycles, growl =
// ventricular-fold beating), breath noise gated by the glottis, frication noise, then a cascade of
// F1..F3 (from vowels or explicit) and the higher tube resonances, all scaled by the tract length.
//
// Clip: "formant:<preset>?seed=3&pitch=0.8&tract=30&seconds=1.2&growl=0.6&breath=..&jitter=..&
//        shimmer=..&sub=.." (clip_generators.hpp).

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace yr::audio_gen {

/// Articulation key. Values glide between keys (frequencies on a log scale).
struct VocalKey {
    f32 at = 0.0f;           ///< 0..1 of the sound
    f32 f0 = 110.0f;         ///< Hz
    std::string vowel = "schwa"; ///< a e i o u schwa m; ignored when f1 > 0
    f32 f1 = 0.0f;           ///< Hz at a 17.5 cm tract
    f32 f2 = 0.0f;
    f32 f3 = 0.0f;
    f32 voiced = 1.0f;
    f32 breath = 0.05f;      ///< aspiration noise at the glottis
    f32 hiss = 0.0f;         ///< frication noise in the mouth
    f32 gain = 1.0f;
};

struct VocalPreset {
    std::string name;
    std::string description;
    std::vector<std::string> keywords;
    f32 seconds = 0.6f;
    f32 tract_cm = 17.5f;    ///< adult male 17.5, goblin ~11, ogre ~28, dragon 60+
    f32 open_quotient = 0.6f;///< low = pressed, high = breathy
    f32 tilt_hz = 4000.0f;   ///< spectral tilt of the source (one-pole)
    f32 jitter = 0.01f;      ///< period noise (fraction, 1 sigma)
    f32 shimmer = 0.05f;     ///< amplitude noise (fraction, 1 sigma)
    f32 subharmonic = 0.0f;  ///< 0..1: every second cycle weaker and longer (octave down)
    f32 growl = 0.0f;        ///< 0..1: slow ventricular-fold beating
    f32 growl_hz = 32.0f;
    f32 bandwidth = 1.0f;    ///< formant bandwidth scale
    f32 hiss_hz = 5000.0f;
    f32 drive = 0.0f;        ///< soft saturation
    f32 variation = 0.06f;   ///< per-seed spread of pitch, length and formants
    std::vector<VocalKey> keys;
};

[[nodiscard]] const std::vector<VocalPreset>& vocal_presets();
[[nodiscard]] const VocalPreset* find_vocal_preset(std::string_view name);
[[nodiscard]] Result<VocalPreset> parse_vocal_preset(std::string_view json);
/// Preset whose name or keyword appears first in the prompt.
[[nodiscard]] Result<VocalPreset> vocal_from_prompt(std::string_view prompt);

/// Mono, peak 0.5, deterministic per seed.
[[nodiscard]] Result<audio::PcmSnapshot> render_vocal(const VocalPreset& preset, u32 sample_rate = 48000, u64 seed = 1);

struct VocalClip {
    VocalPreset preset;
    u64 seed = 1;
};
[[nodiscard]] Result<VocalClip> parse_vocal_clip(std::string_view clip);

} // namespace yr::audio_gen
