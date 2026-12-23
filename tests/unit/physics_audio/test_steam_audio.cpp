// Phase G3-b: Steam Audio behind the mixer's renderer interfaces. Without YR_ENABLE_STEAM_AUDIO only
// the "not in this build" behaviour is checked.
#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/audio/mixer.hpp"
#include "yunreal/audio/steam_audio.hpp"
#include "yunreal/core/heap_stats.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/world.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <random>
#include <chrono>
#include <thread>
#include <array>

using namespace yr;
using namespace yr::audio;

namespace {

/// Six slabs around `half` (inner size), all with one absorption.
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

std::array<f64, 2> ear_energy(SteamAudio& s, const Vec3& dir) {
    std::minstd_rand rng(7);
    std::uniform_real_distribution<f32> u(-0.5f, 0.5f);
    std::array<f32, kMixBlock> in;
    std::array<f32, kMixBlock * 2> out;
    std::array<f64, 2> e{};
    for (u32 b = 0; b < 100; ++b) {
        for (f32& x : in) x = u(rng);
        s.process(3, b == 0, dir, in.data(), out.data());
        for (u32 i = 0; i < kMixBlock; ++i) {
            e[0] += out[i * 2] * out[i * 2];
            e[1] += out[i * 2 + 1] * out[i * 2 + 1];
        }
    }
    return e;
}

/// Energy of the impulse response of the reverb after `from_s`.
f64 tail_energy(SteamAudio& s, f32 from_s) {
    std::array<f32, kMixBlock> in{};
    f64 e = 0.0;
    for (u32 b = 0; b < 375; ++b) {
        in[0] = b == 0 ? 1.0f : 0.0f;
        std::array<f32, kMixBlock * 2> out{};
        s.process_reverb(in.data(), out.data());
        if (static_cast<f32>(b * kMixBlock) / 48000.0f < from_s) continue;
        for (const f32 v : out) e += static_cast<f64>(v) * v;
    }
    return e;
}

} // namespace

TEST_CASE("Steam Audio: absent builds say so and the engine keeps its own renderers", "[audio][g3b][steam]") {
    if (SteamAudio::available()) SKIP("built with Steam Audio");
    CHECK_FALSE(SteamAudio::create({}).has_value());
    CHECK_FALSE(SteamAudio::bake(room(Vec3(3), 0.1f), {}, {}).has_value());
    ecs::World w;
    w.create_entity("listener").set<ecs::Transform>({}).set<ecs::AudioListener>({.binaural = true, .steam_audio = true, .steam_reverb = "trace"});
    w.create_entity("s").set<ecs::Transform>({.position = {1, 0, 0}}).set<ecs::AudioSource>({.clip = "tone:440", .looping = true});
    AudioEngine e;
    REQUIRE(e.initialize({.backend = AudioBackend::Null}).has_value());
    REQUIRE(e.update(w, 0.016f).has_value());
    auto pcm = e.render_pcm(4800);
    REQUIRE(pcm.has_value());
    CHECK(std::ranges::any_of(pcm->samples, [](f32 v) { return std::abs(v) > 0.01f; }));
}

TEST_CASE("Steam Audio: the HRTF puts sounds on the right side without allocating", "[audio][g3b][steam]") {
    if (!SteamAudio::available()) SKIP("YR_ENABLE_STEAM_AUDIO is off");
    auto s = SteamAudio::create({});
    REQUIRE(s.has_value());
    const auto right = ear_energy(**s, Vec3(1, 0, 0)), left = ear_energy(**s, Vec3(-1, 0, 0)), front = ear_energy(**s, Vec3(0, 0, 1));
    CHECK(right[1] > 3.0 * right[0]);
    CHECK(left[0] > 3.0 * left[1]);
    CHECK(std::abs(std::log2(front[0] / front[1])) < 1.0);
    if (core::heap_tracking_installed()) {
        std::array<f32, kMixBlock> in{};
        std::array<f32, kMixBlock * 2> out{};
        core::set_heap_tracking_enabled(true);
        const u64 before = core::heap_counters().allocations;
        for (u32 i = 0; i < 50; ++i) (*s)->process(i % 64, i % 10 == 0, glm::normalize(Vec3(std::sin(i * 0.3f), 0.2f, std::cos(i * 0.3f))), in.data(), out.data());
        const u64 after = core::heap_counters().allocations;
        core::set_heap_tracking_enabled(false);
        CHECK(after == before);
    }
}

