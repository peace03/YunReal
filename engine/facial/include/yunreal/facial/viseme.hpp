#pragma once

// Item 221 (Phase F2-a): lightweight lipsync fallback (own implementation, no ML, no GPL G2P).
// Input: the phoneme string the TTS spoke (misaki / Kokoro IPA, e.g. from yr_audio_gen::EnglishG2p)
// and the PCM. 1) acoustic features at 100 Hz (log energy, zero-crossing rate, voicing by
// normalised autocorrelation), 2) forced alignment of the phoneme sequence by a left-to-right
// Viterbi over phoneme states (class-template emission cost + duration prior, optional pauses
// between words, mandatory pauses at punctuation), 3) phoneme -> viseme (ARKit weights) and
// dominance-function coarticulation (Cohen-Massaro style, bilabials dominant), 4) jaw scaled by
// the energy envelope, 5) optional emotion pose, 6) key reduction into a FacialClip.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/facial/facial_clip.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::facial {

struct PhonemeSpan {
    std::string phoneme;   ///< one IPA symbol (diphthong letters of misaki: A I O W Y)
    std::string viseme;    ///< sil PP FF TH DD kk CH SS RR aa E I O U @
    f32 start_s = 0.0f;
    f32 end_s = 0.0f;
};

struct VisemeBakeParams {
    f32 fps = 30.0f;
    f32 lead_s = 0.03f;               ///< anticipation: lips move this much before the sound
    f32 dominance_rate = 14.0f;       ///< 1/s decay of each phoneme's dominance
    f32 jaw_scale = 1.0f;
    f32 energy_jaw = 0.5f;            ///< 0 = fixed viseme jaw, 1 = jaw fully follows the energy envelope
    std::string emotion = "neutral";  ///< neutral | joy | anger | sadness | amazement | fear | disgust
    f32 emotion_strength = 0.0f;
    f32 tolerance = 0.01f;            ///< key reduction tolerance
};

struct VisemeBakeReport {
    u32 phonemes = 0;
    u32 frames_100hz = 0;
    u32 pauses = 0;
    f64 align_ms = 0.0;
    f64 bake_ms = 0.0;
    std::vector<PhonemeSpan> spans;
};

/// Splits a misaki phoneme string into symbols (stress / length marks dropped, spaces = word
/// boundaries "_", punctuation = pauses "|").
[[nodiscard]] std::vector<std::string> split_phonemes(std::string_view phonemes);
/// Viseme class of one symbol ("" for boundaries / unknown).
[[nodiscard]] std::string_view viseme_of(std::string_view phoneme);
/// ARKit weights of a viseme class.
[[nodiscard]] ArkitWeights viseme_pose(std::string_view viseme);
/// Static emotion pose (upper face + mouth corners) at strength 1.
[[nodiscard]] ArkitWeights emotion_pose(std::string_view emotion);

/// Mono PCM of a RIFF WAV (PCM 16 / 24 / 32-bit or float 32; channels averaged).
struct MonoPcm {
    u32 sample_rate = 0;
    std::vector<f32> samples;
};
[[nodiscard]] Result<MonoPcm> read_wav_mono(const std::filesystem::path& path);
[[nodiscard]] Result<MonoPcm> parse_wav_mono(std::span<const u8> bytes);

/// Version of the alignment result (features, class templates, viseme table). Bump it when a change
/// moves spans or visemes: caches of aligned spans (audio.tts, item 225) re-align instead of re-using.
inline constexpr std::string_view kAlignerVersion = "viterbi-1";

/// Forced alignment only: phoneme / viseme spans of the whole clip (pauses included, contiguous).
[[nodiscard]] Result<std::vector<PhonemeSpan>> align_phonemes(std::string_view phonemes, std::span<const f32> pcm, u32 sample_rate);

/// Aligns `phonemes` to mono PCM and bakes the lipsync clip.
[[nodiscard]] Result<FacialClip> bake_viseme_clip(std::string_view phonemes, std::span<const f32> pcm, u32 sample_rate,
                                                  const VisemeBakeParams& params, VisemeBakeReport* report = nullptr);

} // namespace yr::facial
