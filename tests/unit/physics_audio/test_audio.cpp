#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/ecs/scene_codec.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>

using namespace yr;
using namespace yr::audio;

namespace {

struct Rms {
    double left = 0.0;
    double right = 0.0;
};

Rms rms_of(const PcmSnapshot& pcm) {
    Rms r;
    const usize frames = pcm.samples.size() / pcm.channels;
    for (usize i = 0; i < frames; ++i) {
        r.left += static_cast<double>(pcm.samples[i * pcm.channels]) * pcm.samples[i * pcm.channels];
        r.right += static_cast<double>(pcm.samples[i * pcm.channels + 1]) * pcm.samples[i * pcm.channels + 1];
    }
    r.left = std::sqrt(r.left / static_cast<double>(frames));
    r.right = std::sqrt(r.right / static_cast<double>(frames));
    return r;
}

AudioEngine make_engine() {
    AudioEngine e;
    AudioEngineDesc desc;
    desc.backend = AudioBackend::Null;
    REQUIRE(e.initialize(desc).has_value());
    e.set_listener({}); // origin, facing -Z
    return e;
}

void write_wav(const std::filesystem::path& path) {
    constexpr std::uint32_t rate = 44100;
    constexpr std::uint32_t frames = rate / 4;
    std::ofstream f(path, std::ios::binary);
    const auto w32 = [&](std::uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    const auto w16 = [&](std::uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    f.write("RIFF", 4);
    w32(36 + frames * 2);
    f.write("WAVEfmt ", 8);
    w32(16);
    w16(1);
    w16(1);
    w32(rate);
    w32(rate * 2);
    w16(2);
    w16(16);
    f.write("data", 4);
    w32(frames * 2);
    for (std::uint32_t i = 0; i < frames; ++i) {
        const auto s = static_cast<std::int16_t>(16000.0 * std::sin(2.0 * 3.14159265358979 * 440.0 * i / rate));
        f.write(reinterpret_cast<const char*>(&s), 2);
    }
}

} // namespace

TEST_CASE("Audio engine validates its descriptor", "[audio]") {
    AudioEngine engine;
    AudioEngineDesc desc;
    desc.backend = AudioBackend::Null;
    CHECK(engine.initialize(desc).has_value());
    desc.channels = 0;
    CHECK_FALSE(engine.initialize(desc).has_value());
}

TEST_CASE("Audio 3D panning follows the voice position", "[audio]") {
    AudioEngine engine = make_engine();
    auto voice = engine.play_tone(440.0f, 5.0f, {.position = Vec3(-5, 0, 0)});
    REQUIRE(voice.has_value());
    auto pcm = engine.render_pcm(4800);
    REQUIRE(pcm.has_value());
    REQUIRE(pcm->samples.size() == 4800u * 2u);
    Rms r = rms_of(*pcm);
    CHECK(r.left > 0.0);
    CHECK(r.left > r.right);

    REQUIRE(engine.set_voice_position(*voice, Vec3(5, 0, 0)).has_value());
    pcm = engine.render_pcm(4800);
    REQUIRE(pcm.has_value());
    r = rms_of(*pcm);
    CHECK(r.right > r.left);
    engine.stop(*voice);
    CHECK_FALSE(engine.set_voice_position(*voice, Vec3(0, 0, 0)).has_value());
}

TEST_CASE("Audio distance attenuation lowers loudness", "[audio]") {
    const auto loudness = [](f32 distance) {
        AudioEngine engine = make_engine();
        REQUIRE(engine.play_tone(440.0f, 5.0f, {.position = Vec3(0, 0, -distance)}).has_value());
        auto pcm = engine.render_pcm(4800);
        REQUIRE(pcm.has_value());
        const Rms r = rms_of(*pcm);
        return r.left + r.right;
    };
    const double near_rms = loudness(1.0f);
    const double far_rms = loudness(25.0f);
    CHECK(near_rms > 0.0);
    CHECK(near_rms > 4.0 * far_rms);
}

TEST_CASE("Audio WAV playback renders sound and reports missing files", "[audio]") {
    const auto path = std::filesystem::temp_directory_path() / "yr_audio_test_tone.wav";
    write_wav(path);
    AudioEngine engine = make_engine();
    auto voice = engine.play_wav(path, {.position = Vec3(0, 0, -1)});
    REQUIRE(voice.has_value());
    auto pcm = engine.render_pcm(4800);
    REQUIRE(pcm.has_value());
    const Rms r = rms_of(*pcm);
    CHECK(r.left > 0.01);
    CHECK(r.right > 0.01);

    const auto missing = engine.play_wav(path.parent_path() / "yr_does_not_exist.wav");
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().code == ErrorCode::NotFound);
    engine.shutdown();
    std::filesystem::remove(path);
}

TEST_CASE("Audio sync_from_ecs updates listener and source voices", "[audio][ecs]") {
    ecs::World world;
    auto listener = world.create_entity("listener");
    listener.set<ecs::Transform>({});
    listener.set<ecs::AudioListener>({});
    auto source = world.create_entity("source");
    source.set<ecs::Transform>({.position = {-5.0f, 0.0f, 0.0f}});
    source.set<ecs::AudioSource>({.clip = "tone:440", .looping = true});

    AudioEngine engine = make_engine();
    REQUIRE(engine.sync_from_ecs(world).has_value());
    auto pcm = engine.render_pcm(4800);
    REQUIRE(pcm.has_value());
    Rms r = rms_of(*pcm);
    CHECK(r.left > r.right);

    source.set<ecs::Transform>({.position = {5.0f, 0.0f, 0.0f}});
    REQUIRE(engine.sync_from_ecs(world).has_value());
    r = rms_of(*engine.render_pcm(4800));
    CHECK(r.right > r.left);

    source.set<ecs::AudioSource>({.clip = "missing_clip.wav"});
    auto other = world.create_entity("other");
    other.set<ecs::Transform>({});
    other.set<ecs::AudioSource>({.clip = "missing_clip.wav"});
    auto err = engine.sync_from_ecs(world);
    REQUIRE_FALSE(err.has_value());
    CHECK(err.error().code == ErrorCode::NotFound);
}

TEST_CASE("Phase 3 ECS components round-trip through the scene codec", "[ecs][phase3]") {
    constexpr const char* kScene = R"({
      "version": "1.0",
      "entities": [{
        "id": "crate",
        "components": {
          "RigidBody": {"mass": 2.5},
          "Collider": {"shape": "sphere", "radius": 0.25},
          "AudioSource": {"clip": "hit.wav", "looping": true},
          "AudioListener": {},
          "AnimationPlayer": {"clip": "walk", "speed": 2.0},
          "ParticleEmitter": {"rate_per_sec": 10.0}
        }
      }]
    })";
    yr::ecs::World world;
    REQUIRE(yr::ecs::load_scene_json(world, kScene).has_value());
    auto saved = yr::ecs::save_scene_json(world);
    REQUIRE(saved.has_value());

    yr::ecs::World reloaded;
    REQUIRE(yr::ecs::load_scene_json(reloaded, *saved).has_value());
    auto e = reloaded.raw().lookup("crate");
    REQUIRE(e.is_valid());
    CHECK(e.get<yr::ecs::RigidBody>().mass == 2.5f);
    CHECK(e.get<yr::ecs::Collider>().shape == "sphere");
    CHECK(e.get<yr::ecs::AudioSource>().looping);
    CHECK(e.has<yr::ecs::AudioListener>());
    CHECK(e.get<yr::ecs::AnimationPlayer>().speed == 2.0f);
    CHECK(e.get<yr::ecs::ParticleEmitter>().rate_per_sec == 10.0f);
}
