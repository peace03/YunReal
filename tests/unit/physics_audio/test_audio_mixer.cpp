// Phase G3-b: bus mixer, SoundCue, dynamic music, limiter, IAudioBackend. Headless and deterministic.
#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/audio/backend.hpp"
#include "yunreal/audio/loudness.hpp"
#include "yunreal/audio/mixer.hpp"
#include "yunreal/core/heap_stats.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <numbers>
#include <random>
#include <set>
#include <thread>

using namespace yr;
using namespace yr::audio;
using Catch::Approx;

namespace {

constexpr u32 kRate = 48000;
constexpr u32 kLatency = 88; // limiter: 1.5 ms look-ahead + 16 samples of detector

/// Mixer without limiter colouring unless a test wants it.
std::unique_ptr<Mixer> make_mixer(MixerDesc d = {}) {
    auto m = Mixer::create(d, kRate);
    REQUIRE(m.has_value());
    return std::move(*m);
}

void cue(Mixer& m, const std::string& json) {
    const auto r = m.load_cue_json(json);
    INFO((r ? std::string() : r.error().message + " " + r.error().detail));
    REQUIRE(r.has_value());
}

std::vector<f32> render(Mixer& m, u32 frames) {
    std::vector<f32> out(static_cast<usize>(frames) * 2);
    m.render(out.data(), frames);
    m.update();
    return out;
}

/// "click:" = one full-scale sample, "dc:" = a constant: exact timing and level probes.
void add_probes(Mixer& m) {
    m.set_loader("click", [](std::string_view, u32 rate) -> Result<PcmSnapshot> {
        PcmSnapshot p{.sample_rate = rate, .channels = 1, .samples = std::vector<f32>(64, 0.0f)};
        p.samples[0] = 0.5f;
        return p;
    });
    m.set_loader("dc", [](std::string_view clip, u32 rate) -> Result<PcmSnapshot> {
        return PcmSnapshot{.sample_rate = rate, .channels = 1, .samples = std::vector<f32>(rate, std::strtof(std::string(clip.substr(3)).c_str(), nullptr))};
    });
}

std::vector<u32> onsets(const std::vector<f32>& pcm, f32 threshold = 0.05f) {
    std::vector<u32> out;
    for (u32 i = 0; i < pcm.size() / 2; ++i) {
        if (std::abs(pcm[i * 2]) > threshold && (out.empty() || i - out.back() > 8)) out.push_back(i);
    }
    return out;
}

f64 goertzel(const std::vector<f32>& pcm, f64 hz, u32 from, u32 frames) {
    f64 re = 0.0, im = 0.0;
    for (u32 i = 0; i < frames; ++i) {
        const f64 a = 2.0 * std::numbers::pi * hz * i / kRate;
        const f64 w = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / frames);
        re += pcm[(from + i) * 2] * w * std::cos(a);
        im += pcm[(from + i) * 2] * w * std::sin(a);
    }
    return 4.0 * std::sqrt(re * re + im * im) / frames;
}

f32 max_step(const std::vector<f32>& pcm, u32 from = 1) {
    f32 d = 0.0f;
    for (usize i = from; i < pcm.size() / 2; ++i) d = (std::max)(d, std::abs(pcm[i * 2] - pcm[(i - 1) * 2]));
    return d;
}

// A platform back end plugs in through the engine description.
struct Capture final : IAudioBackend {
    RenderFn fn = nullptr;
    void* user = nullptr;
    static inline Capture* live = nullptr;
    Capture() { live = this; }
    ~Capture() override { live = nullptr; }
    const char* name() const noexcept override { return "capture"; }
    Result<void> open(const BackendDesc&, RenderFn f, void* u) override { fn = f; user = u; return {}; }
    void close() override { fn = nullptr; }
    Result<void> pump(f32*, u32) override { return {}; }
    BackendStats stats() const noexcept override { return {}; }
};

} // namespace

TEST_CASE("Backend: miniaudio 0.11.26 behind IAudioBackend", "[audio][g3b][backend]") {
    CHECK(std::string(miniaudio_version()) == "0.11.26");
    auto null = create_null_backend();
    std::array<f32, 8> out{};
    CHECK_FALSE(null->pump(out.data(), 4).has_value()); // closed
    u32 calls = 0;
    REQUIRE(null->open({}, [](void* u, f32* o, u32 n) { ++*static_cast<u32*>(u); std::fill_n(o, n * 2, 0.25f); }, &calls).has_value());
    REQUIRE(null->pump(out.data(), 4).has_value());
    CHECK(calls == 1);
    CHECK(out[7] == 0.25f);
    CHECK(null->stats().frames == 4);

    AudioEngine e;
    AudioEngineDesc d;
    d.backend_factory = [] { return std::make_unique<Capture>(); };
    REQUIRE(e.initialize(d).has_value());
    CHECK(std::string(e.backend_name()) == "capture");
    REQUIRE(e.play_tone(1000.0f, 1.0f, {.spatial = false}).has_value());
    std::vector<f32> pcm(4800 * 2);
    Capture::live->fn(Capture::live->user, pcm.data(), 4800);
    CHECK(goertzel(pcm, 1000.0, 0, 4800) > 0.3);
    e.shutdown();
    CHECK(Capture::live == nullptr);
}

