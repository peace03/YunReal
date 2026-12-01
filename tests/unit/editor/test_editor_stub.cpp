#include <catch2/catch_test_macros.hpp>

#include "yunreal/runtime/engine_runtime.hpp"

#include <imgui.h>
#include <ImGuizmo.h>

TEST_CASE("Editor stub: Dear ImGui docking and ImGuizmo context initialization", "[editor][stub]") {
    IMGUI_CHECKVERSION();
    ImGuiContext* ctx = ImGui::CreateContext();
    REQUIRE(ctx != nullptr);

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    CHECK((io.ConfigFlags & ImGuiConfigFlags_DockingEnable) != 0);

    ImGuizmo::SetImGuiContext(ctx);
    ImGuizmo::Enable(true);

    ImGui::DestroyContext(ctx);

    yr::runtime::EngineRuntime runtime;
    CHECK_FALSE(runtime.is_initialized());
    CHECK(runtime.mcp_registry().list_tools().size() == 9u);
}
