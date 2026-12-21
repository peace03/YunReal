#pragma once

// Item 215 (Phase E5): procedural SFX. A small parametric synthesizer (oscillator or noise, pitch
// slide and vibrato, arpeggio jump, repeat, envelope, one-pole filters, bit crush) plus the
// yr_audio "proc:" presets. A prompt maps to a recipe through a keyword table; the seed jitters
// the recipe so variations stay deterministic. No ML model and no sample asset is involved.

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace yr::audio_gen {

struct SfxRecipe {
    std::string name;             ///< keyword family ("laser", "coin", ...) or "custom"
    std::string wave = "square";  ///< square | saw | sine | triangle | noise | proc
    std::string proc_clip;        ///< wave "proc": yr_audio clip id rendered instead of the synth
    f32 base_hz = 440.0f;
    f32 end_hz = 440.0f;          ///< exponential pitch slide base -> end over the sound
    f32 vibrato_hz = 0.0f;
    f32 vibrato_depth = 0.0f;     ///< fraction of the pitch
    f32 arp_ratio = 1.0f;         ///< pitch multiplier after arp_at_s (coin / power-up jump)
    f32 arp_at_s = 0.0f;
    f32 duty = 0.5f;              ///< square duty cycle
    f32 noise_mix = 0.0f;         ///< 0..1 noise added to the oscillator
    f32 attack_s = 0.005f;
    f32 sustain_s = 0.1f;
    f32 decay_s = 0.2f;
    f32 lowpass_hz = 20000.0f;
    f32 lowpass_end_hz = 20000.0f;
    f32 highpass_hz = 20.0f;
    f32 repeat_hz = 0.0f;         ///< > 0: restarts the pitch envelope (alarm, rapid fire)
    f32 bitcrush = 0.0f;          ///< 0..1, retro quantisation
    f32 seconds = 0.0f;           ///< 0 = attack + sustain + decay
};

struct SfxKeyword {
    std::string keyword;
    std::string recipe;
    bool tonal = false; ///< the WAV gate checks spectral flatness
};

[[nodiscard]] const std::vector<SfxKeyword>& sfx_keywords();

/// Recipe for a prompt ("laser zap", "coin pickup", "explosion"...). Unknown prompts are an
/// InvalidArgument error that lists the known keywords. `seed` jitters the recipe (0 = none).
[[nodiscard]] Result<SfxRecipe> recipe_from_prompt(std::string_view prompt, u64 seed);
[[nodiscard]] bool recipe_is_tonal(const SfxRecipe& recipe);

/// Renders the recipe (mono, `sample_rate`). Raw output: no normalisation (see finish_pcm).
[[nodiscard]] Result<audio::PcmSnapshot> render_sfx(const SfxRecipe& recipe, u32 sample_rate = 48000, u64 seed = 1);

} // namespace yr::audio_gen
