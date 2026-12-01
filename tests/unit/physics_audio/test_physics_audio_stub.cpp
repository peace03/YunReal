#include "yunreal/audio/audio_engine.hpp"
#include "yunreal/physics/physics_world.hpp"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("PhysicsWorld stub validates its descriptor", "[physics][stub]") {
    yr::physics::PhysicsWorld world;
    CHECK(world.initialize().has_value());
    yr::physics::PhysicsWorldDesc bad;
    bad.fixed_dt = 0.0f;
    CHECK_FALSE(world.initialize(bad).has_value());
}

TEST_CASE("AudioEngine stub validates its descriptor", "[audio][stub]") {
    yr::audio::AudioEngine engine;
    yr::audio::AudioEngineDesc desc;
    desc.backend = yr::audio::AudioBackend::Null;
    CHECK(engine.initialize(desc).has_value());
    desc.channels = 0;
    CHECK_FALSE(engine.initialize(desc).has_value());
}

#include "yunreal/ecs/scene_codec.hpp"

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