TEST_CASE("Steam Audio: traced and baked reverb follow the room", "[audio][g3b][steam]") {
    if (!SteamAudio::available()) SKIP("YR_ENABLE_STEAM_AUDIO is off");
    CHECK_FALSE(SteamAudio::create({.reverb = true, .order = 5}).has_value());
    const SteamAudioDesc desc{.reverb = true, .rays = 1024, .bounces = 16, .threads = 2, .interval_s = 0.0f};
    const auto traced = [&](f32 absorption) {
        auto s = SteamAudio::create(desc);
        REQUIRE(s.has_value());
        (*s)->set_geometry(room(Vec3(5, 2, 7), absorption), {});
        (*s)->set_listener(Vec3(0.5f, 0, 1), Vec3(0, 0, -1), Vec3(0, 1, 0));
        (*s)->wait_simulated();
        CHECK((*s)->stats().triangles == 72);
        return tail_energy(**s, 0.25f);
    };
    const f64 live = traced(0.03f), dead = traced(0.7f);
    INFO("live " << live << " dead " << dead);
    CHECK(live > 0.0);
    CHECK(live > 20.0 * dead);

    CHECK_FALSE(SteamAudio::bake({}, {}, {}).has_value());
    auto bake = SteamAudio::bake(room(Vec3(5, 2, 7), 0.03f), {}, {.probe_spacing = 4.0f, .rays = 1024, .bounces = 16});
    REQUIRE(bake.has_value());
    CHECK(bake->probes >= 4);
    CHECK(bake->data.size() > 1000);
    auto s = SteamAudio::create(desc); // no geometry: everything comes from the probes
    REQUIRE(s.has_value());
    REQUIRE((*s)->load_probes(bake->data).has_value());
    (*s)->set_listener(Vec3(0.5f, 0, 1), Vec3(0, 0, -1), Vec3(0, 1, 0));
    (*s)->wait_simulated();
    CHECK((*s)->stats().probes == bake->probes);
    const f64 baked = tail_energy(**s, 0.25f);
    INFO("baked " << baked << " traced " << live);
    CHECK(baked > 0.2 * live);
    CHECK(baked < 5.0 * live);
}

TEST_CASE("Steam Audio: AudioListener switches it on inside the engine", "[audio][g3b][steam]") {
    if (!SteamAudio::available()) SKIP("YR_ENABLE_STEAM_AUDIO is off");
    ecs::World w;
    for (const AcousticBox& b : room(Vec3(5, 2, 7), 0.05f)) {
        w.create_entity(std::format("wall{}", b.center.x * 100 + b.center.y * 10 + b.center.z))
            .set<ecs::Transform>({.position = {b.center.x, b.center.y, b.center.z}})
            .set<ecs::Collider>({.shape = "box", .half_extents = {b.half_extents.x, b.half_extents.y, b.half_extents.z}, .acoustic_absorption = b.absorption});
    }
    auto listener = w.create_entity("listener");
    listener.set<ecs::Transform>({}).set<ecs::AudioListener>({.binaural = true, .steam_audio = true, .steam_reverb = "trace"});
    w.create_entity("s").set<ecs::Transform>({.position = {2, 0, 0}}).set<ecs::AudioSource>({.clip = "tone:440?s=0.1"});
    AudioEngine e;
    REQUIRE(e.initialize({.backend = AudioBackend::Null}).has_value());
    REQUIRE(e.play_tone(800.0f, 0.1f, {.position = Vec3(2, 0, 0)}).has_value());
    for (int i = 0; i < 40 && e.steam_stats().simulations < 2; ++i) {
        REQUIRE(e.update(w, 0.016f).has_value());
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(e.mixer() != nullptr);
    CHECK(e.steam_stats().simulations >= 1);
    CHECK(e.steam_stats().triangles == 72);
    auto pcm = e.render_pcm(24000);
    REQUIRE(pcm.has_value());
    f64 late = 0.0, left = 0.0, right = 0.0;
    for (usize i = 0; i < pcm->samples.size() / 2; ++i) {
        const f64 l = pcm->samples[i * 2], r = pcm->samples[i * 2 + 1];
        if (i < 4800) left += l * l, right += r * r;
        if (i > 9600) late += l * l + r * r; // both tones ended at 0.1 s: this is the room
    }
    CHECK(right > 1.5 * left);
    CHECK(late > 1e-4);
    // Bake through the engine and play the file.
    auto bake = e.bake_reverb(w, {.probe_spacing = 4.0f, .rays = 512, .bounces = 8});
    REQUIRE(bake.has_value());
    CHECK(bake->probes >= 4);
}