TEST_CASE("Limiter: true peak stays under -1 dBTP on hostile material", "[audio][g3b][limiter]") {
    for (const u32 kind : {0u, 1u, 2u, 3u}) {
        auto m = make_mixer();
        m->set_loader("test", [kind](std::string_view, u32 rate) -> Result<PcmSnapshot> {
            PcmSnapshot p{.sample_rate = rate, .channels = 1, .samples = std::vector<f32>(rate * 2)};
            std::mt19937 rng(7);
            std::uniform_real_distribution<f32> noise(-1.0f, 1.0f);
            for (usize i = 0; i < p.samples.size(); ++i) {
                const f64 t = static_cast<f64>(i) / rate;
                switch (kind) {
                case 0: p.samples[i] = 4.0f * noise(rng); break;                                      // +12 dB noise
                case 1: p.samples[i] = 1.4f * static_cast<f32>(std::sin(2 * std::numbers::pi * rate / 4.0 * t + 0.785398)); break; // inter-sample peaks
                case 2: p.samples[i] = (i % 9600) < 200 ? 3.0f * noise(rng) : 0.02f * noise(rng); break; // bursts out of silence
                default: p.samples[i] = std::sin(2 * std::numbers::pi * 60.0 * t) > 0 ? 2.0f : -2.0f; break; // square
                }
            }
            return p;
        });
        cue(*m, R"({"name":"x","spatial":false,"root":{"type":"wave","clip":"test:"}})");
        REQUIRE(m->play("x").has_value());
        const auto pcm = render(*m, kRate * 2);
        const f32 peak_db = 20.0f * std::log10(true_peak(pcm, 2)); // BS.1770-4 meter (4x), what dBTP means
        const f32 fine_db = 20.0f * std::log10(true_peak(pcm, 2, 16, 64));
        INFO("material " << kind << " true peak " << peak_db << " dBTP, 16x meter " << fine_db);
        CHECK(peak_db <= -1.0f);
        // White noise has energy right up to Nyquist, where a short interpolator (ours and the
        // standard's) reads low: the finer meter finds up to 0.6 dB more.
        CHECK(fine_db <= (kind == 0 || kind == 2 ? -0.4f : -1.0f));
        CHECK(peak_db > -4.0f); // not crushed
        CHECK(m->stats().limiter_gain_db < -0.5f);
    }
    // Quiet material passes untouched (only delayed).
    auto m = make_mixer();
    add_probes(*m);
    cue(*m, R"({"name":"c","spatial":false,"root":{"type":"wave","clip":"click:"}})");
    REQUIRE(m->play("c").has_value());
    const auto pcm = render(*m, 1000);
    REQUIRE(onsets(pcm).size() == 1);
    CHECK(onsets(pcm)[0] == kLatency);
    CHECK(pcm[kLatency * 2] == Approx(0.5f).margin(1e-5));
}

TEST_CASE("Loudness: cue and music are normalised to their LUFS target", "[audio][g3b][loudness]") {
    auto m = make_mixer();
    cue(*m, R"({"name":"a","spatial":false,"root":{"type":"wave","clip":"tone:1000?s=3","lufs":-23}})");
    REQUIRE(m->play("a").has_value());
    CHECK(integrated_lufs(render(*m, kRate * 3), 2, kRate) == Approx(-23.0f).margin(0.3));
}

