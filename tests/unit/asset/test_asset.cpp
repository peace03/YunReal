#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/shader_compiler.hpp"

TEST_CASE("Asset Slang Phase 1 test scaffold", "[asset]") {
    yr::asset::Vertex v{};
    REQUIRE(v.normal[1] == 1.0f);
}
