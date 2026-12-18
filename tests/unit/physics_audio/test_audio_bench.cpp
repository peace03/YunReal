// Item 175 benchmark (hidden: run with "[bench175]"). Writes JSON to $YR_AUDIO_BENCH_OUT
// (default audio_bench_175.json): game-thread update() cost sync vs async for 16-256 sources,
// and a real-time paced "device" thread (10 ms blocks) counting deadline misses (xruns) while
// the game thread updates at 60 Hz with acoustics + binaural on.
#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace yr;
using namespace yr::audio;
using Clock = std::chrono::steady_clock;

namespace {

struct Dist {
    double mean = 0.0, p50 = 0.0, p99 = 0.0, max = 0.0;
};

Dist dist(std::vector<double> v) {
    Dist d;
    if (v.empty()) return d;
    std::ranges::sort(v);
    for (const double x : v) d.mean += x;
    d.mean /= static_cast<double>(v.size());
    d.p50 = v[v.size() / 2];
    d.p99 = v[std::min(v.size() - 1, v.size() * 99 / 100)];
    d.max = v.back();
    return d;
}

std::string json(const Dist& d) {
    char buf[160];
    std::snprintf(buf, sizeof(buf), "{\"mean\":%.4f,\"p50\":%.4f,\"p99\":%.4f,\"max\":%.4f}", d.mean, d.p50, d.p99, d.max);
    return buf;
}

flecs::entity build_scene(ecs::World& w, int n, bool acoustics, bool binaural, bool async) {
    auto l = w.create_entity("listener");
    l.set<ecs::Transform>({});
    l.set<ecs::AudioListener>({.async_pipeline = async, .acoustics = acoustics, .binaural = binaural, .acoustic_rays = 16});
    const char* clips[] = {"proc:wind", "proc:waterfall", "proc:rain", "proc:leaves", "proc:waves", "tone:220",
                           "proc:footsteps", "tone:440"};
    for (int i = 0; i < n; ++i) {
        const f32 a = static_cast<f32>(i) * 2.39996f;
        const f32 r = 6.0f + 54.0f * static_cast<f32>(i % 10) / 10.0f; // some beyond max_distance 50
        auto e = w.create_entity(("s" + std::to_string(i)).c_str());
        e.set<ecs::Transform>({.position = {std::cos(a) * r, 0.0f, std::sin(a) * r}});
        e.set<ecs::AudioSource>({.clip = clips[i % 8], .volume = 0.2f, .looping = true, .max_distance = 50.0f});
    }
    if (acoustics) { // a hut and a few rocks
        const f32 boxes[][6] = {{0, -0.5f, 0, 40, 0.5f, 40}, {10, 1.5f, 0, 0.2f, 1.5f, 4}, {14, 1.5f, 0, 0.2f, 1.5f, 4},
                                {12, 1.5f, -4, 2, 1.5f, 0.2f}, {12, 3.2f, 0, 2.4f, 0.2f, 4.4f}, {-8, 1, 6, 2, 1, 2},
                                {5, 1, -12, 3, 2, 1}, {-15, 2, -5, 1, 2, 6}};
        int k = 0;
        for (const auto& b : boxes) {
            auto e = w.create_entity(("box" + std::to_string(k++)).c_str());
            e.set<ecs::Transform>({.position = {b[0], b[1], b[2]}});
            e.set<ecs::Collider>({.shape = "box", .half_extents = {b[3], b[4], b[5]}});
        }
    }
    return l;
}

std::string bench_main_thread(int n, bool async) {
    AudioEngine e;
    REQUIRE(e.initialize({.backend = AudioBackend::Null, .max_voices = 512}).has_value());
    ecs::World w;
    build_scene(w, n, false, false, async);
    std::vector<double> ms;
    std::vector<f32> block(480 * 2);
    for (int f = 0; f < 360; ++f) {
        const auto t0 = Clock::now();
        REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        const double dt = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        if (f >= 60) ms.push_back(dt); // skip registration frames
        if (f % 3 == 0) (void)e.render_into(block.data(), 480);
    }
    e.flush();
    const AudioStats s = e.stats();
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "{\"sources\":%d,\"mode\":\"%s\",\"update_ms\":%s,\"active_voices\":%u,\"virtual_sources\":%u}", n,
                  async ? "async" : "sync", json(dist(ms)).c_str(), s.active_voices, s.virtual_sources);
    return buf;
}