TEST_CASE("Ducking: dialogue and explosions pull the music down", "[audio][g3b][ducking]") {
    MixerDesc d;
    d.limiter.enabled = false;
    d.ducks = {{.trigger = "voice", .targets = {"bgm"}, .amount_db = -6.0f, .attack_ms = 10.0f, .release_ms = 400.0f, .hold_ms = 0.0f},
               {.trigger = "impulse", .targets = {"bgm"}, .amount_db = -8.0f, .attack_ms = 5.0f, .release_ms = 200.0f, .hold_ms = 0.0f}};
    auto m = make_mixer(d);
    cue(*m, R"({"name":"music","bus":"bgm","spatial":false,"root":{"type":"wave","clip":"tone:3000?s=20"}})");
    cue(*m, R"({"name":"line","bus":"voice","spatial":false,"root":{"type":"wave","clip":"tone:200?s=0.5"}})");
    cue(*m, R"({"name":"boom","spatial":false,"duck_impulse":true,"root":{"type":"wave","clip":"tone:60?s=0.2"}})");
    REQUIRE(m->play("music").has_value());
    const auto level = [&](u32 frames) { (void)render(*m, frames); return m->stats().duck_db[1]; };
    CHECK(level(kRate / 2) == 0.0f);
    REQUIRE(m->play("line").has_value());
    // 90 % after one attack time (10 ms = 3.75 blocks), fully down later.
    (void)level(480);
    CHECK(level(128) <= -0.88f * 6.0f);
    CHECK(level(9600) == Approx(-6.0f).margin(0.05));
    (void)level(static_cast<u32>(kRate * 0.5) - 480 - 128 - 9600 + 256); // the line ends
    const f32 at_end = m->stats().duck_db[1];
    CHECK(at_end < -5.5f);
    const f32 half = level(kRate / 5);  // 200 ms: about 68 % recovered
    CHECK(half == Approx(-6.0f * std::pow(0.1f, 0.5f)).margin(0.4));
    CHECK(level(kRate / 5) == Approx(-0.6f).margin(0.2)); // 400 ms: 90 %
    CHECK(level(kRate * 2) > -0.02f);

    // Both rules at once: the deeper one wins, they do not add up.
    REQUIRE(m->play("line").has_value());
    (void)level(4800);
    REQUIRE(m->play("boom").has_value());
    f32 deepest = 0.0f;
    for (int i = 0; i < 40; ++i) deepest = (std::min)(deepest, level(128));
    CHECK(deepest <= -5.99f);
    CHECK(deepest >= -8.01f);
}

TEST_CASE("Snapshots: explore / tension / pause interpolate gain and low-pass", "[audio][g3b][snapshot]") {
    auto m = make_mixer(default_mixer_desc());
    cue(*m, R"({"name":"lo","bus":"bgm","spatial":false,"root":{"type":"wave","clip":"tone:200?s=30"}})");
    cue(*m, R"({"name":"hi","bus":"bgm","spatial":false,"root":{"type":"wave","clip":"tone:6000?s=30"}})");
    REQUIRE(m->play("lo", {.volume = 0.4f}).has_value());
    REQUIRE(m->play("hi", {.volume = 0.4f}).has_value());
    const auto open = render(*m, kRate);
    CHECK_FALSE(m->set_snapshot("nope").has_value());
    REQUIRE(m->set_snapshot("pause", 0.25f).has_value());
    const auto fade = render(*m, kRate / 4);
    const auto closed = render(*m, kRate);
    const f64 lo0 = goertzel(open, 200, 24000, 9600), hi0 = goertzel(open, 6000, 24000, 9600);
    const f64 lo1 = goertzel(closed, 200, 24000, 9600), hi1 = goertzel(closed, 6000, 24000, 9600);
    CHECK(20 * std::log10(lo1 / lo0) == Approx(-4.0).margin(0.4)); // the -4 dB of the snapshot
    CHECK(20 * std::log10(hi1 / hi0) < -30.0);                     // and its 900 Hz low-pass
    const f64 mid = goertzel(fade, 6000, 4800, 2400);
    CHECK(mid < hi0);
    CHECK(mid > hi1);
    CHECK(max_step(fade) <= max_step(open) * 1.1f); // no zipper / click
    REQUIRE(m->set_snapshot("explore", 0.1f).has_value());
    (void)render(*m, kRate / 2);
    CHECK(goertzel(render(*m, kRate / 2), 6000, 0, 9600) == Approx(hi0).epsilon(0.02));
}

TEST_CASE("SoundCue: random never repeats the last N, weights hold", "[audio][g3b][cue]") {
    auto m = make_mixer();
    cue(*m, R"({"name":"steps","spatial":false,"root":{"type":"random","no_repeat":2,"children":[
        {"type":"wave","clip":"tone:500?s=0.02","weight":1},{"type":"wave","clip":"tone:1000?s=0.02","weight":1},
        {"type":"wave","clip":"tone:2000?s=0.02","weight":1},{"type":"wave","clip":"tone:4000?s=0.02","weight":3}]}})");
    std::vector<u32> picks;
    for (int i = 0; i < 300; ++i) {
        REQUIRE(m->play("steps").has_value());
        const auto pcm = render(*m, 1536);
        u32 best = 0;
        f64 top = 0.0;
        for (u32 k = 0; k < 4; ++k) {
            const f64 a = goertzel(pcm, 500.0 * (1u << k), kLatency, 960);
            if (a > top) { top = a; best = k; }
        }
        picks.push_back(best);
    }
    std::array<u32, 4> count{};
    for (usize i = 0; i < picks.size(); ++i) {
        ++count[picks[i]];
        if (i >= 1) CHECK(picks[i] != picks[i - 1]);
        if (i >= 2) CHECK(picks[i] != picks[i - 2]);
    }
    for (const u32 c : count) CHECK(c > 30);
    CHECK(count[3] > count[0]); // the heavy one is picked more often
}

