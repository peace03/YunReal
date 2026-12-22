// Item 215 (Phase E5): WAV gate verdicts on synthetic signals and WAV I/O round trips.

#include "yunreal/audio_gen/generate.hpp"
#include "yunreal/audio_gen/wav_gate.hpp"

#include "test_temp.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace yr;
using namespace yr::audio_gen;

namespace {

audio::PcmSnapshot tone(f32 hz, f32 amp, f32 seconds, u32 rate = 48000) {
    audio::PcmSnapshot p{.sample_rate = rate, .channels = 1};
    const usize n = static_cast<usize>(seconds * static_cast<f32>(rate));
    p.samples.resize(n);
    for (usize i = 0; i < n; ++i) {
        p.samples[i] = amp * std::sin(2.0f * std::numbers::pi_v<f32> * hz * static_cast<f32>(i) / static_cast<f32>(rate));
    }
    return p;
}

bool has(const WavGateReport& r, const char* code) { return std::ranges::find(r.failures, code) != r.failures.end(); }

audio::PcmSnapshot quantize16(audio::PcmSnapshot p) {
    for (f32& s : p.samples) s = std::round(std::clamp(s, -1.0f, 1.0f) * 32767.0f) / 32767.0f;
    return p;
}

} // namespace

TEST_CASE("wav gate passes clean signals", "[audio_gen]") {
    const auto r = verify_pcm(tone(440.0f, 0.5f, 1.0f));
    CHECK(r.pass);
    CHECK(r.failures.empty());
    CHECK(std::abs(r.peak_dbfs - (-6.02f)) < 0.1f);
    CHECK(r.true_peak_dbtp < -5.5f);
    CHECK(r.loudness_lufs < -8.0f);
    CHECK(r.loudness_lufs > -15.0f);

    // Low-frequency 16-bit sine near full scale: equal neighbouring samples at the crest are not clipping.
    const auto low = verify_pcm(quantize16(tone(30.0f, 0.89f, 2.0f)));
    CHECK(low.flat_runs == 0);
    CHECK_FALSE(has(low, "clipped"));

    // White noise has big sample-to-sample jumps everywhere but no isolated clicks.
    audio::PcmSnapshot noise{.sample_rate = 48000, .channels = 1};
    u64 x = 12345;
    for (int i = 0; i < 48000; ++i) {
        x = x * 6364136223846793005ull + 1442695040888963407ull;
        noise.samples.push_back(0.6f * (static_cast<f32>((x >> 40) & 0xFFFF) / 32768.0f - 1.0f));
    }
    const auto n = verify_pcm(noise);
    CHECK(n.clicks == 0);
    CHECK(n.spectral_flatness > 0.5f);
    CHECK(verify_pcm(tone(880.0f, 0.5f, 0.5f), {.tonal = true}).spectral_flatness < 0.05f);
}

TEST_CASE("wav gate catches silence, clipping, over-level, DC and clicks", "[audio_gen]") {
    audio::PcmSnapshot silent = tone(440.0f, 0.5f, 1.0f);
    inject_fault(silent, "silence");
    CHECK(has(verify_pcm(silent), "silent"));

    audio::PcmSnapshot mostly = tone(440.0f, 0.5f, 2.0f);
    std::fill(mostly.samples.begin() + 4800, mostly.samples.end(), 0.0f);
    CHECK(has(verify_pcm(mostly), "mostly_silent"));

    audio::PcmSnapshot clipped = tone(440.0f, 0.5f, 1.0f);
    inject_fault(clipped, "clip");
    const auto c = verify_pcm(clipped);
    CHECK(has(c, "clipped"));
    CHECK(has(c, "overs"));
    // Turned down after clipping: no full-scale samples, the flat tops still show.
    for (f32& s : clipped.samples) s *= 0.5f;
    const auto c2 = verify_pcm(quantize16(clipped));
    CHECK(c2.overs == 0);
    CHECK(has(c2, "clipped"));

    audio::PcmSnapshot over = tone(440.0f, 0.5f, 1.0f);
    inject_fault(over, "over_level");
    const auto o = verify_pcm(over);
    CHECK(has(o, "over_level"));
    CHECK(o.true_peak_dbtp > 5.0f);

    audio::PcmSnapshot dc = tone(440.0f, 0.3f, 1.0f);
    for (f32& s : dc.samples) s += 0.2f;
    CHECK(has(verify_pcm(dc), "dc_offset"));

    audio::PcmSnapshot clicks = tone(200.0f, 0.2f, 1.0f);
    for (usize i : {9000u, 21000u, 33000u}) clicks.samples[i] += 0.9f;
    CHECK(has(verify_pcm(clicks), "clicks"));
}

TEST_CASE("wav read / write round trip keeps float over-level samples", "[audio_gen]") {
    const auto dir = yr::test::unique_temp_dir("audio_gen_wav");
    audio::PcmSnapshot p = tone(300.0f, 0.5f, 0.25f, 24000);
    p.samples[100] = 1.7f;
    REQUIRE(write_wav(dir / "f.wav", p, true));
    auto f = read_wav(dir / "f.wav");
    REQUIRE(f);
    CHECK(f->sample_rate == 24000);
    CHECK(f->samples.size() == p.samples.size());
    CHECK(f->samples[100] == 1.7f);
    REQUIRE(write_wav(dir / "i.wav", p, false));
    auto i = read_wav(dir / "i.wav");
    REQUIRE(i);
    CHECK(i->samples[100] > 0.9999f);
    CHECK(std::abs(i->samples[200] - p.samples[200]) < 1.0f / 16000.0f);
    CHECK_FALSE(read_wav(dir / "missing.wav"));
}

TEST_CASE("wav gate judges the loop seam only when asked", "[audio_gen]") {
    // 440 Hz for exactly 1 s ends one sample before a zero crossing: a clean loop.
    const auto clean = verify_pcm(tone(440.0f, 0.5f, 1.0f), {.loop = true});
    CHECK(clean.pass);
    CHECK(clean.seam_jump_ratio <= 1.0f);
    CHECK(clean.seam_level_db < 0.5f);

    // A quarter period more leaves the last sample at the crest: a step on every repeat.
    const auto step = tone(440.0f, 0.5f, 1.0f + 0.25f / 440.0f);
    CHECK(has(verify_pcm(step, {.loop = true}), "loop_seam"));
    CHECK_FALSE(has(verify_pcm(step), "loop_seam"));

    // Fading out at the end and starting at full level: no sample step, but a level step.
    auto faded = tone(440.0f, 0.5f, 2.0f);
    for (usize i = faded.samples.size() - 24000; i < faded.samples.size(); ++i) {
        faded.samples[i] *= static_cast<f32>(faded.samples.size() - i) / 24000.0f;
    }
    CHECK(has(verify_pcm(faded, {.loop = true}), "loop_seam"));
}
