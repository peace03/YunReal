// Phase G3-b: vocal-tract synthesis (presets through the WAV gate, pitch, tract length, subharmonics,
// clip grammar) and generated clips inside a SoundCue.

#include "yunreal/audio_gen/clip_generators.hpp"
#include "yunreal/audio_gen/formant.hpp"
#include "yunreal/audio_gen/wav_gate.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <numbers>

using namespace yr;
using namespace yr::audio_gen;

namespace {

/// Power at `hz` (Goertzel) over a Hann window of `n` samples from `at`.
f64 power(const std::vector<f32>& x, usize at, usize n, f64 hz) {
    const f64 w = 2.0 * std::numbers::pi * hz / 48000.0;
    f64 re = 0.0, im = 0.0;
    for (usize i = 0; i < n; ++i) {
        const f64 v = x[at + i] * (0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<f64>(i) / static_cast<f64>(n)));
        re += v * std::cos(w * static_cast<f64>(i));
        im -= v * std::sin(w * static_cast<f64>(i));
    }
    return (re * re + im * im) / static_cast<f64>(n * n);
}

f64 band(const std::vector<f32>& x, f64 lo, f64 hi, f64 step) {
    f64 sum = 0.0;
    for (f64 hz = lo; hz <= hi; hz += step) sum += power(x, 12000, 24000, hz);
    return sum;
}

VocalPreset steady(f32 f0, const char* vowel) {
    VocalPreset p{.name = "steady", .seconds = 1.0f, .jitter = 0.0f, .shimmer = 0.0f, .variation = 0.0f};
    p.keys = {VocalKey{.at = 0.0f, .f0 = f0, .vowel = vowel, .breath = 0.0f}};
    return p;
}

} // namespace

TEST_CASE("every vocal preset passes the WAV gate", "[audio_gen][g3b]") {
    REQUIRE(vocal_presets().size() == 9);
    for (const VocalPreset& p : vocal_presets()) {
        for (const u64 seed : {1ull, 2ull, 3ull, 4ull}) {
            auto pcm = render_vocal(p, 48000, seed);
            REQUIRE(pcm);
            finish_pcm(*pcm);
            const WavGateReport r = verify_pcm(*pcm);
            std::string why;
            for (const auto& f : r.failures) why += f + " ";
            INFO(p.name << " seed " << seed << ": " << why);
            CHECK(r.pass);
        }
    }
}

TEST_CASE("vocal renders are deterministic per seed and differ across seeds", "[audio_gen][g3b]") {
    const VocalPreset& p = *find_vocal_preset("beast_growl");
    auto a = render_vocal(p, 48000, 5), b = render_vocal(p, 48000, 5), c = render_vocal(p, 48000, 6);
    REQUIRE((a && b && c));
    CHECK(a->samples == b->samples);
    CHECK(a->samples != c->samples);
}

TEST_CASE("the glottal pitch is the requested one and subharmonics add the octave below", "[audio_gen][g3b]") {
    VocalPreset p = steady(200.0f, "schwa");
    auto plain = render_vocal(p, 48000, 1);
    REQUIRE(plain);
    const auto& x = plain->samples;
    // The pitch drifts by a fraction of a percent; compare bands around the partials.
    const auto partial = [](const std::vector<f32>& s, f64 hz) { return band(s, hz * 0.95, hz * 1.05, 1.0); };
    CHECK(partial(x, 200.0) > 100.0 * partial(x, 150.0));
    CHECK(partial(x, 400.0) > 100.0 * partial(x, 300.0));
    p.subharmonic = 0.8f; // cycles alternate: energy at half the pitch
    auto sub = render_vocal(p, 48000, 1);
    REQUIRE(sub);
    CHECK(partial(sub->samples, 96.0) / partial(sub->samples, 192.0) > 30.0 * partial(x, 96.0) / partial(x, 200.0));
}

TEST_CASE("formants follow the vowel and the tract length", "[audio_gen][g3b]") {
    auto a = render_vocal(steady(80.0f, "a"), 48000, 1), i = render_vocal(steady(80.0f, "i"), 48000, 1);
    REQUIRE((a && i));
    // a: F1 730, F2 1090. i: F1 270, F2 2290.
    CHECK(band(a->samples, 600, 1200, 5) > 4.0 * band(a->samples, 1900, 2500, 5));
    CHECK(band(i->samples, 1900, 2700, 5) > 2.0 * band(i->samples, 900, 1700, 5));
    VocalPreset big = steady(80.0f, "a");
    big.tract_cm = 35.0f; // twice the length: every resonance an octave down
    auto b = render_vocal(big, 48000, 1);
    REQUIRE(b);
    const f64 high_a = band(a->samples, 600, 1200, 5) / band(a->samples, 280, 560, 5);
    const f64 high_b = band(b->samples, 600, 1200, 5) / band(b->samples, 280, 560, 5);
    CHECK(high_a > 4.0 * high_b);
}