TEST_CASE("SoundCue: switch, blend, sequence and sample-accurate jitter", "[audio][g3b][cue]") {
    auto m = make_mixer({.groups = {{.name = "free", .max_voices = 56, .cooldown_ms = 0.0f}}});
    add_probes(*m);
    SECTION("switch by material") {
        cue(*m, R"({"name":"hit","group":"free","spatial":false,"root":{"type":"switch","param":"material","children":[
            {"type":"wave","clip":"tone:500?s=0.1","when":"wood"},{"type":"wave","clip":"tone:4000?s=0.1","when":"metal"},{"type":"wave","clip":"tone:1500?s=0.1"}]}})");
        const auto tone = [&](const CuePlayParams& p) {
            REQUIRE(m->play("hit", p).has_value());
            const auto pcm = render(*m, 9600);
            f64 top = 0.0, hz = 0.0;
            for (const f64 f : {500.0, 1500.0, 4000.0}) {
                if (const f64 a = goertzel(pcm, f, 480, 3840); a > top) { top = a; hz = f; }
            }
            return hz;
        };
        CHECK(tone({}) == 1500.0);
        CHECK(tone({.switches = {{"material", "metal"}}}) == 4000.0);
        m->set_state("material", "wood"); // global state
        CHECK(tone({}) == 500.0);
        CHECK(tone({.switches = {{"material", "metal"}}}) == 4000.0); // per sound wins
        REQUIRE(m->play_clip("cue:hit?material=metal&volume=0.5").has_value());
        CHECK(goertzel(render(*m, 9600), 4000, 480, 3840) == Approx(0.25).epsilon(0.05));
    }
    SECTION("blend by impact speed: equal power, smoothed") {
        cue(*m, R"({"name":"imp","group":"free","spatial":false,"params":[{"name":"speed","value":0,"smoothing_ms":20}],"root":{"type":"blend","param":"speed","children":[
            {"type":"wave","clip":"tone:500","loop":true,"range":[0,0,2,6]},{"type":"wave","clip":"tone:4000","loop":true,"range":[2,6,20,20]}]}})");
        const auto id = m->play("imp", {.params = {{"speed", 1.0f}}});
        REQUIRE(id.has_value());
        const auto soft = render(*m, 24000);
        CHECK(goertzel(soft, 500, 12000, 9600) == Approx(0.5).epsilon(0.03));
        CHECK(goertzel(soft, 4000, 12000, 9600) < 0.005);
        m->set_param(*id, "speed", 4.0f);
        const auto mid = render(*m, 24000);
        CHECK(goertzel(mid, 500, 12000, 9600) == Approx(0.3536).epsilon(0.04));
        CHECK(goertzel(mid, 4000, 12000, 9600) == Approx(0.3536).epsilon(0.04));
        m->set_param(*id, "speed", 12.0f);
        CHECK(goertzel(render(*m, 24000), 4000, 12000, 9600) == Approx(0.5).epsilon(0.03));
    }
    SECTION("sequence and layer delays land on exact samples") {
        cue(*m, R"({"name":"gun","group":"free","spatial":false,"root":{"type":"sequence","children":[
            {"type":"wave","clip":"click:"},{"type":"wave","clip":"click:","delay_ms":310.5},{"type":"wave","clip":"click:","delay_ms":2,"after_end":true}]}})");
        (void)render(*m, 77); // plays start on block borders whatever the call size
        REQUIRE(m->play("gun").has_value());
        const auto at = onsets(render(*m, 24000));
        REQUIRE(at.size() == 3);
        CHECK(at[1] - at[0] == 14904);           // 310.5 ms
        CHECK(at[2] - at[1] == 64 + 96);         // clip end + 2 ms
    }
    SECTION("jitter 0.3 .. 3 ms, different every play, reproducible by seed") {
        cue(*m, R"({"name":"j","group":"free","spatial":false,"root":{"type":"wave","clip":"click:","jitter_ms":[0.3,3.0],"volume_jitter_db":2,"pitch_jitter_st":3}})");
        std::set<u32> seen;
        for (u32 i = 0; i < 60; ++i) {
            REQUIRE(m->play("j", {.seed = i + 1}).has_value());
            const auto at = onsets(render(*m, 1280), 0.02f);
            REQUIRE(at.size() == 1);
            const u32 d = at[0] - kLatency;
            CHECK(d >= 14);
            CHECK(d <= 145);
            seen.insert(d);
        }
        CHECK(seen.size() > 30);
        const auto once = [&] { REQUIRE(m->play("j", {.seed = 9}).has_value()); return render(*m, 1280); };
        CHECK(once() == once());
    }
}

