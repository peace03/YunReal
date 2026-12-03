#include <catch2/catch_test_macros.hpp>

#include "yunreal/render/pbr_passes.hpp"

TEST_CASE("Runtime highlight: materials differing only by highlight are distinct", "[runtime][highlight]") {
    yr::render::PbrMaterialData a{};
    yr::render::PbrMaterialData b{};
    CHECK(a == b);
    b.highlight = {1.0f, 0.8f, 0.2f, 1.0f};
    CHECK_FALSE(a == b);
}
