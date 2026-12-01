#include "player_app.hpp"
#include "player_options.hpp"
#include "yunreal/core/log.hpp"

#include <exception>
#include <iostream>

int main(int argc, char** argv) {
    try {
        auto opts_res = yr::player::parse_player_options(argc, argv);
        if (!opts_res) {
            std::cerr << "Error: " << opts_res.error().message << "\n\n";
            yr::player::print_player_usage();
            return 1;
        }

        // Keep stdout clean for JSON-RPC 2.0 frames in MCP mode.
        const yr::LogLevel log_level =
            opts_res->mcp_mode ? yr::LogLevel::Error : yr::LogLevel::Info;
        yr::init_logging("yunreal_player", log_level);

        return yr::player::run_player_app(*opts_res);
    } catch (const std::exception& e) {
        std::cerr << "Unhandled exception: " << e.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "Unhandled unknown exception.\n";
        return 1;
    }
}
