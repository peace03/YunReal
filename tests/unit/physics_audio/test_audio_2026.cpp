// Item 175: async single pipeline + lazy handles, ray-traced acoustics in the engine and the
// Brown-Duda binaural output. Null backend + render_pcm only (headless).
#include "yunreal/audio/acoustics.hpp"
#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>

using namespace yr;
using namespace yr::audio;

namespace {

constexpr u32 kRate = 48000;

AudioEngine make_engine(AudioOptions opt = {}, u32 max_voices = 128) {
    AudioEngine e;
    AudioEngineDesc desc;
    desc.backend = AudioBackend::Null;
    desc.max_voices = max_voices;
    desc.options = opt;
    REQUIRE(e.initialize(desc).has_value());
    return e;
}

double rms_ch(const PcmSnapshot& p, u32 ch) {
    double acc = 0.0;
    const usize frames = p.samples.size() / p.channels;
    for (usize i = 0; i < frames; ++i) acc += static_cast<double>(p.samples[i * p.channels + ch]) * p.samples[i * p.channels + ch];
    return frames == 0 ? 0.0 : std::sqrt(acc / static_cast<double>(frames));
}

double rms(const PcmSnapshot& p) {
    return std::sqrt(0.5 * (rms_ch(p, 0) * rms_ch(p, 0) + rms_ch(p, 1) * rms_ch(p, 1)));
}

flecs::entity add_listener(ecs::World& w, ecs::AudioListener l = {}, Vec3 p = Vec3(0.0f)) {
    auto e = w.create_entity("listener");
    e.set<ecs::Transform>({.position = {p.x, p.y, p.z}});
    e.set<ecs::AudioListener>(l);
    return e;
}

flecs::entity add_source(ecs::World& w, const char* name, Vec3 p, std::string clip, f32 max_distance = 50.0f) {
    auto e = w.create_entity(name);
    e.set<ecs::Transform>({.position = {p.x, p.y, p.z}});
    e.set<ecs::AudioSource>({.clip = std::move(clip), .looping = true, .max_distance = max_distance});
    return e;
}

void add_box(ecs::World& w, const char* name, Vec3 c, Vec3 he) {
    auto e = w.create_entity(name);
    e.set<ecs::Transform>({.position = {c.x, c.y, c.z}});
    e.set<ecs::Collider>({.shape = "box", .half_extents = {he.x, he.y, he.z}});
}

/// Lag (samples) maximizing the L/R cross-correlation: > 0 means the right channel leads.
int lr_lag(const PcmSnapshot& p, int max_lag) {
    const usize frames = p.samples.size() / 2;
    double best = -1e30;
    int best_lag = 0;
    for (int lag = -max_lag; lag <= max_lag; ++lag) {
        double acc = 0.0;
        for (usize i = static_cast<usize>(max_lag); i + static_cast<usize>(max_lag) < frames; ++i) {
            acc += static_cast<double>(p.samples[i * 2]) * p.samples[static_cast<usize>(static_cast<i64>(i) - lag) * 2 + 1];
        }
        if (acc > best) {
            best = acc;
            best_lag = lag;
        }
    }
    return best_lag;
}

} // namespace

TEST_CASE("175 async pipeline renders the same mix as the synchronous path", "[audio][175][async]") {
    const auto run = [](bool async) {
        AudioEngine e = make_engine({.async_pipeline = async});
        ecs::World w;
        add_listener(w);
        add_source(w, "a", Vec3(-3, 0, -2), "tone:440");
        add_source(w, "b", Vec3(4, 0, -1), "tone:660");
        for (int i = 0; i < 5; ++i) REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        auto pcm = e.render_pcm(kRate / 4);
        REQUIRE(pcm.has_value());
        const AudioStats s = e.stats();
        CHECK(s.async_active == async);
        CHECK(s.active_voices == 2);
        return std::pair{rms_ch(*pcm, 0), rms_ch(*pcm, 1)};
    };
    const auto sync = run(false);
    const auto async = run(true);
    REQUIRE(sync.first > 0.01);
    CHECK(std::abs(async.first / sync.first - 1.0) < 0.02);
    CHECK(std::abs(async.second / sync.second - 1.0) < 0.02);
}