TEST_CASE("Band split: core and tail lose the low end only while a sub layer plays", "[audio][g3b][cue]") {
    auto m = make_mixer({.groups = {{.name = "g", .max_voices = 8, .cooldown_ms = 0.0f}}});
    const std::string body = R"({"type":"wave","clip":"tone:50?s=1","role":"core"})";
    cue(*m, R"({"name":"plain","group":"g","spatial":false,"root":)" + body + "}");
    cue(*m, R"({"name":"split","group":"g","spatial":false,"crossover_hz":100,"root":{"type":"layer","children":[)" + body +
                R"(,{"type":"wave","clip":"tone:30?s=1","role":"sub"}]}})");
    REQUIRE(m->play("plain").has_value());
    const f64 full = goertzel(render(*m, kRate + 4800), 50, 9600, 28800);
    REQUIRE(m->play("split").has_value());
    const f64 cut = goertzel(render(*m, kRate + 4800), 50, 9600, 28800);
    CHECK(full == Approx(0.5).epsilon(0.02));
    CHECK(20 * std::log10(cut / full) == Approx(-12.3).margin(1.0)); // 2nd order, one octave below 100 Hz
}

TEST_CASE("Envelope: attack, hold and decay are baked into the wave", "[audio][g3b][cue]") {
    auto m = make_mixer({.groups = {{.name = "g", .max_voices = 8, .cooldown_ms = 0.0f}}});
    cue(*m, R"({"name":"e","group":"g","spatial":false,"root":{"clip":"tone:1000?s=1","envelope_ms":[10,90,600]}})");
    REQUIRE(m->play("e").has_value());
    const auto pcm = render(*m, kRate);
    const auto level = [&](u32 from) { return goertzel(pcm, 1000, from, 960); };
    const f64 held = level(3000); // 62 ms
    CHECK(held == Approx(0.5).epsilon(0.05));
    CHECK(20 * std::log10(level(19200 - 480) / held) == Approx(-30.0).margin(1.5)); // 400 ms: half of the decay
    CHECK(level(36000) < 1e-4);                                                     // over after 700 ms
    CHECK_FALSE(m->load_cue_json(R"({"name":"x","root":{"clip":"tone:100","loop":true,"envelope_ms":[0,0,100]}})").has_value());
    CHECK_FALSE(m->load_cue_json(R"({"name":"x","root":{"clip":"tone:100","envelope_ms":[-1,0,100]}})").has_value());
}

TEST_CASE("Voices: group cap, cooldown, stealing by priority and loudness, virtual loops", "[audio][g3b][voices]") {
    MixerDesc d;
    d.groups = {{.name = "shots", .max_voices = 4, .cooldown_ms = 0.0f}, {.name = "cool", .max_voices = 8, .cooldown_ms = 50.0f}};
    auto m = make_mixer(d);
    cue(*m, R"({"name":"lo","group":"shots","priority":10,"root":{"type":"wave","clip":"tone:300?s=5"}})");
    cue(*m, R"({"name":"hi","group":"shots","priority":90,"root":{"type":"wave","clip":"tone:600?s=5"}})");
    cue(*m, R"({"name":"cd","group":"cool","spatial":false,"root":{"type":"wave","clip":"tone:300?s=1"}})");
    cue(*m, R"({"name":"wind","group":"amb","bus":"ambient","max_distance":20,"root":{"type":"wave","clip":"tone:300","loop":true}})");
    SECTION("cap and stealing") {
        std::vector<CueInstanceId> ids;
        for (int i = 0; i < 4; ++i) ids.push_back(*m->play("lo", {.position = Vec3(0, 0, -2.0f - i)}));
        (void)render(*m, 1024);
        CHECK(m->stats().active_instances == 4);
        ids.push_back(*m->play("lo", {.position = Vec3(0, 0, -1.5f)})); // louder than the farthest: takes its place
        (void)render(*m, 1024);
        CHECK(m->stats().active_instances == 4);
        CHECK(m->stats().stolen == 1);
        CHECK_FALSE(m->playing(ids[3]));
        ids.push_back(*m->play("lo", {.position = Vec3(0, 0, -30.0f)})); // quieter than everything: rejected
        (void)render(*m, 1024);
        CHECK(m->stats().rejected == 1);
        CHECK_FALSE(m->playing(ids.back()));
        const auto hi = *m->play("hi", {.position = Vec3(0, 0, -30.0f)}); // priority beats loudness
        (void)render(*m, 1024);
        CHECK(m->playing(hi));
        CHECK(m->stats().stolen == 2);
    }
    SECTION("cooldown") {
        for (int i = 0; i < 10; ++i) {
            REQUIRE(m->play("cd").has_value());
            (void)render(*m, 960); // every 20 ms
        }
        CHECK(m->stats().plays == 4); // 0, 60, 120, 180 ms
        CHECK(m->stats().cooldown_drops == 6);
    }
    SECTION("virtual voices") {
        const auto id = *m->play("wind", {.position = Vec3(0, 0, -100.0f)});
        (void)render(*m, 4800);
        CHECK(m->stats().virtual_voices == 1);
        CHECK(m->stats().active_voices == 0);
        CHECK(m->playing(id));
        m->set_position(id, Vec3(0, 0, -2.0f));
        const auto back = render(*m, 9600);
        CHECK(m->stats().virtual_voices == 0);
        CHECK(m->stats().active_voices == 1);
        CHECK(goertzel(back, 300, 4800, 4800) > 0.1);
        CHECK(max_step(back) < 0.05f); // comes back without a click
    }
}

