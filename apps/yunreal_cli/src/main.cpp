#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <cstdlib>
#include <glaze/glaze.hpp>
#include <iostream>
#include <span>
#include <string>
#include <string_view>

namespace {

void print_usage() {
    std::cout << "yunreal_cli - YunReal Engine Command Line Interface\n\n"
              << "Usage: yunreal_cli <subcommand> [options]\n\n"
              << "Subcommands:\n"
              << "  validate  --scene <path>                              Validate a scene file\n"
              << "  inspect   --scene <path> [--query <q>]                Inspect entities/components as JSON\n"
              << "  diff      --candidate <png> --golden <png> [--threshold <0.99>]\n"
              << "                                                        Compare two images with SSIM/PSNR\n"
              << "  render    --scene <path> --out <dir> [--width 640] [--height 360] [--aov lit]\n"
              << "                                                        Headless AOV capture / render\n"
              << "  mcp                                                   Start JSON-RPC 2.0 MCP server loop\n"
              << "  --help, -h                                            Show this help message\n";
}

int handle_validate(std::span<std::string_view> args) {
    std::string scene_path;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--scene" && i + 1 < args.size()) {
            scene_path = std::string(args[++i]);
        }
    }

    if (scene_path.empty()) {
        std::cerr << "Error: --scene <path> is required for validate.\n";
        return 1;
    }

    yr::ecs::World world;
    auto res = yr::ecs::load_scene_file(world, scene_path);
    if (!res) {
        std::string err_msg;
        (void)glz::write_json(res.error().message, err_msg);
        std::cout << "{\"ok\":false,\"scene\":\"" << scene_path << "\",\"error\":" << err_msg
                  << "}\n";
        return 1;
    }

    std::cout << "{\"ok\":true,\"scene\":\"" << scene_path << "\"}\n";
    return 0;
}

int handle_inspect(std::span<std::string_view> args) {
    std::string scene_path;
    std::string query;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--scene" && i + 1 < args.size()) {
            scene_path = std::string(args[++i]);
        } else if (args[i] == "--query" && i + 1 < args.size()) {
            query = std::string(args[++i]);
        }
    }

    if (scene_path.empty()) {
        std::cerr << "Error: --scene <path> is required for inspect.\n";
        return 1;
    }

    yr::ecs::World world;
    (void)yr::ecs::load_scene_file(world, scene_path);

    auto inspect_res = yr::ecs::inspect_world_json(world, query);
    if (!inspect_res && inspect_res.error().code == yr::ErrorCode::NotImplemented) {
        inspect_res = world.export_world_json();
    }

    if (!inspect_res) {
        std::cerr << "Inspection failed: " << inspect_res.error().message << '\n';
        return 1;
    }

    std::cout << *inspect_res << '\n';
    return 0;
}

int handle_diff(std::span<std::string_view> args) {
    std::string candidate_path;
    std::string golden_path;
    yr::f64 threshold = 0.99;

    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--candidate" && i + 1 < args.size()) {
            candidate_path = std::string(args[++i]);
        } else if (args[i] == "--golden" && i + 1 < args.size()) {
            golden_path = std::string(args[++i]);
        } else if (args[i] == "--threshold" && i + 1 < args.size()) {
            threshold = std::strtod(std::string(args[++i]).c_str(), nullptr);
        }
    }

    if (candidate_path.empty() || golden_path.empty()) {
        std::cerr << "Error: --candidate and --golden arguments are required for diff.\n";
        return 1;
    }

    auto diff_res = yr::ai_bridge::compare_png_files(candidate_path, golden_path, threshold);
    if (!diff_res) {
        std::string err_msg;
        (void)glz::write_json(diff_res.error().message, err_msg);
        std::cout << "{\"ok\":false,\"error\":" << err_msg << "}\n";
        return 1;
    }

    std::string out;
    if (glz::write_json(*diff_res, out)) {
        std::cerr << "Failed to serialize diff result to JSON.\n";
        return 1;
    }

    std::cout << out << '\n';
    return diff_res->passed ? 0 : 2;
}

int handle_render(std::span<std::string_view> args) {
    std::string scene_path;
    std::string out_dir;
    yr::u32 width = 640;
    yr::u32 height = 360;
    std::string aov = "lit";

    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--scene" && i + 1 < args.size()) {
            scene_path = std::string(args[++i]);
        } else if (args[i] == "--out" && i + 1 < args.size()) {
            out_dir = std::string(args[++i]);
        } else if (args[i] == "--width" && i + 1 < args.size()) {
            width = static_cast<yr::u32>(std::strtoul(std::string(args[++i]).c_str(), nullptr, 10));
        } else if (args[i] == "--height" && i + 1 < args.size()) {
            height = static_cast<yr::u32>(std::strtoul(std::string(args[++i]).c_str(), nullptr, 10));
        } else if (args[i] == "--aov" && i + 1 < args.size()) {
            aov = std::string(args[++i]);
        }
    }

    if (scene_path.empty() || out_dir.empty()) {
        std::cerr << "Error: --scene and --out arguments are required for render.\n";
        return 1;
    }

    auto rhi_res = yr::rhi::create_rhi_device(yr::rhi::RhiDeviceDesc{
        .headless = true,
    });
    auto compiler_res = yr::asset::create_slang_compiler();

    if (!rhi_res || !compiler_res) {
        std::cout << "{\"ok\":false,\"status\":\"stub\",\"scene\":\"" << scene_path
                  << "\",\"width\":" << width << ",\"height\":" << height << ",\"aov\":\"" << aov
                  << "\",\"message\":\"RHI or Asset compiler not implemented in Phase 1 stub.\"}\n";
        return 0;
    }

    std::cout << "{\"ok\":true,\"status\":\"ready\",\"scene\":\"" << scene_path
              << "\",\"out\":\"" << out_dir << "\"}\n";
    return 0;
}

int handle_mcp() {
    yr::ecs::World world;
    auto registry = yr::ai_bridge::create_mcp_registry();
    yr::ai_bridge::register_default_tools(*registry, world);
    yr::ai_bridge::run_mcp_stdio_loop(*registry, std::cin, std::cout);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    yr::init_logging("yunreal_cli", yr::LogLevel::Info);

    if (argc < 2) {
        print_usage();
        return 0;
    }

    const std::string_view subcommand = argv[1];
    if (subcommand == "--help" || subcommand == "-h") {
        print_usage();
        return 0;
    }

    std::vector<std::string_view> sub_args;
    sub_args.reserve(static_cast<size_t>(argc - 2));
    for (int i = 2; i < argc; ++i) {
        sub_args.emplace_back(argv[i]);
    }

    if (subcommand == "validate") {
        return handle_validate(sub_args);
    }
    if (subcommand == "inspect") {
        return handle_inspect(sub_args);
    }
    if (subcommand == "diff") {
        return handle_diff(sub_args);
    }
    if (subcommand == "render") {
        return handle_render(sub_args);
    }
    if (subcommand == "mcp") {
        return handle_mcp();
    }

    std::cerr << "Unknown subcommand: " << subcommand << "\n\n";
    print_usage();
    return 1;
}