TEST_CASE("175 lazy handles: inaudible loops get no voice until the listener comes near", "[audio][175][async]") {
    AudioEngine e = make_engine({.async_pipeline = true});
    ecs::World w;
    auto listener = add_listener(w);
    add_source(w, "far", Vec3(0, 0, -100), "tone:300", 30.0f);
    add_source(w, "near", Vec3(0, 0, -5), "tone:500", 30.0f);
    for (int i = 0; i < 3; ++i) REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
    e.flush();
    AudioStats s = e.stats();
    CHECK(s.active_voices == 1);
    CHECK(s.virtual_sources == 1);

    listener.set<ecs::Transform>({.position = {0.0f, 0.0f, -80.0f}}); // far now audible, near not
    for (int i = 0; i < 3; ++i) REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
    e.flush();
    s = e.stats();
    CHECK(s.active_voices == 1);
    CHECK(s.virtual_sources == 1);
    CHECK(s.lazy_registrations >= 1);
    CHECK(s.lazy_releases >= 1);

    // Direct API in async mode returns a lazy handle at once; stop() resolves it later.
    const auto h = e.play_clip("tone:880", {.position = Vec3(0, 0, -81)});
    REQUIRE(h.has_value());
    e.flush();
    CHECK(e.stats().active_voices == 2);
    e.stop(*h);
    e.flush();
    CHECK(e.stats().active_voices == 1);
    (void)e.play_clip("missing_file.wav", {});
    e.flush();
    CHECK(e.stats().async_errors == 1);
}

