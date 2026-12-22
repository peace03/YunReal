#pragma once

// Item 215 (Phase E5): Kokoro-82M English TTS on ONNX Runtime (CPU). ONNX Runtime is loaded by
// full path at run time (onnxruntime_dir(): YR_ONNXRUNTIME_DIR, <exe dir>\onnxruntime, then the
// build's unpacked package), never through the DLL search order. Text -> EnglishG2p phonemes ->
// Kokoro vocabulary ids (<= 510 per chunk, split at sentence / clause punctuation) -> model with
// the voice style row for that length -> 24 kHz mono float PCM.
// Korean text is rejected: Kokoro-82M ships no Korean voice.

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/audio_gen/g2p.hpp"
#include "yunreal/audio_gen/speech_cache.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace yr::audio_gen {

struct OrtRuntimeInfo {
    bool compiled = false;   ///< built with the pinned package (YR_ENABLE_AUDIO_GEN)
    bool loaded = false;
    std::string dll_path;
    std::string version;
    std::string error;
};

/// Loads onnxruntime.dll once (thread-safe). Repeated calls return the same status.
[[nodiscard]] OrtRuntimeInfo ensure_onnxruntime();
[[nodiscard]] std::filesystem::path onnxruntime_dir();

struct TtsOptions {
    std::filesystem::path model_dir; ///< ensure_model(kokoro_model_spec()) result
    std::string model_file = "onnx/model_quantized.onnx";
    u32 threads = 0;                 ///< intra-op threads, 0 = ONNX Runtime default
};

struct TtsRequest {
    std::string text;
    std::string voice = "af_heart";
    f32 speed = 1.0f;
    G2pOptions g2p;
};

struct TtsResult {
    audio::PcmSnapshot pcm;          ///< raw model output, 24 kHz mono
    std::string phonemes;
    u32 tokens = 0;
    u32 chunks = 0;
    u32 dropped_symbols = 0;         ///< phoneme characters missing from the Kokoro vocabulary
    std::vector<std::string> unknown_words;
    f64 g2p_ms = 0.0;
    f64 infer_ms = 0.0;
    f64 audio_s = 0.0;
    f64 rtf = 0.0;                   ///< (g2p + inference) / audio seconds
    std::vector<SpeechSpan> spans;   ///< item 225: aligned phoneme / viseme spans of the finished audio
    f64 align_ms = 0.0;
};

class KokoroTts {
public:
    ~KokoroTts();
    KokoroTts(const KokoroTts&) = delete;
    KokoroTts& operator=(const KokoroTts&) = delete;

    [[nodiscard]] static Result<std::unique_ptr<KokoroTts>> create(const TtsOptions& options);
    [[nodiscard]] Result<TtsResult> synthesize(const TtsRequest& request);
    /// G2P only, the phonemes synthesize() would speak (item 225: repairs a cached line's sidecar).
    [[nodiscard]] Result<SpeechText> phonemize(const TtsRequest& request);
    [[nodiscard]] f64 load_ms() const noexcept;
    [[nodiscard]] u32 threads() const noexcept;

    struct Impl;

private:
    KokoroTts();
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::audio_gen
