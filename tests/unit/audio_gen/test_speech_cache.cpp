// Item 225 (Phase F2.5): speech cache bundle (WAV + phoneme sidecar): hits keep the phonemes, broken
// or stale sidecars are repaired by alignment only. With the Kokoro files in the model cache the same
// is checked end to end through generate_speech.

#include "yunreal/audio_gen/generate.hpp"
#include "yunreal/audio_gen/model_cache.hpp"
#include "yunreal/audio_gen/speech_cache.hpp"

#include "test_temp.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <iterator>
#include <numbers>

using namespace yr;
using namespace yr::audio_gen;
namespace fs = std::filesystem;

namespace {

// "mAsA": hum, vowel, noise, vowel - enough structure for the aligner.
audio::PcmSnapshot fake_speech() {
    audio::PcmSnapshot p{.sample_rate = 24000, .channels = 1};
    u32 rng = 7;
    for (usize i = 0; i < 24000; ++i) {
        const f32 t = static_cast<f32>(i) / 24000.0f;
        rng = rng * 1664525u + 1013904223u;
        const f32 noise = static_cast<f32>(rng >> 16) / 32768.0f - 1.0f;
        const f32 tone = std::sin(2.0f * std::numbers::pi_v<f32> * 140.0f * t);
        const f32 s = t < 0.1f ? 0.0f : t < 0.25f ? 0.15f * tone : t < 0.45f ? 0.6f * tone : t < 0.6f ? 0.12f * noise : t < 0.85f ? 0.6f * tone : 0.0f;
        p.samples.push_back(s);
    }
    return p;
}

std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {(std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()};
}
void spit(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }

bool same_spans(const std::vector<SpeechSpan>& a, const std::vector<SpeechSpan>& b) {
    if (a.size() != b.size()) return false;
    for (usize i = 0; i < a.size(); ++i) {
        if (a[i].phoneme != b[i].phoneme || a[i].viseme != b[i].viseme || a[i].start_s != b[i].start_s || a[i].end_s != b[i].end_s) return false;
    }
    return true;
}

} // namespace

TEST_CASE("speech cache: hits keep phonemes, broken sidecars are repaired without synthesis", "[audio_gen][225]") {
    const fs::path root = fs::temp_directory_path() / "yr_speech_cache_225";
    fs::remove_all(root);
    const SpeechText text{.phonemes = "mˈɑsˈɑ", .tokens = 6, .unknown_words = {}};
    u32 g2p_calls = 0;
    const auto phonemize = [&]() -> Result<SpeechText> {
        ++g2p_calls;
        return text;
    };
    CHECK_FALSE(load_speech(root, "k", phonemize).has_value());
    CHECK(g2p_calls == 0); // a miss does no work

    auto first = store_speech(root, "k", fake_speech(), text);
    REQUIRE(first.has_value());
    REQUIRE(first->meta.spans.size() >= 4);
    const fs::path side = root / "k.tts.json", wav = root / "k.wav";
    REQUIRE(fs::exists(side));
    const auto expect_same = [&](const Result<CachedSpeech>& r, bool realigned) {
        REQUIRE(r.has_value());
        CHECK(r->realigned == realigned);
        CHECK(r->meta.text.phonemes == text.phonemes);
        CHECK(r->meta.text.tokens == 6);
        CHECK(same_spans(r->meta.spans, first->meta.spans));
        CHECK(r->pcm.samples == first->pcm.samples);
    };

    expect_same(load_speech(root, "k", phonemize), false);
    CHECK(g2p_calls == 0);

    const std::string good = slurp(side);
    SECTION("missing") { fs::remove(side); }
    SECTION("truncated") { spit(side, good.substr(0, good.size() / 2)); }
    SECTION("empty phonemes") {
        std::string s = good;
        const auto at = s.find(text.phonemes);
        REQUIRE(at != std::string::npos);
        s.erase(at, text.phonemes.size());
        spit(side, s);
    }
    SECTION("other version") {
        std::string s = good;
        const auto at = s.find(first->meta.bundle);
        REQUIRE(at != std::string::npos);
        s.replace(at, first->meta.bundle.size(), std::string(first->meta.bundle.size(), '0'));
        spit(side, s);
    }
    expect_same(load_speech(root, "k", phonemize), true);
    CHECK(g2p_calls == 1);
    CHECK(slurp(side) == good); // repaired file = the original
    expect_same(load_speech(root, "k", phonemize), false);
    CHECK(g2p_calls == 1);
    for (const auto& e : fs::directory_iterator(root)) CHECK(e.path().extension() != ".part");
    fs::remove_all(root);
}

TEST_CASE("speech cache: a replaced WAV is re-aligned", "[audio_gen][225]") {
    const fs::path root = fs::temp_directory_path() / "yr_speech_cache_225b";
    fs::remove_all(root);
    const SpeechText text{.phonemes = "mˈɑsˈɑ", .tokens = 6};
    auto a = store_speech(root, "k", fake_speech(), text);
    REQUIRE(a.has_value());
    audio::PcmSnapshot late = fake_speech();
    late.samples.insert(late.samples.begin(), 4800, 0.0f);
    REQUIRE(write_wav(root / "k.wav", late, false).has_value());
    auto r = load_speech(root, "k", [&]() -> Result<SpeechText> { return text; });
    REQUIRE(r.has_value());
    CHECK(r->realigned);
    CHECK_FALSE(same_spans(r->meta.spans, a->meta.spans));
    fs::remove_all(root);
}

TEST_CASE("speech cache end to end: Kokoro lines keep phonemes on hits", "[audio_gen][225][kokoro]") {
    const ModelSpec spec = kokoro_model_spec({"af_heart"});
    if (!model_present(spec) || !ensure_onnxruntime().loaded) SKIP("Kokoro files are not in the model cache.");
    auto dir = ensure_model(spec, false);
    REQUIRE(dir.has_value());
    auto tts = KokoroTts::create({.model_dir = *dir});
    REQUIRE(tts.has_value());
    const TtsRequest req{.text = "Keep the map dry, please.", .speed = 1.013f};
    auto key = generate_speech(**tts, req, "test-225", {.use_cache = false});
    REQUIRE(key.has_value());
    const fs::path base = audio_cache_root() / key->cache_key;
    const auto clean = [&] {
        fs::remove(fs::path(base).concat(".wav"));
        fs::remove(fs::path(base).concat(".tts.json"));
    };
    clean();
    auto first = generate_speech(**tts, req, "test-225", {});
    auto hit = generate_speech(**tts, req, "test-225", {});
    fs::remove(fs::path(base).concat(".tts.json"));
    auto repaired = generate_speech(**tts, req, "test-225", {});
    clean();
    REQUIRE((first && hit && repaired));
    CHECK_FALSE(first->cache_hit);
    CHECK(hit->cache_hit);
    CHECK_FALSE(hit->realigned);
    CHECK(repaired->cache_hit);
    CHECK(repaired->realigned);
    CHECK(repaired->tts.infer_ms == 0.0);
    CHECK_FALSE(first->tts.phonemes.empty());
    for (const auto* r : {&*hit, &*repaired}) {
        CHECK(r->tts.phonemes == first->tts.phonemes);
        CHECK(r->tts.tokens == first->tts.tokens);
        CHECK(same_spans(r->tts.spans, first->tts.spans));
    }
}
