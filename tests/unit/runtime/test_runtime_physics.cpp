#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"

TEST_CASE("Runtime physics: CharacterController defaults match ECR-U04", "[runtime][physics]") {
    const yr::ecs::CharacterController cc{};
    CHECK(cc.max_slope_deg == 35.0f);
    CHECK(cc.step_height == 0.2f);
    CHECK(cc.enabled);
}
