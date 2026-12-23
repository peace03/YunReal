// Phase G3-b listening evidence and CPU cost (hidden: run with "[.g3b_evidence]" and YR_G3B_OUT set to
// an existing folder). Writes the WAV files the experiment log refers to and prints one JSON line per
// measurement. CPU numbers are only meaningful in a release build on an idle machine.

#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/audio/loudness.hpp"
#include "yunreal/audio/mixer.hpp"
#include "yunreal/audio/procedural.hpp"
#include "yunreal/audio/steam_audio.hpp"
#include "yunreal/audio_gen/clip_generators.hpp"
#include "yunreal/audio_gen/formant.hpp"
#include "yunreal/audio_gen/sfx_v2.hpp"
#include "yunreal/audio_gen/wav_gate.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <numbers>
#include <thread>

using namespace yr;
using namespace yr::audio;
namespace fs = std::filesystem;

namespace {

constexpr u32 kRate = 48000;

fs::path out_dir() {
    char* v = nullptr;
    usize n = 0;
    if (_dupenv_s(&v, &n, "YR_G3B_OUT") != 0 || v == nullptr) return {};
    const fs::path p(v);
    std::free(v);
    return p;
}

void save(const fs::path& dir, const std::string& name, const PcmSnapshot& pcm) {
    REQUIRE(write_wav16(dir / ("g3b_" + name + ".wav"), pcm).has_value());
    std::cout << std::format("{{\"wav\":\"g3b_{}.wav\",\"seconds\":{:.2f},\"true_peak_dbtp\":{:.2f},\"lufs\":{:.1f}}}\n", name,
                             static_cast<f64>(pcm.samples.size()) / pcm.channels / pcm.sample_rate,
                             20.0 * std::log10(true_peak(pcm.samples, pcm.channels) + 1e-9), integrated_lufs(pcm.samples, pcm.channels, kRate));
}

std::unique_ptr<Mixer> make_mixer(MixerDesc d = default_mixer_desc()) {
    auto m = Mixer::create(d, kRate);
    REQUIRE(m.has_value());
    audio_gen::register_clip_generators(**m);
    return std::move(*m);
}

void load(Mixer& m, const char* file) {
    auto c = load_cue_file(fs::path(YR_SAMPLES_DIR) / "audio" / "cues" / (std::string(file) + ".cue.json"));
    REQUIRE(c.has_value());
    const auto r = m.load_cue(*c);
    INFO((r ? "" : r.error().message + r.error().detail));
    REQUIRE(r.has_value());
}

std::vector<AcousticBox> room(const Vec3& half, f32 absorption) {
    std::vector<AcousticBox> out;
    for (int axis = 0; axis < 3; ++axis) {
        for (const f32 side : {-1.0f, 1.0f}) {
            AcousticBox b{.half_extents = half + Vec3(0.4f), .absorption = absorption};
            b.half_extents[axis] = 0.2f;
            b.center[axis] = side * (half[axis] + 0.2f);
            out.push_back(b);
        }
    }
    return out;
}

/// Median time of `body` in microseconds.
template <typename F>
f64 median_us(u32 runs, F&& body) {
    std::vector<f64> t(runs);
    for (f64& x : t) {
        const auto t0 = std::chrono::steady_clock::now();
        body();
        x = std::chrono::duration<f64, std::micro>(std::chrono::steady_clock::now() - t0).count();
    }
    std::ranges::nth_element(t, t.begin() + runs / 2);
    return t[runs / 2];
}

} // namespace