std::string bench_realtime(int n, bool async, bool acoustics, bool binaural, f64 seconds) {
    AudioEngine e;
    REQUIRE(e.initialize({.backend = AudioBackend::Null, .max_voices = 512}).has_value());
    ecs::World w;
    auto listener = build_scene(w, n, acoustics, binaural, async);
    REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
    e.flush();
    std::atomic<bool> stop{false};
    std::vector<double> block_ms;
    int xruns = 0, blocks = 0;
    // Device model (double-buffered, like a WASAPI period): at T_k the device asks for block k,
    // which must be finished by T_k+1. Waits spin (Windows Sleep granularity is ~15 ms).
    const auto wait_until = [](Clock::time_point t) {
        while (Clock::now() < t) std::this_thread::yield();
    };
    std::string xrun_at; // block indices of the misses
    std::thread device([&] {
#ifdef _WIN32
        // Real device callbacks run at high priority (miniaudio: ma_thread_priority_highest / MMCSS).
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#endif
        std::vector<f32> buf(480 * 2);
        auto t_k = Clock::now();
        while (!stop.load()) {
            wait_until(t_k);
            const auto t0 = Clock::now();
            (void)e.render_into(buf.data(), 480);
            const auto t1 = Clock::now();
            block_ms.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
            ++blocks;
            t_k += std::chrono::milliseconds(10);
            if (t1 > t_k) {
                xrun_at += (xruns < 8 ? (xruns == 0 ? "" : ",") + std::to_string(blocks - 1) : std::string());
                ++xruns;
                t_k = t1; // the device restarts after an underrun
            }
        }
    });
    std::vector<double> main_ms, apply_ms;
    const auto start = Clock::now();
    auto next = start;
    int frame = 0;
    while (Clock::now() - start < std::chrono::duration<f64>(seconds)) {
        next += std::chrono::microseconds(16667);
        const f32 t = static_cast<f32>(frame++) / 60.0f;
        listener.set<ecs::Transform>({.position = {12.0f * std::sin(t * 0.3f), 1.6f, 12.0f * std::cos(t * 0.3f)},
                                      .rotation_euler_deg = {0.0f, t * 20.0f, 0.0f}});
        const auto t0 = Clock::now();
        REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        main_ms.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        apply_ms.push_back(e.stats().apply_ms); // last applied snapshot (audio thread when async)
        wait_until(next);
    }
    stop.store(true);
    device.join();
    e.flush();
    const AudioStats s = e.stats();
    char buf[1200];
    std::snprintf(buf, sizeof(buf),
                  "{\"sources\":%d,\"mode\":\"%s\",\"acoustics\":%s,\"binaural\":%s,\"seconds\":%.1f,\"blocks\":%d,"
                  "\"xruns\":%d,\"xrun_blocks\":[%s],\"block_ms\":%s,\"update_ms\":%s,\"apply_ms\":%s,\"apply_ms_max\":%.4f,"
                  "\"active_voices\":%u,\"virtual_sources\":%u,\"procedural_voices\":%u,\"binaural_voices\":%u,"
                  "\"diffracted\":%u,\"occluded\":%u,\"rt60_s\":%.3f,\"er_taps\":%u}",
                  n, async ? "async" : "sync", acoustics ? "true" : "false", binaural ? "true" : "false", seconds,
                  blocks, xruns, xrun_at.c_str(), json(dist(block_ms)).c_str(), json(dist(main_ms)).c_str(), json(dist(apply_ms)).c_str(),
                  s.apply_ms_max,
                  s.active_voices, s.virtual_sources, s.procedural_voices, s.binaural_voices, s.diffracted_voices,
                  s.occluded_voices, s.acoustic_rt60_s, s.early_reflection_taps);
    return buf;
}

} // namespace

