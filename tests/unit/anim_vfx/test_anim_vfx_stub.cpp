#include "yunreal/animation/animation_system.hpp"
#include "yunreal/render/gpu_particles.hpp"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("AnimationSystem stub reports NotImplemented", "[animation][stub]") {
    yr::animation::AnimationSystem system;
    const auto skeleton = system.build_skeleton({});
    REQUIRE_FALSE(skeleton.has_value());
    CHECK(skeleton.error().code == yr::ErrorCode::NotImplemented);
}

TEST_CASE("GpuParticles stub is constructible and reports empty stats", "[vfx][stub]") {
    yr::render::GpuParticles particles;
    CHECK(particles.stats().emitters == 0);
}
