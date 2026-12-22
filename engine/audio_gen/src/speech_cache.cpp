// Item 225 (Phase F2.5): speech cache bundle (speech_cache.hpp).

#include "yunreal/audio_gen/speech_cache.hpp"

#include "yunreal/audio_gen/model_cache.hpp"
#include "yunreal/audio_gen/wav_gate.hpp"
#include "yunreal/facial/viseme.hpp"

#include <glaze/glaze.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <fstream>
#include <iterator>
#include <system_error>

namespace yr::audio_gen {

namespace fs = std::filesystem;

namespace {

/// Unique per process and call: concurrent writers of one key never share a temporary file.
[[nodiscard]] fs::path temp_name(const fs::path& p) {
    static std::atomic<u64> counter{0};
    static const u64 session = static_cast<u64>(std::chrono::system_clock::now().time_since_epoch().count());
    return fs::path(p).concat(std::format(".{:x}-{}.part", session, counter.fetch_add(1)));
}

[[nodiscard]] Result<void> publish(const fs::path& tmp, const fs::path& dst) {
    std::error_code ec;
    fs::rename(tmp, dst, ec); // replaces an existing file in one step
    if (!ec) return {};
    const std::string why = ec.message();
    fs::remove(tmp, ec);
    return make_error(ErrorCode::IoError, "Cannot move the speech cache file into place.", why);
}

[[nodiscard]] fs::path sidecar_of(const fs::path& root, const std::string& key) { return root / (key + ".tts.json"); }

[[nodiscard]] Result<void> write_sidecar(const fs::path& root, const std::string& key, const SpeechMeta& meta) {
    std::string json;
    if (glz::write_json(meta, json)) return make_error(ErrorCode::ParseError, "Cannot serialize the speech sidecar.");
    const fs::path dst = sidecar_of(root, key), tmp = temp_name(dst);
    bool ok = false;
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write(json.data(), static_cast<std::streamsize>(json.size()));
        f.close();
        ok = !f.fail();
    }
    if (!ok) {
        std::error_code ec;
        fs::remove(tmp, ec);
        return make_error(ErrorCode::IoError, "Cannot write the speech sidecar.", dst.string());
    }
    return publish(tmp, dst);
}

[[nodiscard]] bool read_sidecar(const fs::path& path, SpeechMeta& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    const std::string json((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return !glz::read<glz::opts{.error_on_unknown_keys = false}>(out, json);
}

/// Sidecar of `pcm` as stored; also returns the alignment time.
[[nodiscard]] SpeechMeta make_meta(const std::string& key, const std::string& wav_sha, const audio::PcmSnapshot& pcm,
                                   const SpeechText& text, f64& align_ms) {
    const auto t0 = std::chrono::steady_clock::now();
    SpeechMeta m{.bundle = speech_bundle_hash(key, wav_sha), .wav_sha256 = wav_sha, .g2p_version = std::string(kG2pVersion),
                 .aligner_version = std::string(facial::kAlignerVersion), .text = text};
    const u32 ch = (std::max)(pcm.channels, 1u);
    m.audio_s = pcm.sample_rate > 0 ? static_cast<f64>(pcm.samples.size() / ch) / pcm.sample_rate : 0.0;
    if (auto spans = align_speech(text.phonemes, pcm)) {
        m.spans = std::move(*spans);
    } else {
        spdlog::warn("Speech alignment failed (phonemes kept, no spans): {}", describe(spans.error()));
    }
    align_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return m;
}

} // namespace

std::string speech_bundle_hash(std::string_view key, std::string_view wav_sha256) {
    const std::string s = std::format("speech1|{}|{}|{}|{}", key, wav_sha256, kG2pVersion, facial::kAlignerVersion);
    return sha256_hex(std::span(reinterpret_cast<const u8*>(s.data()), s.size()));
}

Result<std::vector<SpeechSpan>> align_speech(const std::string& phonemes, const audio::PcmSnapshot& pcm) {
    const u32 ch = (std::max)(pcm.channels, 1u);
    std::vector<f32> mono(pcm.samples.size() / ch, 0.0f);
    for (usize i = 0; i < mono.size(); ++i) {
        for (u32 c = 0; c < ch; ++c) mono[i] += pcm.samples[i * ch + c] / static_cast<f32>(ch);
    }
    auto spans = facial::align_phonemes(phonemes, mono, pcm.sample_rate);
    if (!spans) return std::unexpected(spans.error());
    std::vector<SpeechSpan> out;
    out.reserve(spans->size());
    for (auto& s : *spans) out.push_back({std::move(s.phoneme), std::move(s.viseme), s.start_s, s.end_s});
    return out;
}

Result<CachedSpeech> store_speech(const fs::path& root, const std::string& key, const audio::PcmSnapshot& pcm,
                                  const SpeechText& text) {
    std::error_code ec;
    fs::create_directories(root, ec);
    const fs::path dst = root / (key + ".wav"), tmp = temp_name(dst);
    if (auto w = write_wav(tmp, pcm, false); !w) {
        fs::remove(tmp, ec);
        return std::unexpected(w.error());
    }
    // Align the stored 16-bit samples, so a later re-alignment from the file gives the same spans.
    auto stored = read_wav(tmp);
    auto sha = sha256_file(tmp);
    if (!stored || !sha) {
        fs::remove(tmp, ec);
        return std::unexpected(!stored ? stored.error() : sha.error());
    }
    CachedSpeech out{.pcm = std::move(*stored)};
    out.meta = make_meta(key, *sha, out.pcm, text, out.align_ms);
    if (auto r = publish(tmp, dst); !r) return std::unexpected(r.error());
    if (auto r = write_sidecar(root, key, out.meta); !r) return std::unexpected(r.error());
    return out;
}

Result<CachedSpeech> load_speech(const fs::path& root, const std::string& key,
                                 const std::function<Result<SpeechText>()>& phonemize) {
    const fs::path wav = root / (key + ".wav");
    std::error_code ec;
    if (!fs::exists(wav, ec)) return make_error(ErrorCode::NotFound, "No cached speech.", key);
    auto pcm = read_wav(wav);
    auto sha = sha256_file(wav);
    if (!pcm || !sha || pcm->samples.empty()) return make_error(ErrorCode::NotFound, "Cached speech is unreadable.", key);
    CachedSpeech out{.pcm = std::move(*pcm)};
    if (read_sidecar(sidecar_of(root, key), out.meta) && out.meta.bundle == speech_bundle_hash(key, *sha) &&
        !out.meta.text.phonemes.empty()) {
        return out;
    }
    auto text = phonemize();
    if (!text) return std::unexpected(text.error());
    out.meta = make_meta(key, *sha, out.pcm, *text, out.align_ms);
    out.realigned = true;
    if (auto r = write_sidecar(root, key, out.meta); !r) { // still a hit: the next call repairs again
        spdlog::warn("Speech sidecar not written: {}", describe(r.error()));
    }
    return out;
}

} // namespace yr::audio_gen
