#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "test_temp.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <string_view>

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
    const auto path = yr::test::unique_temp_path("yr_audio_test_tone.wav");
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

TEST_CASE("Audio rejects non-finite or oversized tone and render requests", "[audio][validation]") {
    AudioEngine engine = make_engine();
    const f32 inf = std::numeric_limits<f32>::infinity();
    const f32 nan = std::numeric_limits<f32>::quiet_NaN();
    CHECK_FALSE(engine.play_tone(440.0f, inf).has_value());
    CHECK_FALSE(engine.play_tone(440.0f, nan).has_value());
    CHECK_FALSE(engine.play_tone(inf, 1.0f).has_value());
    CHECK_FALSE(engine.play_tone(nan, 1.0f).has_value());
    CHECK_FALSE(engine.play_tone(440.0f, 1.0e30f).has_value());
    CHECK_FALSE(engine.play_tone(440.0f, 301.0f).has_value());
    CHECK_FALSE(engine.play_tone(440.0f, 1.0f, {.volume = nan}).has_value());
    CHECK_FALSE(engine.play_tone(440.0f, 1.0f, {.position = Vec3(inf, 0, 0)}).has_value());

    CHECK_FALSE(engine.render_pcm(0).has_value());
    CHECK_FALSE(engine.render_pcm(0xFFFFFFFFu).has_value()); // bad_alloc 예외 누출 없이 오류 반환

    auto v = engine.play_tone(440.0f, 1.0f);
    REQUIRE(v.has_value());
    CHECK_FALSE(engine.set_voice_position(*v, Vec3(nan, 0, 0)).has_value());
}

TEST_CASE("Audio looping tone keeps playing past one second", "[audio][validation]") {
    AudioEngine engine = make_engine();
    auto v = engine.play_tone(440.0f, 1.0f, {.looping = true, .spatial = false});
    REQUIRE(v.has_value());
    REQUIRE(engine.render_pcm(48000 * 2).has_value()); // 2초 소비
    auto tail = engine.render_pcm(4800);
    REQUIRE(tail.has_value());
    CHECK(rms_of(*tail).left > 0.01);
}

TEST_CASE("Audio ECS sync retries transient max_voices failures", "[audio][ecs][validation]") {
    AudioEngine engine;
    AudioEngineDesc desc;
    desc.backend = AudioBackend::Null;
    desc.max_voices = 1;
    REQUIRE(engine.initialize(desc).has_value());
    ecs::World world;
    auto a = world.create_entity("a");
    a.set<ecs::Transform>({});
    a.set<ecs::AudioSource>({.clip = "tone:440", .looping = true, .spatial = false});
    auto b = world.create_entity("b");
    b.set<ecs::Transform>({});
    b.set<ecs::AudioSource>({.clip = "tone:660", .looping = true, .spatial = false});

    CHECK_FALSE(engine.sync_from_ecs(world).has_value()); // 한 쪽은 max_voices 초과
    a.destruct();
    b.destruct();
    auto c = world.create_entity("c");
    c.set<ecs::Transform>({});
    c.set<ecs::AudioSource>({.clip = "tone:440", .looping = true, .spatial = false});
    CHECK(engine.sync_from_ecs(world).has_value()); // 삭제된 엔티티 보이스 정리 후 슬롯 확보
}

TEST_CASE("ECS export_world_json survives all Phase 3 components", "[ecs][phase3][validation]") {
    ecs::World world;
    auto e = world.create_entity("everything");
    e.set<ecs::Transform>({});
    e.set<ecs::RigidBody>({.mass = 2.5f});
    e.set<ecs::Collider>({.shape = "box", .half_extents = {1, 2, 3}});
    e.set<ecs::AudioSource>({.clip = "tone:440"});
    e.set<ecs::AudioListener>({});
    e.set<ecs::AnimationPlayer>({.clip = "walk"});
    e.set<ecs::ParticleEmitter>({});
    auto json = world.export_world_json();
    REQUIRE(json.has_value());
    CHECK(json->find("everything") != std::string::npos);
    CHECK(json->find("\"master_volume\"") != std::string::npos); // POD 컴포넌트는 리플렉션 유지
    // std::string 선두 컴포넌트는 오염된 값 대신 출력하지 않는다.
    CHECK(json->find("\"mass\"") == std::string::npos);
}