TEST_CASE("175 bench: main-thread cost and real-time xruns", "[.][bench175]") {
    const char* env = std::getenv("YR_AUDIO_BENCH_OUT");
    const std::string path = env != nullptr ? env : "audio_bench_175.json";
    std::string out = "{\"main_thread\":[";
    bool first = true;
    for (const int n : {16, 64, 128, 256}) {
        for (const bool async : {false, true}) {
            out += (first ? "" : ",") + bench_main_thread(n, async);
            first = false;
        }
    }
    out += "],\"realtime\":[";
    first = true;
    struct Rt {
        int n;
        bool async, acoustics, binaural;
    };
    for (const Rt rt : {Rt{64, false, false, false}, Rt{64, true, false, false}, Rt{64, false, true, true},
                        Rt{64, true, true, true},
                        Rt{128, true, true, true}, Rt{192, true, true, true}}) {
        out += (first ? "" : ",") + bench_realtime(rt.n, rt.async, rt.acoustics, rt.binaural, 6.0);
        first = false;
    }
    out += "]}\n";
    FILE* f = std::fopen(path.c_str(), "wb");
    REQUIRE(f != nullptr);
    std::fputs(out.c_str(), f);
    std::fclose(f);
    std::puts(out.c_str());
}

#include "yunreal/audio/procedural.hpp"

TEST_CASE("175 bench: procedural preset render cost", "[.][bench175dsp]") {
    for (const auto& p : procedural_presets()) {
        const auto t0 = Clock::now();
        auto pcm = render_procedural("proc:" + p.name, 10.0f, 48000, 1, {}, 2.0f);
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        REQUIRE(pcm.has_value());
        std::printf("%-10s %.3f ms per 10 ms of mono audio\n", p.name.c_str(), ms / 1000.0);
    }
}

#include "yunreal/audio/acoustics.hpp"

#include <filesystem>
#include <fstream>