TEST_CASE("g3b evidence: cues, ducking, snapshots, music", "[.g3b_evidence]") {
    const fs::path dir = out_dir();
    if (dir.empty()) SKIP("YR_G3B_OUT is not set");
    auto m = make_mixer();
    for (const char* c : {"explosion", "gunshot", "impact", "beast_roar"}) load(*m, c);
    const Vec3 near(0, 0, -4);
    auto pcm = render_cue(*m, "explosion", {.position = near, .seed = 1}, 13.0f, 3, 4.0f);
    REQUIRE(pcm);
    save(dir, "cue_explosion_x3", *pcm);
    pcm = render_cue(*m, "gunshot", {.position = near, .seed = 1}, 5.0f, 8, 0.5f);
    REQUIRE(pcm);
    save(dir, "cue_gunshot_x8", *pcm);
    pcm = render_cue(*m, "beast_roar", {.position = near, .seed = 1}, 9.0f, 3, 2.8f);
    REQUIRE(pcm);
    save(dir, "cue_beast_roar_x3", *pcm);
    // Impact speed (blend) over the materials (switch).
    PcmSnapshot sweep{.sample_rate = kRate, .channels = 2};
    for (const char* material : {"metal", "wood", "stone"}) {
        for (const f32 speed : {0.5f, 2.0f, 4.0f, 8.0f}) {
            auto one = render_cue(*m, "impact", {.position = near, .params = {{"speed", speed}}, .switches = {{"material", material}}}, 0.9f);
            REQUIRE(one);
            sweep.samples.insert(sweep.samples.end(), one->samples.begin(), one->samples.end());
        }
    }
    save(dir, "cue_impact_speed_material", sweep);

    // Ducking: bells and pad under a voice (0.5 - 3 s) and an explosion (5 s).
    auto d = make_mixer();
    load(*d, "explosion");
    REQUIRE(d->load_cue_json(R"({"name":"bgm","bus":"bgm","spatial":false,"root":{"type":"layer","children":[
        {"clip":"tone:220","loop":true,"volume_db":-9},{"clip":"tone:277.18","loop":true,"volume_db":-12},{"clip":"tone:329.63","loop":true,"volume_db":-12},{"clip":"tone:440","loop":true,"volume_db":-15}]}})"));
    REQUIRE(d->load_cue_json(R"({"name":"voice","bus":"voice","spatial":false,"root":{"type":"sequence","children":[
        {"clip":"formant:goblin?seed=1&pitch=0.5&tract=17","lufs":-20},{"clip":"formant:goblin?seed=2&pitch=0.55&tract=17","lufs":-20,"after_end":true,"delay_ms":80},{"clip":"formant:goblin?seed=3&pitch=0.5&tract=17","lufs":-20,"after_end":true,"delay_ms":60}]}})"));
    REQUIRE(d->play("bgm"));
    PcmSnapshot duck{.sample_rate = kRate, .channels = 2};
    std::ofstream csv(dir / "g3b_ducking.csv");
    csv << "t_s,bgm_duck_db,bgm_db,voice_db\n";
    std::vector<f32> buf(480 * 2);
    for (u32 k = 0; k < 900; ++k) {
        if (k == 50) REQUIRE(d->play("voice"));
        if (k == 500) REQUIRE(d->play("explosion", {.position = near}));
        d->render(buf.data(), 480);
        d->update();
        const MixerStats s = d->stats();
        csv << std::format("{:.2f},{:.2f},{:.2f},{:.2f}\n", k * 0.01, s.duck_db[1], s.bus_db[1], s.bus_db[3]);
        duck.samples.insert(duck.samples.end(), buf.begin(), buf.end());
    }
    save(dir, "ducking_voice_then_explosion", duck);

    // Mix snapshots and dynamic music.
    auto s = make_mixer();
    std::ifstream mf(fs::path(YR_SAMPLES_DIR) / "audio" / "music" / "skirmish.music.json");
    auto music = parse_music_json(std::string{std::istreambuf_iterator<char>(mf), std::istreambuf_iterator<char>()});
    REQUIRE(music);
    REQUIRE(s->load_music(*music));
    REQUIRE(s->play_music("skirmish"));
    PcmSnapshot mix{.sample_rate = kRate, .channels = 2};
    const auto run = [&](u32 blocks) {
        for (u32 k = 0; k < blocks; ++k) {
            s->render(buf.data(), 480);
            s->update();
            mix.samples.insert(mix.samples.end(), buf.begin(), buf.end());
        }
    };
    run(400);
    s->set_rtpc("intensity", 1.0f);
    REQUIRE(s->set_snapshot("tension"));
    REQUIRE(s->music_goto("combat"));
    run(400);
    REQUIRE(s->set_snapshot("pause"));
    run(200);
    REQUIRE(s->set_snapshot("explore"));
    run(200);
    save(dir, "music_explore_tension_pause", mix);
}

