#include <catch2/catch_test_macros.hpp>

#include "yunreal/core/rng.hpp"
#include "yunreal/core/vfs.hpp"
#include "yunreal/ecs/scene_codec.hpp"

TEST_CASE("Core ECS Phase 1 test scaffold", "[core_ecs]") {
    yr::Rng rng(42);
    const auto v = rng.next_u64();
    REQUIRE(v != 0);
}
