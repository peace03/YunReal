#include "yunreal/core/log.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <iostream>
#include <string_view>

namespace {

void print_usage() {
    std::cout << "yunreal_player - YunReal Engine Standalone Player (Phase 4)\n\n"
              << "Usage: yunreal_player [options]\n\n"
              << "Options:\n"
              << "  --scene <path>   Load and play a .yun.scene.json scene\n"
              << "  --headless       Run headless simulation without opening a window\n"
              << "  --help, -h       Show this help message\n";
}

} // namespace

int main(int argc, char** argv) {
    yr::init_logging("yunreal_player", yr::LogLevel::Info);

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        }
    }

    yr::runtime::EngineRuntime runtime;
    (void)runtime.is_initialized();

    print_usage();
    return 0;
}