TEST_CASE("g3b evidence: vocal presets and hybrid layers", "[.g3b_evidence]") {
    const fs::path dir = out_dir();
    if (dir.empty()) SKIP("YR_G3B_OUT is not set");
    PcmSnapshot all{.sample_rate = kRate, .channels = 1};
    for (const auto& p : audio_gen::vocal_presets()) {
        for (const u64 seed : {1ull, 2ull}) {
            auto pcm = audio_gen::render_vocal(p, kRate, seed);
            REQUIRE(pcm);
            audio_gen::finish_pcm(*pcm);
            if (seed == 1) save(dir, "formant_" + p.name, *pcm);
            all.samples.insert(all.samples.end(), pcm->samples.begin(), pcm->samples.end());
            all.samples.resize(all.samples.size() + kRate / 5);
        }
        const f64 us = median_us(9, [&] { (void)audio_gen::render_vocal(p, kRate, 1); });
        std::cout << std::format("{{\"formant\":\"{}\",\"seconds\":{:.2f},\"render_ms\":{:.2f}}}\n", p.name, p.seconds, us / 1000.0);
    }
    save(dir, "formant_all_x2", all);
    // The same explosion: synthesized only | core texture only | the hybrid cue.
    auto m = make_mixer();
    load(*m, "explosion");
    PcmSnapshot ab{.sample_rate = kRate, .channels = 2};
    for (const char* clip : {"sfx2:explosion?seed=1&v21=1", "sfxcore:explosion_core|sfx2:explosion"}) {
        REQUIRE(m->load_cue_json(std::format(R"({{"name":"one","spatial":false,"root":{{"clip":"{}","lufs":-16}}}})", clip)));
        auto one = render_cue(*m, "one", {}, 4.0f);
        REQUIRE(one);
        ab.samples.insert(ab.samples.end(), one->samples.begin(), one->samples.end());
    }
    auto hybrid = render_cue(*m, "explosion", {.position = Vec3(0, 0, -3), .seed = 3}, 5.0f);
    REQUIRE(hybrid);
    ab.samples.insert(ab.samples.end(), hybrid->samples.begin(), hybrid->samples.end());
    save(dir, "hybrid_ab_dsp_texture_cue", ab);
}