TEST_CASE("Micro fades: stop, steal and music jumps make no click", "[audio][g3b][voices]") {
    auto m = make_mixer();
    cue(*m, R"({"name":"t","spatial":false,"root":{"type":"wave","clip":"tone:100?s=10"}})");
    const auto id = *m->play("t");
    const f32 normal = max_step(render(*m, kRate / 2));
    (void)render(*m, 60); // somewhere inside a cycle
    m->stop(id);
    const auto tail = render(*m, 2048);
    CHECK(max_step(tail) < normal * 1.6f); // 0.5 amplitude over 144 frames adds at most 0.0035 per sample
    CHECK(std::abs(tail[1500]) < 1e-4f);
    CHECK_FALSE(m->playing(id));
}

TEST_CASE("Hot swap: a playing sound keeps its recipe, the next one uses the new", "[audio][g3b][hotswap]") {
    auto m = make_mixer({.groups = {{.name = "g", .max_voices = 8, .cooldown_ms = 0.0f}}});
    cue(*m, R"({"name":"c","group":"g","spatial":false,"root":{"type":"wave","clip":"tone:500?s=2"}})");
    REQUIRE(m->play("c").has_value());
    (void)render(*m, 4800);
    cue(*m, R"({"name":"c","group":"g","spatial":false,"root":{"type":"wave","clip":"tone:3000?s=2"}})");
    const auto still = render(*m, 24000);
    CHECK(goertzel(still, 500, 4800, 9600) > 0.45);
    CHECK(goertzel(still, 3000, 4800, 9600) < 0.001);
    CHECK(m->stats().retired == 1); // kept for the playing voice
    REQUIRE(m->play("c").has_value());
    CHECK(goertzel(render(*m, 24000), 3000, 4800, 9600) > 0.4); // both at once: the limiter works a little
    (void)render(*m, kRate * 2);
    (void)render(*m, 128);
    CHECK(m->stats().retired == 0); // freed on the game thread
    CHECK_FALSE(m->load_cue_json(R"({"name":"c","root":{"type":"wave","clip":"nofile.wav"}})").has_value());
    REQUIRE(m->play("c").has_value()); // a broken edit leaves the running version alone
    CHECK(goertzel(render(*m, 24000), 3000, 4800, 9600) > 0.45);
}

TEST_CASE("Music: bar-accurate horizontal jumps and vertical stems", "[audio][g3b][music]") {
    auto m = make_mixer();
    // 120 bpm, 4/4: a bar is 96000 frames. Sections: a = 1000 Hz, b = 3000 Hz; stem 2 = 500 Hz above intensity 0.6.
    MusicDesc d;
    d.name = "track";
    d.target_lufs = 0.0f;
    d.stems = {{.name = "base", .param = ""}, {.name = "drums", .range = {0.5f, 0.7f, 1.0f, 1.0f}, .fade_s = 0.05f}};
    d.segments = {{.name = "a", .bars = 2, .clips = {"tone:1000?s=4", "tone:500?s=4"}}, {.name = "b", .bars = 2, .clips = {"tone:3000?s=4", ""}, .next = "a"}};
    d.transitions = {{.quantize = "bar", .fade_ms = 5.0f}};
    REQUIRE(m->load_music(d).has_value());
    REQUIRE(m->play_music("track", 0.0f).has_value());
    const auto first = render(*m, 48000);
    CHECK(goertzel(first, 1000, 9600, 9600) > 0.45);
    CHECK(goertzel(first, 500, 9600, 9600) < 0.001); // intensity 0
    m->set_rtpc("intensity", 1.0f);
    CHECK(goertzel(render(*m, 24000), 500, 14400, 9600) > 0.45);
    REQUIRE(m->music_goto("b").has_value()); // at 1.5 s: waits for the bar at 2.0 s
    const auto pcm = render(*m, 48000);      // 1.5 s .. 2.5 s
    CHECK(goertzel(pcm, 3000, 0, 23000) < 0.001);
    CHECK(goertzel(pcm, 3000, 24000 + 400, 9600) > 0.45);
    // First sample of the new section: 24000 + limiter latency (5 ms fade, so look for its onset).
    u32 onset = 0;
    for (u32 i = 22000; i < 26000 && onset == 0; ++i) {
        // 3 kHz has a 16 sample period; the 1 kHz / 500 Hz parts are removed by a 96 sample comb.
        if (std::abs(pcm[i * 2] - pcm[(i - 96) * 2]) > 0.004f) onset = i;
    }
    CHECK(onset >= 24000 + kLatency);
    CHECK(onset <= 24000 + kLatency + 24);
    CHECK(m->stats().music_segment == "b");
    // b lasts two bars and continues with a by itself.
    (void)render(*m, 192000);
    CHECK(m->stats().music_segment == "a");
    CHECK_FALSE(m->music_goto("zzz").has_value());
}

