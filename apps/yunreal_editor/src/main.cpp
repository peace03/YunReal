#include "yunreal/core/log.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <imgui.h>
#include <ImGuizmo.h>

#include <iostream>
#include <string_view>

namespace {

void print_usage() {
    std::cout << "yunreal_editor - YunReal Engine Collaborative Editor (Phase 4)\n\n"
              << "Usage: yunreal_editor [options]\n\n"
              << "Options:\n"
              << "  --scene <path>   Open a .yun.scene.json file on startup\n"
              << "  --headless       Run without opening a window\n"
              << "  --help, -h       Show this help message\n";
}

} // namespace

int main(int argc, char** argv) {
    yr::init_logging("yunreal_editor", yr::LogLevel::Info);

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        }
    }

    // Verify Dear ImGui docking + ImGuizmo link cleanly into the editor target.
    IMGUI_CHECKVERSION();
    ImGuiContext* ctx = ImGui::CreateContext();
    ImGuizmo::SetImGuiContext(ctx);
    ImGui::DestroyContext(ctx);

    yr::runtime::EngineRuntime runtime;
    (void)runtime.is_initialized();

    print_usage();
    return 0;
}
