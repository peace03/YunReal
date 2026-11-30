#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/core/log.hpp"

#include <iostream>

int main(int argc, char** /*argv*/) {
    yr::init_logging("yunreal_cli", yr::LogLevel::Info);
    if (argc < 2) {
        std::cout << "yunreal_cli (Phase 1 scaffold)\n"
                  << "Usage: yunreal_cli <validate|inspect|diff|render|mcp>\n";
        return 0;
    }
    return 0;
}