TEST_CASE("175 async: 96 procedural sources keep the game thread cheap and mix faster than real time",
          "[audio][175][async][perf]") {
    AudioEngine e = make_engine({.async_pipeline = true}, 128);
    ecs::World w;
    add_listener(w);
    const char* presets[] = {"proc:wind", "proc:waterfall", "proc:rain", "proc:leaves", "proc:waves", "tone:220"};
    for (int i = 0; i < 96; ++i) {
        const f32 a = static_cast<f32>(i) * 0.37f;
        add_source(w, ("s" + std::to_string(i)).c_str(), Vec3(std::cos(a) * 12.0f, 0.0f, std::sin(a) * 12.0f),
                   presets[i % 6]);
    }
    std::vector<f32> block(480 * 2);
    f64 worst_block_ms = 0.0;
    for (int frame = 0; frame < 120; ++frame) {
        REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        const auto t0 = std::chrono::steady_clock::now();
        REQUIRE(e.render_into(block.data(), 480).has_value()); // device-style 10 ms block
        worst_block_ms = (std::max)(worst_block_ms,
                                    std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    e.flush();
    const AudioStats s = e.stats();
    INFO("main " << s.main_thread_ms << " ms (max " << s.main_thread_ms_max << "), apply " << s.apply_ms
                 << " ms, worst 10 ms block " << worst_block_ms << " ms, voices " << s.active_voices);
    CHECK(s.active_voices == 96);
    CHECK(s.procedural_voices == 80);
#ifdef NDEBUG
    CHECK(worst_block_ms < 10.0); // a 10 ms device period never under-runs
    CHECK(s.main_thread_ms < 0.1);
#endif
}

TEST_CASE("175 acoustics: a wall low-passes the direct path and diffraction keeps it audible",
          "[audio][175][acoustics]") {
    const auto run = [](bool wall, bool acoustics, const char* clip) {
        AudioEngine e = make_engine();
        ecs::World w;
        add_listener(w, {.acoustics = acoustics});
        add_source(w, "src", Vec3(0, 0, -8), clip);
        if (wall) add_box(w, "wall", Vec3(0, 0, -4), Vec3(3.0f, 2.0f, 0.2f));
        for (int i = 0; i < 10; ++i) REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        (void)e.render_pcm(4800);
        auto pcm = e.render_pcm(9600);
        REQUIRE(pcm.has_value());
        return std::pair{rms(*pcm), e.stats()};
    };
    const auto [open_hi, s0] = run(false, true, "tone:4000");
    const auto [wall_hi, s1] = run(true, true, "tone:4000");
    const auto [wall_lo, s2] = run(true, true, "tone:200");
    const auto [open_lo, s3] = run(false, true, "tone:200");
    const auto [off_hi, s4] = run(true, false, "tone:4000");
    INFO("4k open " << open_hi << " wall " << wall_hi << " | 200 open " << open_lo << " wall " << wall_lo);
    CHECK(s1.diffracted_voices == 1);
    CHECK(s1.acoustic_triangles == 12);
    CHECK(s0.occluded_voices == 0);
    CHECK(wall_hi < 0.3 * open_hi);           // high band shadowed
    CHECK(wall_lo > 0.12 * open_lo);          // low band bends around the edge (~ -15 dB)
    CHECK(wall_lo / open_lo > 2.0 * wall_hi / open_hi);
    CHECK(std::abs(off_hi / open_hi - 1.0) < 0.05); // acoustics off: the wall changes nothing
}

TEST_CASE("175 acoustics: an enclosed room gets geometric reverb and early reflections", "[audio][175][acoustics]") {
    const auto tail = [](bool room) {
        AudioEngine e = make_engine();
        ecs::World w;
        add_listener(w, {.acoustics = true, .acoustic_rays = 32});
        if (room) {
            add_box(w, "floor", Vec3(0, -2.2f, 0), Vec3(6, 0.2f, 5));
            add_box(w, "ceil", Vec3(0, 2.2f, 0), Vec3(6, 0.2f, 5));
            add_box(w, "w1", Vec3(-6.2f, 0, 0), Vec3(0.2f, 2.4f, 5));
            add_box(w, "w2", Vec3(6.2f, 0, 0), Vec3(0.2f, 2.4f, 5));
            add_box(w, "w3", Vec3(0, 0, -5.2f), Vec3(6, 2.4f, 0.2f));
            add_box(w, "w4", Vec3(0, 0, 5.2f), Vec3(6, 2.4f, 0.2f));
        }
        for (int i = 0; i < 30; ++i) REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        REQUIRE(e.play_tone(800.0f, 0.2f, {.position = Vec3(0, 0, -2)}).has_value());
        for (int i = 0; i < 40; ++i) REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        (void)e.render_pcm(kRate / 2);
        auto pcm = e.render_pcm(kRate / 2);
        REQUIRE(pcm.has_value());
        return std::pair{rms(*pcm), e.stats()};
    };
    const auto [inside, si] = tail(true);
    const auto [outside, so] = tail(false);
    INFO("tail inside " << inside << " outside " << outside << " rt60 " << si.acoustic_rt60_s << " enclosure "
                        << si.acoustic_enclosure << " taps " << si.early_reflection_taps);
    CHECK(si.acoustic_enclosure > 0.99f);
    CHECK(si.acoustic_rt60_s > 0.8f);
    CHECK(si.acoustic_rt60_s < 4.0f);
    CHECK(si.early_reflection_taps >= 4);
    CHECK(so.acoustic_enclosure == 0.0f);
    CHECK(inside > 1e-3);
    CHECK(inside > 20.0 * outside);
}

TEST_CASE("175 binaural: a source on the right leads and dominates the right ear", "[audio][175][hrtf]") {
    const auto render = [](bool binaural, Vec3 pos) {
        AudioEngine e = make_engine({.binaural = binaural});
        ecs::World w;
        add_listener(w);
        // Rain, not the waterfall: its rumble has almost no level difference and swings the ILD by 1 - 4 dB.
        add_source(w, "src", pos, "proc:rain?intensity=1");
        auto up = e.update(w, 1.0f / 60.0f);
        INFO((up ? std::string("ok") : up.error().message + " " + up.error().detail));
        REQUIRE(up.has_value());
        (void)e.render_pcm(4800);
        auto pcm = e.render_pcm(kRate / 2);
        REQUIRE(pcm.has_value());
        CHECK(e.stats().binaural_voices == (binaural ? 1u : 0u));
        return *pcm;
    };
    const PcmSnapshot right = render(true, Vec3(3, 0, 0));
    const PcmSnapshot front = render(true, Vec3(0, 0, -3));
    const double ild_right = 20.0 * std::log10(rms_ch(right, 1) / rms_ch(right, 0));
    const double ild_front = 20.0 * std::log10(rms_ch(front, 1) / rms_ch(front, 0));
    const int lag_right = lr_lag(right, 40);
    const int lag_front = lr_lag(front, 40);
    INFO("ILD right " << ild_right << " dB front " << ild_front << " dB, lag right " << lag_right << " front "
                      << lag_front);
    CHECK(ild_right > 3.0);
    CHECK(std::abs(ild_front) < 1.0);
    CHECK(lag_right >= 20); // ~0.5 ms interaural delay at 48 kHz
    CHECK(lag_right <= 34);
    CHECK(std::abs(lag_front) <= 2);
    // Mirror image: same loudness, mirrored ILD (the mono spatializer must not pan before the HRTF).
    const PcmSnapshot left = render(true, Vec3(-3, 0, 0));
    const auto power = [](const PcmSnapshot& p) { return rms_ch(p, 0) * rms_ch(p, 0) + rms_ch(p, 1) * rms_ch(p, 1); };
    CHECK(std::abs(10.0 * std::log10(power(left) / power(right))) < 1.0);
    CHECK(std::abs(20.0 * std::log10(rms_ch(left, 0) / rms_ch(left, 1)) - ild_right) < 1.0);
    // Stereo panning has no interaural delay.
    CHECK(std::abs(lr_lag(render(false, Vec3(3, 0, 0)), 40)) <= 1);
}

TEST_CASE("194 acoustics: a closed dynamic door blocks like a wall at its closed_transmission_db, an open one drops out",
          "[audio][194][acoustics]") {
    // door_angle < 0: no door at all.
    const auto run = [](f32 door_angle, f32 transmission_db) {
        AudioEngine e = make_engine();
        ecs::World w;
        add_listener(w, {.acoustics = true});
        add_source(w, "src", Vec3(0, 0, -8), "tone:4000");
        if (door_angle >= 0.0f) {
            auto d = w.create_entity("door");
            d.set<ecs::Transform>({.position = {0.0f, 0.0f, -4.0f}});
            d.set<ecs::Collider>({.shape = "box", .half_extents = {3.0f, 2.0f, 0.2f}});
            d.set<ecs::RigidBody>({.motion_type = "dynamic"});
            d.set<ecs::Interactable>(
                {.kind = "door", .closed_transmission_db = transmission_db, .value = door_angle});
        }
        for (int i = 0; i < 10; ++i) REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        (void)e.render_pcm(4800);
        auto pcm = e.render_pcm(9600);
        REQUIRE(pcm.has_value());
        return std::pair{rms(*pcm), e.stats()};
    };
    const auto [none, s0] = run(-1.0f, -35.0f);
    const auto [open, s1] = run(1.2f, -35.0f);
    const auto [closed, s2] = run(0.0f, -35.0f);
    const auto [thin, s3] = run(0.0f, -6.0f);
    INFO("none " << none << " open " << open << " closed -35 " << closed << " closed -6 " << thin);
    CHECK(s1.acoustic_triangles == 0); // open door: not part of the acoustic geometry
    CHECK(s2.acoustic_triangles == 12);
    CHECK(std::abs(open / none - 1.0) < 0.05);
    CHECK(closed < 0.3 * open);
    CHECK(thin > 1.5 * closed); // the door's own transmission is used, not the -30 dB default
}
