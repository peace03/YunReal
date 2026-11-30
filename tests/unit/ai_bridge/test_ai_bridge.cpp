#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/ai_bridge/mcp_server.hpp"

TEST_CASE("AI Bridge Phase 1 test scaffold", "[ai_bridge]") {
    auto reg = yr::ai_bridge::create_mcp_registry();
    REQUIRE(reg != nullptr);
}