TEST_CASE("g3b evidence: HRTF and reverb A/B", "[.g3b_evidence]") {
    const fs::path dir = out_dir();
    if (dir.empty()) SKIP("YR_G3B_OUT is not set");
    if (!SteamAudio::available()) SKIP("YR_ENABLE_STEAM_AUDIO is off");
    const auto orbit = [&](IBinauralRenderer* hrtf, bool binaural, const std::string& name) {
        auto m = make_mixer();
        m->set_binaural_renderer(hrtf);
        REQUIRE(m->load_cue_json(R"({"name":"src","root":{"type":"layer","children":[{"clip":"proc:rain?intensity=0.6","loop":true,"lufs":-20},{"clip":"modal:wood?impulse=6&seed=2","loop":true,"lufs":-22}]}})"));
        m->set_listener(Vec3(0), Vec3(0, 0, -1), Vec3(0, 1, 0), binaural);
        auto id = m->play("src", {.position = Vec3(0, 0, -2)});
        REQUIRE(id);
        PcmSnapshot pcm{.sample_rate = kRate, .channels = 2};
        std::vector<f32> buf(480 * 2);
        for (u32 k = 0; k < 1200; ++k) { // 8 s once around, then 4 s from below to above in front
            const f32 a = 2.0f * std::numbers::pi_v<f32> * static_cast<f32>(k) / 800.0f;
            const f32 e = std::numbers::pi_v<f32> * (static_cast<f32>(k) - 1000.0f) / 500.0f;
            m->set_position(*id, k < 800 ? 2.0f * Vec3(std::sin(a), 0, -std::cos(a)) : 2.0f * Vec3(0, std::sin(e), -std::cos(e)));
            m->render(buf.data(), 480);
            m->update();
            pcm.samples.insert(pcm.samples.end(), buf.begin(), buf.end());
        }
        save(dir, name, pcm);
    };
    auto bilinear = SteamAudio::create({}), nearest = SteamAudio::create({.bilinear = false});
    REQUIRE((bilinear && nearest));
    orbit(nullptr, false, "hrtf_ab_0_pan");
    orbit(nullptr, true, "hrtf_ab_1_brown_duda");
    orbit(bilinear->get(), true, "hrtf_ab_2_steam_bilinear");
    orbit(nearest->get(), true, "hrtf_ab_3_steam_nearest"); // the engine setting

    // CPU of one binaural voice per 128-frame block.
    const auto voice_cost = [&](IBinauralRenderer* hrtf, bool binaural, const char* name) {
        MixerDesc d;
        d.groups = {{.name = "all", .max_voices = 32, .cooldown_ms = 0.0f}};
        auto m = make_mixer(d);
        m->set_binaural_renderer(hrtf);
        REQUIRE(m->load_cue_json(R"({"name":"src","group":"all","root":{"clip":"tone:440","loop":true}})"));
        m->set_listener(Vec3(0), Vec3(0, 0, -1), Vec3(0, 1, 0), binaural);
        std::vector<f32> buf(kMixBlock * 2);
        const f64 idle = median_us(2000, [&] { m->render(buf.data(), kMixBlock); });
        for (u32 i = 0; i < 32; ++i) REQUIRE(m->play("src", {.position = Vec3(std::sin(i * 0.5f), 0.2f, std::cos(i * 0.5f))}));
        m->render(buf.data(), kMixBlock);
        m->update();
        const f64 us = median_us(4000, [&] { m->render(buf.data(), kMixBlock); });
        std::cout << std::format("{{\"hrtf\":\"{}\",\"voices\":{},\"block_us\":{:.1f},\"idle_us\":{:.1f},\"us_per_voice\":{:.3f},\"core_percent_32\":{:.2f}}}\n", name,
                                 m->stats().active_voices, us, idle, (us - idle) / 32.0, us / (kMixBlock * 1e6 / kRate) * 100.0);
    };
    voice_cost(nullptr, false, "pan");
    voice_cost(nullptr, true, "brown_duda");
    voice_cost(nearest->get(), true, "steam_nearest");
    voice_cost(bilinear->get(), true, "steam_bilinear");

    // Reverb: dry | geometric Freeverb of the engine | traced | baked, in a hard 14 x 5 x 20 m hall.
    const auto walls = room(Vec3(7, 2.5f, 10), 0.06f);
    SteamBakeDesc bd{.probe_spacing = 3.0f, .rays = 8192, .bounces = 32};
    auto bake = SteamAudio::bake(walls, {}, bd);
    REQUIRE(bake);
    std::cout << std::format("{{\"bake\":\"hall\",\"probes\":{},\"seconds\":{:.2f},\"bytes\":{}}}\n", bake->probes, bake->seconds, bake->data.size());
    REQUIRE(fs::exists(dir));
    for (const std::string mode : {"0_dry", "1_freeverb", "2_steam_traced", "3_steam_baked"}) {
        ecs::World w;
        u32 k = 0;
        for (const AcousticBox& b : walls) {
            w.create_entity(std::format("wall{}", k++)).set<ecs::Transform>({.position = {b.center.x, b.center.y, b.center.z}})
                .set<ecs::Collider>({.shape = "box", .half_extents = {b.half_extents.x, b.half_extents.y, b.half_extents.z}, .acoustic_absorption = b.absorption});
        }
        ecs::AudioListener l{.acoustics = mode[0] == '1', .binaural = true, .mixer = true};
        if (mode[0] >= '2') l.steam_reverb = "trace";
        if (mode[0] == '3') {
            l.steam_reverb = (dir / "g3b_hall.probes").string();
            std::ofstream(l.steam_reverb, std::ios::binary).write(reinterpret_cast<const char*>(bake->data.data()), static_cast<std::streamsize>(bake->data.size()));
        }
        w.create_entity("listener").set<ecs::Transform>({.position = {1, -0.9f, 3}}).set<ecs::AudioListener>(l);
        AudioEngine e;
        REQUIRE(e.initialize({.backend = AudioBackend::Null}).has_value());
        audio_gen::register_clip_generators(e);
        for (u32 i = 0; i < 120 && (i < 60 || (mode[0] >= '2' && e.steam_stats().simulations < 1)); ++i) {
            REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        PcmSnapshot pcm{.sample_rate = kRate, .channels = 2};
        const char* clips[] = {"sfx2:gunshot?seed=1", "modal:metal?impulse=10", "formant:pain", "sfx2:hit?seed=2"};
        for (u32 i = 0; i < 4 * 120; ++i) {
            if (i % 120 == 0) REQUIRE(e.play_clip(clips[i / 120], {.position = Vec3(-3, -0.9f, -1), .volume = 0.7f}).has_value());
            REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
            auto part = e.render_pcm(800);
            REQUIRE(part.has_value());
            pcm.samples.insert(pcm.samples.end(), part->samples.begin(), part->samples.end());
        }
        save(dir, "reverb_ab_" + mode, pcm);
        if (mode[0] >= '2') {
            const SteamAudioStats st = e.steam_stats();
            std::cout << std::format("{{\"reverb\":\"{}\",\"simulation_ms\":{:.1f},\"probes\":{}}}\n", mode, st.simulation_ms, st.probes);
        }
    }
    // Render-thread cost of the reverb (one convolution for the whole mix).
    for (const u32 order : {0u, 1u, 2u}) {
        auto s = SteamAudio::create({.reverb = true, .order = order, .rays = 1024});
        REQUIRE(s);
        (*s)->set_geometry(walls, {});
        (*s)->set_listener(Vec3(1, -0.9f, 3), Vec3(0, 0, -1), Vec3(0, 1, 0));
        (*s)->wait_simulated();
        std::array<f32, kMixBlock> in{};
        std::array<f32, kMixBlock * 2> out{};
        in[5] = 0.5f;
        const f64 us = median_us(3000, [&] { (*s)->process_reverb(in.data(), out.data()); });
        std::cout << std::format("{{\"reverb_convolution_order\":{},\"block_us\":{:.1f},\"core_percent\":{:.2f}}}\n", order, us, us / (kMixBlock * 1e6 / kRate) * 100.0);
    }
}

TEST_CASE("g3b evidence: dropouts on the real device", "[.g3b_evidence]") {
    if (out_dir().empty()) SKIP("YR_G3B_OUT is not set");
    const fs::path cues = fs::path(YR_SAMPLES_DIR) / "audio" / "cues";
    for (u32 mode = 0; mode < 3; ++mode) { // mixer | + Brown-Duda | + Steam HRTF and traced reverb
        if (mode == 2 && !SteamAudio::available()) break;
        ecs::World w;
        u32 k = 0;
        for (const AcousticBox& b : room(Vec3(7, 2.5f, 10), 0.06f)) {
            w.create_entity(std::format("wall{}", k++)).set<ecs::Transform>({.position = {b.center.x, b.center.y, b.center.z}})
                .set<ecs::Collider>({.shape = "box", .half_extents = {b.half_extents.x, b.half_extents.y, b.half_extents.z}, .acoustic_absorption = b.absorption});
        }
        w.create_entity("listener").set<ecs::Transform>({.position = {0, -0.9f, 0}})
            .set<ecs::AudioListener>({.master_volume = 0.0005f, .acoustics = true, .binaural = mode > 0, .mixer = true,
                                      .steam_audio = mode == 2, .steam_reverb = mode == 2 ? "trace" : ""}); // practically silent
        for (u32 i = 0; i < 24; ++i) {
            w.create_entity(std::format("loop{}", i)).set<ecs::Transform>({.position = {5.0f * std::sin(i * 1.0f), 0.0f, 7.0f * std::cos(i * 1.0f)}})
                .set<ecs::AudioSource>({.clip = "tone:" + std::to_string(200 + 40 * i), .looping = true});
        }
        AudioEngine e;
        if (!e.initialize({})) SKIP("no output device");
        audio_gen::register_clip_generators(e);
        const char* names[] = {"explosion", "gunshot", "impact", "beast_roar"};
        for (const char* n : names) REQUIRE(e.preload_cue("cue:" + (cues / (std::string(n) + ".cue.json")).generic_string()).has_value());
        const auto start = std::chrono::steady_clock::now();
        u32 most = 0;
        for (u32 f = 0; std::chrono::steady_clock::now() - start < std::chrono::seconds(12); ++f) {
            if (f % 6 == 0) {
                (void)e.play_clip("cue:" + (cues / (std::string(names[(f / 6) % 4]) + ".cue.json")).generic_string(),
                                  {.position = Vec3(4.0f * std::sin(f * 0.1f), -0.9f, 4.0f * std::cos(f * 0.1f))});
            }
            REQUIRE(e.update(w, 1.0f / 60.0f).has_value());
            most = (std::max)(most, e.mixer()->stats().active_voices);
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
        const BackendStats s = e.backend_stats();
        const MixerStats m = e.mixer()->stats();
        std::cout << std::format("{{\"device_mode\":{},\"backend\":\"{}\",\"period_ms\":{:.1f},\"callbacks\":{},\"dropouts\":{},\"max_load\":{:.3f},\"loops\":24,"
                                 "\"max_cue_voices\":{},\"plays\":{},\"ring_drops\":{},\"steam_simulations\":{}}}\n",
                                 mode, e.backend_name(), s.period_ms, s.callbacks, s.dropouts, s.max_load, most, m.plays, m.ring_drops, e.steam_stats().simulations);
        CHECK(s.callbacks > 500);
        CHECK(s.dropouts == 0);
        CHECK(m.ring_drops == 0);
    }
}