TEST_CASE("formant clips parse overrides and reject mistakes", "[audio_gen][g3b]") {
    auto c = parse_vocal_clip("formant:grunt?seed=7&pitch=0.5&tract=30&growl=0.9");
    REQUIRE(c);
    CHECK(c->seed == 7);
    CHECK(c->preset.tract_cm == 30.0f);
    CHECK(c->preset.keys[0].f0 == Catch::Approx(find_vocal_preset("grunt")->keys[0].f0 * 0.5f));
    CHECK_FALSE(parse_vocal_clip("formant:nope"));
    CHECK_FALSE(parse_vocal_clip("formant:grunt?pitch=0"));
    CHECK_FALSE(parse_vocal_clip("formant:grunt?pitch=1x"));
    CHECK_FALSE(parse_vocal_clip("formant:grunt?volume=1"));
    CHECK_FALSE(render_generated_clip("formant:grunt?tract=1", 48000));
    CHECK_FALSE(render_generated_clip("formant:grunt?seconds=900", 48000));
    REQUIRE(vocal_from_prompt("A Dragon roars far away"));
    CHECK(vocal_from_prompt("A Dragon roars far away")->name == "beast_roar");
    CHECK_FALSE(parse_vocal_preset(R"({"name":"x","keys":[{"at":0,"vowel":"zz"}]})"));
    CHECK_FALSE(parse_vocal_preset(R"({"name":"x","keys":[]})"));
}

TEST_CASE("a cue layers generated clips and falls back without core textures", "[audio_gen][g3b]") {
    auto mixer = audio::Mixer::create(audio::default_mixer_desc(), 48000);
    REQUIRE(mixer);
    register_clip_generators(**mixer);
    CHECK_FALSE(render_generated_clip("sfxcore:no_such_texture_g3b", 48000));
    CHECK_FALSE(render_generated_clip("sfxcore:../secret|sfx2:explosion", 48000));
    auto fallback = render_generated_clip("sfxcore:no_such_texture_g3b|sfx2:explosion?seed=2", 48000);
    auto direct = render_generated_clip("sfx2:explosion?seed=2", 48000);
    REQUIRE((fallback && direct));
    CHECK(fallback->samples == direct->samples);
    REQUIRE((*mixer)->load_cue_json(R"({"name":"hybrid","spatial":false,"root":{"type":"layer","children":[
        {"clip":"sfxcore:no_such_texture_g3b|sfx2:explosion","role":"core"},
        {"clip":"formant:beast_roar","role":"body","delay_ms":50},
        {"clip":"modal:metal?impulse=20","role":"transient"}]}})"));
    auto pcm = audio::render_cue(**mixer, "hybrid", {}, 1.0f);
    REQUIRE(pcm);
    f32 peak = 0.0f;
    for (const f32 v : pcm->samples) peak = (std::max)(peak, std::abs(v));
    CHECK(peak > 0.1f);
    CHECK((*mixer)->stats().plays == 1);
}

TEST_CASE("generated clips play as direct engine voices", "[audio_gen][g3b]") {
    audio::AudioEngine engine;
    REQUIRE(engine.initialize({.backend = audio::AudioBackend::Null}));
    register_clip_generators(engine);
    for (const char* clip : {"formant:grunt", "sfx2:hit", "modal:wood"}) {
        REQUIRE(engine.play_clip(clip));
        auto pcm = engine.render_pcm(9600);
        REQUIRE(pcm);
        f32 peak = 0.0f;
        for (const f32 v : pcm->samples) peak = (std::max)(peak, std::abs(v));
        INFO(clip);
        CHECK(peak > 0.01f);
    }
}

TEST_CASE("the sample cues compile and sound without the core texture pack", "[audio_gen][g3b]") {
    auto mixer = audio::Mixer::create(audio::default_mixer_desc(), 48000);
    REQUIRE(mixer);
    register_clip_generators(**mixer);
    u32 cues = 0;
    for (const auto& file : std::filesystem::directory_iterator(std::filesystem::path(YR_SAMPLES_DIR) / "audio" / "cues")) {
        auto desc = audio::load_cue_file(file.path());
        INFO(file.path().string() << (desc ? "" : ": " + desc.error().detail));
        REQUIRE(desc);
        const auto loaded = (*mixer)->load_cue(*desc);
        INFO((loaded ? "" : loaded.error().message + " " + loaded.error().detail));
        REQUIRE(loaded);
        auto pcm = audio::render_cue(**mixer, desc->name, {.position = Vec3(0, 0, -2)}, 0.6f);
        REQUIRE(pcm);
        CHECK(std::ranges::any_of(pcm->samples, [](f32 v) { return std::abs(v) > 0.05f; }));
        ++cues;
    }
    CHECK(cues == 4);
}