TEST_CASE("Audio play_clip resolves relative clip ids and falls back to the raw path",
          "[audio][ecr01]") {
    const auto dir = yr::test::unique_temp_path("yr_audio_clip_resolver");
    std::filesystem::create_directories(dir / "sfx");
    write_wav(dir / "sfx" / "beep.wav");

    AudioEngine engine = make_engine();
    // Unresolvable relative id without a resolver: cwd-relative lookup fails.
    auto missing = engine.play_clip("sfx/beep.wav");
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().code == ErrorCode::NotFound);

    std::string seen;
    engine.set_clip_resolver([&](std::string_view clip) -> std::filesystem::path {
        seen = std::string(clip);
        const auto p = dir / clip;
        return std::filesystem::exists(p) ? p : std::filesystem::path{};
    });
    auto voice = engine.play_clip("sfx/beep.wav", {.spatial = false});
    REQUIRE(voice.has_value());
    CHECK(seen == "sfx/beep.wav");
    CHECK(rms_of(*engine.render_pcm(4800)).left > 0.01);

    // tone: ids bypass the resolver; an empty resolution keeps the raw id (still NotFound).
    seen.clear();
    REQUIRE(engine.play_clip("tone:440", {.spatial = false}).has_value());
    CHECK(seen.empty());
    auto unresolved = engine.play_clip("sfx/nope.wav");
    REQUIRE_FALSE(unresolved.has_value());
    CHECK(unresolved.error().code == ErrorCode::NotFound);

    // ECS AudioSource clips go through the same resolver.
    ecs::World world;
    auto src = world.create_entity("resolved_src");
    src.set<ecs::Transform>({});
    src.set<ecs::AudioSource>({.clip = "sfx/beep.wav", .spatial = false});
    AudioEngine ecs_engine = make_engine();
    ecs_engine.set_clip_resolver([&](std::string_view clip) { return dir / clip; });
    REQUIRE(ecs_engine.sync_from_ecs(world).has_value());
    CHECK(rms_of(*ecs_engine.render_pcm(4800)).left > 0.01);

    engine.shutdown();
    ecs_engine.shutdown();
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Audio set_ecs_voice_playing starts and stops ECS voices", "[audio][ecr03]") {
    ecs::World world;
    auto src = world.create_entity("toggled");
    src.set<ecs::Transform>({});
    src.set<ecs::AudioSource>(
        {.clip = "tone:440", .looping = true, .play_on_start = false, .spatial = false});

    AudioEngine engine = make_engine();
    const auto loud = [&] { return rms_of(*engine.render_pcm(4800)).left; };
    REQUIRE(engine.sync_from_ecs(world).has_value());
    CHECK(loud() == 0.0); // play_on_start = false

    engine.set_ecs_voice_playing(src.id(), true);
    REQUIRE(engine.sync_from_ecs(world).has_value());
    CHECK(loud() > 0.01);

    engine.set_ecs_voice_playing(src.id(), true); // already playing: no restart, no error
    REQUIRE(engine.sync_from_ecs(world).has_value());
    CHECK(loud() > 0.01);

    engine.set_ecs_voice_playing(src.id(), false);
    REQUIRE(engine.sync_from_ecs(world).has_value()); // stays stopped across syncs
    CHECK(loud() == 0.0);

    engine.set_ecs_voice_playing(src.id(), true);
    REQUIRE(engine.sync_from_ecs(world).has_value());
    CHECK(loud() > 0.01);
}

TEST_CASE("Audio master volume scales the whole mix and survives re-initialize", "[audio][ecr-u07]") {
    AudioEngine engine = make_engine();
    CHECK(engine.master_volume() == 1.0f);
    REQUIRE(engine.play_tone(440.0f, 5.0f).has_value());
    const double full = rms_of(*engine.render_pcm(4800)).left;
    REQUIRE(full > 0.01);

    engine.set_master_volume(0.5f);
    const double half = rms_of(*engine.render_pcm(4800)).left;
    CHECK(std::abs(half / full - 0.5) < 0.05);

    engine.set_master_volume(0.0f);
    CHECK(rms_of(*engine.render_pcm(4800)).left < 1e-6);

    engine.set_master_volume(std::numeric_limits<f32>::quiet_NaN()); // ignored
    CHECK(engine.master_volume() == 0.0f);
    engine.set_master_volume(7.0f); // clamped
    CHECK(engine.master_volume() == 1.0f);

    engine.set_master_volume(0.25f);
    AudioEngineDesc desc;
    desc.backend = AudioBackend::Null;
    REQUIRE(engine.initialize(desc).has_value()); // set before init still applies
    engine.set_listener({});
    REQUIRE(engine.play_tone(440.0f, 5.0f).has_value());
    const double quarter = rms_of(*engine.render_pcm(4800)).left;
    CHECK(std::abs(quarter / full - 0.25) < 0.05);
}

TEST_CASE("AudioEngine: a long render consumes a spatial voice once (Phase G3-b)", "[audio]") {
    struct Ramp final : SynthVoice {
        u32 pos = 0;
        u32 render(f32* mono, u32 frames) override {
            for (u32 i = 0; i < frames; ++i) mono[i] = static_cast<f32>(pos + i) / 48000.0f;
            pos += frames;
            return frames;
        }
    };
    AudioEngine engine;
    REQUIRE(engine.initialize({.backend = AudioBackend::Null}).has_value());
    engine.set_clip_synthesizer("ramp", [](std::string_view, u32) -> Result<std::unique_ptr<SynthVoice>> { return std::make_unique<Ramp>(); });
    REQUIRE(engine.play_clip("ramp:x").has_value());
    auto pcm = engine.render_pcm(9600); // was: the dry and the reverb path each pulled 9600 frames
    REQUIRE(pcm.has_value());
    CHECK(std::abs(pcm->samples[0]) < 0.001f);
    CHECK(std::abs(pcm->samples[2 * 9599] - 9599.0f / 48000.0f) < 0.002f);
}