namespace {

double band_rms(const PcmSnapshot& p, u32 ch, bool high) {
    // high: first difference (~6 dB/oct tilt, dominated by > 2 kHz for broadband noise)
    double acc = 0.0, prev = 0.0;
    const usize frames = p.samples.size() / p.channels;
    for (usize i = 0; i < frames; ++i) {
        const double x = p.samples[i * p.channels + ch];
        const double y = high ? x - prev : x;
        prev = x;
        acc += y * y;
    }
    return std::sqrt(acc / static_cast<double>(frames));
}

int lag_lr(const PcmSnapshot& p, int max_lag) {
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

PcmSnapshot render_scene(bool acoustics, bool binaural, f32 seconds, bool walk) {
    AudioEngine e;
    REQUIRE(e.initialize({.backend = AudioBackend::Null}).has_value());
    ecs::World w;
    auto l = w.create_entity("listener");
    l.set<ecs::Transform>({.position = {-10.0f, 1.6f, 0.0f}});
    l.set<ecs::AudioListener>({.acoustics = acoustics, .binaural = binaural, .acoustic_rays = 16});
    auto fall = w.create_entity("falls");
    fall.set<ecs::Transform>({.position = {0.0f, 1.5f, -8.0f}});
    fall.set<ecs::AudioSource>({.clip = "proc:waterfall?lip_speed=3&drop=15&width=4", .looping = true});
    const f32 boxes[][6] = {{0, -0.5f, 0, 40, 0.5f, 40}, {0, 2.0f, -4, 4, 2.0f, 0.3f}};
    int k = 0;
    for (const auto& b : boxes) {
        auto e2 = w.create_entity(("box" + std::to_string(k++)).c_str());
        e2.set<ecs::Transform>({.position = {b[0], b[1], b[2]}});
        e2.set<ecs::Collider>({.shape = "box", .half_extents = {b[3], b[4], b[5]}});
    }
    PcmSnapshot out{.sample_rate = 48000, .channels = 2};
    const int frames = static_cast<int>(seconds * 60.0f);
    for (int f = 0; f < frames; ++f) {
        if (walk) { // walk x = -10 .. +10 at z = 0: behind the wall in the middle
            const f32 x = -10.0f + 20.0f * static_cast<f32>(f) / static_cast<f32>(frames);
            l.set<ecs::Transform>({.position = {x, 1.6f, 0.0f}});
        }
        REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        auto pcm = e.render_pcm(800);
        REQUIRE(pcm.has_value());
        out.samples.insert(out.samples.end(), pcm->samples.begin(), pcm->samples.end());
    }
    return out;
}

} // namespace

TEST_CASE("175 data: HRTF, diffraction, RT60 and procedural renders for the portfolio graphs", "[.][data175]") {
    const char* env = std::getenv("YR_AUDIO_DATA_DIR");
    const std::filesystem::path dir = env != nullptr ? env : "audio_data_175";
    std::filesystem::create_directories(dir);

    // 1. HRTF: ILD (broadband / high) and ITD per azimuth, broadband source 3 m away.
    std::string hrtf = "[";
    for (int az = -180; az <= 180; az += 15) {
        AudioEngine e;
        REQUIRE(e.initialize({.backend = AudioBackend::Null, .options = {.binaural = true}}).has_value());
        const f32 r = glm::radians(static_cast<f32>(az));
        REQUIRE(e.play_clip("proc:waterfall?lip_speed=4&drop=20&width=3",
                            {.position = Vec3(3.0f * std::sin(r), 0.0f, -3.0f * std::cos(r)), .looping = true})
                    .has_value());
        ecs::World w;
        REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
        (void)e.render_pcm(4800);
        auto pcm = e.render_pcm(24000);
        REQUIRE(pcm.has_value());
        char buf[200];
        std::snprintf(buf, sizeof(buf), "%s{\"az\":%d,\"ild_db\":%.3f,\"ild_high_db\":%.3f,\"itd_samples\":%d}",
                      az == -180 ? "" : ",", az, 20.0 * std::log10(band_rms(*pcm, 1, false) / band_rms(*pcm, 0, false)),
                      20.0 * std::log10(band_rms(*pcm, 1, true) / band_rms(*pcm, 0, true)), lag_lr(*pcm, 40));
        hrtf += buf;
    }
    hrtf += "]";

    // 2. Diffraction behind a 12 m x 4 m wall (ground slab), listener walking along x.
    AcousticGeometry geo;
    geo.build({{.center = Vec3(0, 2.0f, -4), .half_extents = Vec3(6.0f, 2.0f, 0.2f)},
               {.center = Vec3(0, -0.5f, 0), .half_extents = Vec3(40.0f, 0.5f, 40.0f)}});
    std::string diff = "[";
    for (int i = 0; i <= 80; ++i) {
        const f32 x = -10.0f + 0.25f * static_cast<f32>(i);
        const SoundPath p = find_sound_path(geo, Vec3(x, 1.6f, 0.0f), Vec3(0.0f, 1.5f, -8.0f));
        char buf[220];
        std::snprintf(buf, sizeof(buf),
                      "%s{\"x\":%.2f,\"occluded\":%d,\"diffracted\":%d,\"gain_db\":%.2f,\"lowpass_hz\":%.0f,\"extra_m\":%.3f}",
                      i == 0 ? "" : ",", x, p.occluded ? 1 : 0, p.diffracted ? 1 : 0, 20.0f * std::log10(p.gain),
                      p.lowpass_hz, p.path_length_m - glm::length(Vec3(x, 1.6f, 0.0f) - Vec3(0.0f, 1.5f, -8.0f)));
        diff += buf;
    }
    diff += "]";

    // 3. RT60: shoebox estimate vs Eyring.
    std::string rt = "[";
    bool first = true;
    for (const Vec3 size : {Vec3(4, 2.6f, 5), Vec3(8, 3, 10), Vec3(12, 4, 10), Vec3(20, 8, 30)}) {
        for (const f32 a : {0.05f, 0.1f, 0.3f}) {
            const Vec3 h = size * 0.5f;
            const f32 t = 0.2f;
            AcousticGeometry room;
            room.build({{.center = Vec3(0, -h.y - t, 0), .half_extents = Vec3(h.x + t, t, h.z + t), .absorption = a},
                        {.center = Vec3(0, h.y + t, 0), .half_extents = Vec3(h.x + t, t, h.z + t), .absorption = a},
                        {.center = Vec3(-h.x - t, 0, 0), .half_extents = Vec3(t, h.y, h.z), .absorption = a},
                        {.center = Vec3(h.x + t, 0, 0), .half_extents = Vec3(t, h.y, h.z), .absorption = a},
                        {.center = Vec3(0, 0, -h.z - t), .half_extents = Vec3(h.x, h.y, t), .absorption = a},
                        {.center = Vec3(0, 0, h.z + t), .half_extents = Vec3(h.x, h.y, t), .absorption = a}});
            AcousticTracer tr;
            for (int i = 0; i < 16; ++i) tr.trace(room, Vec3(0.3f, -0.2f, 0.4f), 16);
            const RoomEstimate est = tr.room();
            const f32 v = size.x * size.y * size.z, s = 2.0f * (size.x * size.y + size.x * size.z + size.y * size.z);
            const f32 eyring = 0.161f * v / (-s * std::log(1.0f - a));
            char buf[200];
            std::snprintf(buf, sizeof(buf), "%s{\"volume\":%.1f,\"absorption\":%.2f,\"rt60_est\":%.3f,\"rt60_eyring\":%.3f}",
                          first ? "" : ",", v, a, est.rt60_s, eyring);
            rt += buf;
            first = false;
        }
    }
    rt += "]";
    std::ofstream(dir / "acoustics_175.json") << "{\"hrtf\":" << hrtf << ",\"diffraction\":" << diff << ",\"rt60\":" << rt
                                              << "}\n";

    // 4. Procedural renders (pairs) and the walk-past-the-wall scene, as WAV for the spectrograms.
    const std::pair<const char*, const char*> clips[] = {
        {"wind_calm", "proc:wind?strength=0.4&gust=0.3"}, {"wind_gale", "proc:wind?strength=2.6&gust=0.9"},
        {"rain_light", "proc:rain?intensity=0.15&puddles=0.1"}, {"rain_heavy", "proc:rain?intensity=0.95&puddles=0.8&wetness=1"},
        {"waves_calm", "proc:waves?wind_speed=3&wave_height=0.4&wave_length=20&whitecaps=1"},
        {"waves_storm", "proc:waves?wind_speed=22&wave_height=4&wave_length=120&whitecaps=1"},
        {"waterfall_low", "proc:waterfall?lip_speed=1&drop=2&width=2"}, {"waterfall_high", "proc:waterfall?lip_speed=3&drop=40&width=8"},
        {"steps_grass", "proc:footsteps?hardness=0.2&speed=1.4"}, {"steps_stone_wet", "proc:footsteps?hardness=0.9&wetness=0.9&speed=1.4"},
        {"leaves", "proc:leaves?strength=1.5"}};
    for (const auto& [name, clip] : clips) {
        auto pcm = render_procedural(clip, 6.0f, 48000, 2, {}, std::string(name).starts_with("steps") ? 1.9f : 0.0f);
        REQUIRE(pcm.has_value());
        REQUIRE(write_wav16(dir / (std::string(name) + ".wav"), *pcm).has_value());
    }
    REQUIRE(write_wav16(dir / "walk_acoustics_off.wav", render_scene(false, true, 8.0f, true)).has_value());
    REQUIRE(write_wav16(dir / "walk_acoustics_on.wav", render_scene(true, true, 8.0f, true)).has_value());
}