TEST_CASE("Render thread allocates nothing and drops no command under load", "[audio][g3b][realtime]") {
    auto m = make_mixer(default_mixer_desc());
    cue(*m, R"({"name":"boom","group":"explosion","duck_impulse":true,"root":{"type":"layer","children":[
        {"type":"wave","clip":"tone:45?s=0.4","role":"sub"},{"type":"random","no_repeat":2,"children":[
          {"type":"wave","clip":"tone:300?s=0.5","role":"core","pitch_jitter_st":2},{"type":"wave","clip":"tone:350?s=0.5","role":"core"},{"type":"wave","clip":"tone:410?s=0.5","role":"core"}]},
        {"type":"wave","clip":"tone:900?s=1","role":"tail","jitter_ms":[0.3,3],"lowpass_hz":3000}]}})");
    cue(*m, R"({"name":"step","group":"footstep","root":{"type":"wave","clip":"tone:200?s=0.1","volume_jitter_db":2}})");
    cue(*m, R"({"name":"amb","bus":"ambient","group":"ambience","root":{"type":"wave","clip":"tone:150","loop":true}})");
    for (int i = 0; i < 6; ++i) REQUIRE(m->play("amb", {.position = Vec3(i * 15.0f, 0, 0)}).has_value());
    m->set_listener(Vec3(0), Vec3(0, 0, -1), Vec3(0, 1, 0), true);

    std::atomic<bool> stop{false};
    std::atomic<u64> blocks{0}, allocations{0};
    std::atomic<f32> worst_ms{0.0f};
    std::atomic<bool> finite{true};
    std::thread audio([&] {
        std::vector<f32> buf(480 * 2);
        while (!stop) {
            const auto t0 = std::chrono::steady_clock::now();
            m->render(buf.data(), 480);
            const f32 ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (ms > worst_ms) worst_ms = ms;
            for (const f32 v : buf) if (!std::isfinite(v) || std::abs(v) > 0.8913f) finite = false;
            ++blocks;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    u32 n = 0;
    while (std::chrono::steady_clock::now() < end) {
        (void)m->play(n % 5 == 0 ? "boom" : "step", {.position = Vec3(static_cast<f32>(n % 7) - 3.0f, 0, -4.0f)});
        if (n % 40 == 0) cue(*m, R"({"name":"step","group":"footstep","root":{"type":"wave","clip":"tone:220?s=0.1"}})"); // hot swap under load
        m->set_rtpc("intensity", static_cast<f32>(n % 10) * 0.1f);
        m->update();
        ++n;
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
    stop = true;
    audio.join();
    CHECK(finite);
    CHECK(m->stats().ring_drops == 0);
    CHECK(blocks > 50);
    INFO("worst render " << worst_ms.load() << " ms per 10 ms");

    if (core::heap_tracking_installed()) { // single-threaded, so every counted allocation is the renderer's
        std::vector<f32> buf(4800 * 2);
        REQUIRE(m->play("boom").has_value());
        core::set_heap_tracking_enabled(true);
        const u64 before = core::heap_counters().allocations;
        m->render(buf.data(), 4800);
        const u64 after = core::heap_counters().allocations;
        core::set_heap_tracking_enabled(false);
        CHECK(after == before);
    }
}

TEST_CASE("Engine: mixer is off by default, cue: clips and legacy voices share the buses", "[audio][g3b][engine]") {
    const auto dir = std::filesystem::temp_directory_path() / std::format("yr_g3b_{}", std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::create_directories(dir);
    const auto write = [&](const char* name, const char* json) { std::ofstream(dir / name, std::ios::binary) << json; };
    write("beep.cue.json", R"({"name":"beep","root":{"type":"wave","clip":"tone:2000?s=5"}})");
    write("line.cue.json", R"({"name":"line","bus":"voice","spatial":false,"root":{"type":"wave","clip":"tone:250?s=1"}})");
    AudioEngineDesc d;
    d.backend = AudioBackend::Null;
    AudioEngine e;
    REQUIRE(e.initialize(d).has_value());
    CHECK(e.mixer() == nullptr);
    e.set_clip_resolver([dir](std::string_view clip) { return dir / clip; });

    ecs::World w;
    auto l = w.create_entity("listener");
    l.set<ecs::Transform>({});
    l.set<ecs::AudioListener>({});
    auto s = w.create_entity("s");
    s.set<ecs::Transform>({.position = {0.0f, 0.0f, -2.0f}});
    s.set<ecs::AudioSource>({.clip = "tone:1000", .looping = true, .bus = "bgm"});
    REQUIRE(e.update(w, 0.016f).has_value());
    const auto off = e.render_pcm(24000);
    CHECK(e.mixer() == nullptr); // nothing asked for it

    // The same scene with the mixer on: same level (limiter idle), routed through the BGM bus.
    REQUIRE(e.enable_mixer().has_value());
    REQUIRE(e.update(w, 0.016f).has_value());
    (void)e.render_pcm(4800);
    const auto on = e.render_pcm(24000);
    const f64 a_off = goertzel(off->samples, 1000, 4800, 9600), a_on = goertzel(on->samples, 1000, 4800, 9600);
    CHECK(a_on == Approx(a_off).epsilon(0.01));
    CHECK(e.mixer()->stats().bus_db[1] > -40.0f);

    // ECS cue source + dialogue ducking of the legacy voice.
    auto c = w.create_entity("c");
    c.set<ecs::Transform>({.position = {1.0f, 0.0f, -1.0f}});
    c.set<ecs::AudioSource>({.clip = "cue:beep.cue.json"});
    REQUIRE(e.update(w, 0.016f).has_value());
    CHECK(e.loaded_cue_files().size() == 1);
    CHECK(goertzel(e.render_pcm(24000)->samples, 2000, 4800, 9600) > 0.05);
    e.set_ecs_voice_playing(c.id(), false);
    (void)e.render_pcm(4800);
    CHECK(goertzel(e.render_pcm(9600)->samples, 2000, 0, 9600) < 1e-3);
    const auto line = e.play_clip("cue:line.cue.json", {});
    REQUIRE(line.has_value());
    (void)e.render_pcm(12000);
    CHECK(e.mixer()->stats().duck_db[1] == Approx(-6.0f).margin(0.1));
    CHECK(20 * std::log10(goertzel(e.render_pcm(24000)->samples, 1000, 4800, 9600) / a_on) == Approx(-6.0).margin(0.3));
    e.stop(*line);

    // Legacy stop() fades with the mixer on: no click.
    const auto v = e.play_tone(100.0f, 5.0f, {.spatial = false});
    REQUIRE(v.has_value());
    (void)w.raw().entity("s").destruct();
    REQUIRE(e.update(w, 0.016f).has_value());
    (void)e.render_pcm(48000 + 60);
    e.stop(*v);
    REQUIRE(e.update(w, 0.016f).has_value());
    const auto tail = e.render_pcm(2400);
    CHECK(max_step(tail->samples) < 0.012f);
    CHECK(std::abs(tail->samples[4000]) < 1e-4f);
    CHECK_FALSE(e.play_clip("cue:missing.cue.json", {}).has_value());
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Engine: cue occlusion follows walls with acoustics on (async too)", "[audio][g3b][engine]") {
    for (const bool async : {false, true}) {
        AudioEngineDesc d;
        d.backend = AudioBackend::Null;
        d.options = {.async_pipeline = async, .acoustics = true, .mixer = true};
        AudioEngine e;
        REQUIRE(e.initialize(d).has_value());
        REQUIRE(e.mixer() != nullptr);
        cue(*e.mixer(), R"({"name":"hum","root":{"type":"wave","clip":"tone:4000","loop":true}})");
        ecs::World w;
        auto l = w.create_entity("listener");
        l.set<ecs::Transform>({});
        l.set<ecs::AudioListener>({});
        REQUIRE(e.play_clip("cue:hum", {.position = Vec3(0, 0, -6)}).has_value());
        const auto level = [&] {
            for (int i = 0; i < 40; ++i) {
                REQUIRE(e.update(w, 0.016f).has_value());
                (void)e.render_pcm(768);
            }
            return goertzel(e.render_pcm(9600)->samples, 4000, 0, 9600);
        };
        const f64 open = level();
        auto wall = w.create_entity("wall");
        wall.set<ecs::Transform>({.position = {0, 0, -3}});
        wall.set<ecs::Collider>({.shape = "box", .half_extents = {30, 30, 0.2f}});
        const f64 blocked = level();
        INFO("async " << async << " open " << open << " blocked " << blocked);
        CHECK(open > 0.02);
        CHECK(blocked < open * 0.3);
    }
}
