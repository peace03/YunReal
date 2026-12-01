#include <catch2/catch_test_macros.hpp>

#include "yunreal/render/postfx_passes.hpp"

TEST_CASE("PostFxPipeline contract stub links cleanly", "[postfx][contract]") {
    yr::render::PostFxPipeline postfx;
    REQUIRE(!postfx.taa_output().is_valid());
    REQUIRE(!postfx.bloom_output().is_valid());
}
