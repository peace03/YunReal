#pragma once

// Item 225 (Phase F2.5): speech cache bundle. One generated line = <key>.wav + <key>.tts.json (same
// key): the sidecar holds the spoken phonemes, the aligned phoneme / viseme spans and what they
// were made from (WAV SHA-256, G2P and aligner versions). Both files are written to a temporary name
// and renamed, the sidecar last, so a reader sees a complete bundle or a WAV without a matching
// sidecar. In that case (deleted, truncated, older aligner, replaced WAV, pre-item-225 cache) only
// G2P + forced alignment run again and the sidecar is rewritten: no synthesis.

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::audio_gen {

/// Bump when EnglishG2p output changes for the same text (cached phonemes are then rebuilt).
inline constexpr std::string_view kG2pVersion = "misaki-us-1";

struct SpeechSpan {
    std::string phoneme;
    std::string viseme;
    f32 start_s = 0.0f;
    f32 end_s = 0.0f;
};

/// What the text turns into before synthesis (KokoroTts::phonemize).
struct SpeechText {
    std::string phonemes;
    u32 tokens = 0;
    u32 dropped_symbols = 0;
    std::vector<std::string> unknown_words;
};

struct SpeechMeta {
    u32 schema = 1;
    std::string bundle;          ///< speech_bundle_hash(): key + WAV hash + G2P / aligner versions
    std::string wav_sha256;
    std::string g2p_version;
    std::string aligner_version;
    SpeechText text;
    f64 audio_s = 0.0;
    std::vector<SpeechSpan> spans;
};

struct CachedSpeech {
    audio::PcmSnapshot pcm;
    SpeechMeta meta;
    bool realigned = false;      ///< sidecar was missing / stale and has been rebuilt from the WAV
    f64 align_ms = 0.0;
};

/// Ties the sidecar to the audio key (text, voice, speed, model, ...), the WAV bytes and the versions.
[[nodiscard]] std::string speech_bundle_hash(std::string_view key, std::string_view wav_sha256);

/// Phoneme / viseme spans of finished speech (yr_facial forced alignment). A clip too short to align
/// gives an error; callers keep the phonemes and store no spans.
[[nodiscard]] Result<std::vector<SpeechSpan>> align_speech(const std::string& phonemes, const audio::PcmSnapshot& pcm);

/// Writes the bundle atomically and returns the stored speech (spans aligned on the stored samples).
[[nodiscard]] Result<CachedSpeech> store_speech(const std::filesystem::path& root, const std::string& key,
                                                const audio::PcmSnapshot& pcm, const SpeechText& text);

/// NotFound: no readable WAV of that key (synthesize). Otherwise phonemes are always filled: from a
/// valid sidecar, or from `phonemize` + alignment when the sidecar does not match.
[[nodiscard]] Result<CachedSpeech> load_speech(const std::filesystem::path& root, const std::string& key,
                                               const std::function<Result<SpeechText>()>& phonemize);

} // namespace yr::audio_gen
