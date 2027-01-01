#include "cmd_asset_import.hpp"
#include "cmd_pak.hpp"
#include "cmd_compare.hpp"
#include "cmd_polyhaven.hpp"
#include "cmd_project.hpp"
#include "cmd_texture.hpp"
#include "cmd_trellis.hpp"
#include "cmd_vt.hpp"
#include "headless_renderer.hpp"
#include "hlod_baker.hpp"
#if YR_HAS_VFX_REVIEW
#include "vfx_review_sheet.hpp"
#endif
#if YR_HAS_PORTRAIT_REVIEW
#include "portrait_review.hpp"
#endif
#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <glaze/glaze.hpp>
#include <iostream>
#include <limits>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

[[nodiscard]] bool parse_u32_range(std::string_view sv,
                                   yr::u32 min_val,
                                   yr::u32 max_val,
                                   yr::u32& out_val) noexcept {
    if (sv.empty()) {
        return false;
    }
    yr::u32 parsed = 0;
    const char* begin = sv.data();
    const char* end = sv.data() + sv.size();
    const auto res = std::from_chars(begin, end, parsed, 10);
    if (res.ec != std::errc{} || res.ptr != end) {
        return false;
    }
    if (parsed < min_val || parsed > max_val) {
        return false;
    }
    out_val = parsed;
    return true;
}

[[nodiscard]] bool parse_finite_f64(std::string_view sv, yr::f64& out_val) noexcept {
    if (sv.empty()) {
        return false;
    }
    const std::string buf(sv);
    errno = 0;
    char* end_ptr = nullptr;
    const yr::f64 parsed = std::strtod(buf.c_str(), &end_ptr);
    if (errno == ERANGE || end_ptr != buf.c_str() + buf.size() || !std::isfinite(parsed)) {
        return false;
    }
    out_val = parsed;
    return true;
}

void print_usage() {
    std::cout << "yunreal_cli - YunReal Engine Command Line Interface\n\n"
              << "Usage: yunreal_cli <subcommand> [options]\n\n"
              << "Subcommands:\n"
              << "  validate  --scene <path>                              Validate a scene file\n"
              << "  inspect   --scene <path> [--query <q>]                Inspect entities/components as JSON\n"
              << "  diff      --candidate <png> --golden <png> [--threshold <0.99>]\n"
              << "                                                        Compare two images with SSIM/PSNR\n"
              << "  compare-html <left.png> <right.png> --out <page.html> [--title <text>] [--left-label <text>]\n"
              << "            [--right-label <text>] [--position <0..100>]  Offline page with a draggable divider\n"
              << "  render    --scene <path> --out <dir> [--width 640] [--height 360] [--aov lit]\n"
              << "                                                        Headless AOV capture / render\n"
              << "  asset     import <gltf> --out <dir> [--name <id>] [--target-height <m>]\n"
              << "            [--no-bottom-pivot] [--no-collider]          Import glTF into prefab + report\n"
              << "  hlod      bake --scene <path> [--tile-size 64] [--max-atlas 4096] [--ratio 0.25]\n"
              << "            [--masked-ratio 1.0]\n"
              << "                                                        Bake World Partition HLOD meshes + atlases\n"
              << "  texture   compress <image> --out <file.dds> --format bc7|bc7-srgb|bc5 [--no-mips]\n"
              << "  trellis   import <glb> --out <dir> [--max-triangles <n>] [--albedo <png>] [--normal <png>] ...\n"
              << "                                                        Generated PBR .glb -> budgeted mesh + BC5/BC7 DDS + material\n"
              << "  vt        build <image> --out <pack.yun.vt> [--size <128*2^k>]\n"
              << "                                                        Image -> SVT page pack (Terrain.virtual_texture_pack)\n"
              << "  vfx-review <recipe.json> --out <dir> [--width 384] [--height 216] [--fps 25] [--seed <u64>]\n"
              << "             [--cost-width 1600] [--cost-height 900] [--golden <dir>]\n"
              << "             [--p2 [--tier low|medium|high]]  (P2 quality floor; exit 2 when a gate fails)\n"
              << "             [--style realistic|toon] [--camera review|topdown|fps]  (P3 profiles)\n"
              << "                                                        Render a VFX recipe review sheet (stills, GIF, cost)\n"
              << "  vfx-lint  <recipe.json> [--style realistic|toon]      Lint a VFX recipe (fix hints; exit 2 on errors)\n"
              << "  portrait-review --views <views.json> --out <dir> [...]  Experiment E1: headless portrait stills + cost\n"
              << "  project   new <dir> [--name <name>] [--engine-root <path>]\n"
              << "                                                        Create an external game project\n"
              << "  pak       <keygen|cook|verify|inspect|bench> ...      Signed .pak VFS packaging & GPU GDeflate\n"
              << "  polyhaven <search|fetch <id>|--clean-cache>           Poly Haven CC0 scans (Powered by Poly Haven)\n"
              << "  mcp       [--allowed-root <path>]...                  Start JSON-RPC 2.0 MCP server loop\n"
              << "                                                        (repeatable; restricts tool paths)\n"
              << "  --help, -h                                            Show this help message\n";
}

int handle_validate(std::span<std::string_view> args) {
    std::string scene_path;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--scene") {
            if (i + 1 >= args.size()) {
                std::cerr << "Error: --scene requires a value.\n";
                return 1;
            }
            scene_path = std::string(args[++i]);
        } else {
            std::cerr << "Error: unknown argument for validate: " << args[i] << '\n';
            return 1;
        }
    }

    if (scene_path.empty()) {
        std::cerr << "Error: --scene <path> is required for validate.\n";
        return 1;
    }

    std::string scene_json;
    (void)glz::write_json(scene_path, scene_json);

    yr::ecs::World world;
    auto res = yr::ecs::load_scene_file(world, path_from_utf8(scene_path));
    if (!res) {
        std::string err_msg;
        (void)glz::write_json(res.error().message, err_msg);
        std::cout << "{\"ok\":false,\"scene\":" << scene_json << ",\"error\":" << err_msg << "}\n";
        return 1;
    }

    std::cout << "{\"ok\":true,\"scene\":" << scene_json << "}\n";
    return 0;
}

int handle_inspect(std::span<std::string_view> args) {
    std::string scene_path;
    std::string query;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--scene") {
            if (i + 1 >= args.size()) {
                std::cerr << "Error: --scene requires a value.\n";
                return 1;
            }
            scene_path = std::string(args[++i]);
        } else if (args[i] == "--query") {
            if (i + 1 >= args.size()) {
                std::cerr << "Error: --query requires a value.\n";
                return 1;
            }
            query = std::string(args[++i]);
        } else {
            std::cerr << "Error: unknown argument for inspect: " << args[i] << '\n';
            return 1;
        }
    }

    if (scene_path.empty()) {
        std::cerr << "Error: --scene <path> is required for inspect.\n";
        return 1;
    }

    yr::ecs::World world;
    auto load_res = yr::ecs::load_scene_file(world, path_from_utf8(scene_path));
    if (!load_res) {
        std::cerr << "Failed to load scene '" << scene_path << "': "
                  << load_res.error().message << '\n';
        return 1;
    }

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
        if (args[i] == "--candidate") {
            if (i + 1 >= args.size()) {
                std::cerr << "Error: --candidate requires a value.\n";
                return 1;
            }
            candidate_path = std::string(args[++i]);
        } else if (args[i] == "--golden") {
            if (i + 1 >= args.size()) {
                std::cerr << "Error: --golden requires a value.\n";
                return 1;
            }
            golden_path = std::string(args[++i]);
        } else if (args[i] == "--threshold") {
            if (i + 1 >= args.size()) {
                std::cerr << "Error: --threshold requires a value.\n";
                return 1;
            }
            if (!parse_finite_f64(args[++i], threshold)) {
                std::cerr << "Error: invalid --threshold value.\n";
                return 1;
            }
        } else {
            std::cerr << "Error: unknown argument for diff: " << args[i] << '\n';
            return 1;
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
    std::string aov_arg = "lit";

    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--scene") {
            if (i + 1 >= args.size()) {
                std::cerr << "Error: --scene requires a value.\n";
                return 1;
            }
            scene_path = std::string(args[++i]);
        } else if (args[i] == "--out") {
            if (i + 1 >= args.size()) {
                std::cerr << "Error: --out requires a value.\n";
                return 1;
            }
            out_dir = std::string(args[++i]);
        } else if (args[i] == "--width") {
            if (i + 1 >= args.size()) {
                std::cerr << "Error: --width requires a value.\n";
                return 1;
            }
            if (!parse_u32_range(args[++i], 1, 16384, width)) {
                std::cerr << "Error: --width must be an integer in [1, 16384].\n";
                return 1;
            }
        } else if (args[i] == "--height") {
            if (i + 1 >= args.size()) {
                std::cerr << "Error: --height requires a value.\n";
                return 1;
            }
            if (!parse_u32_range(args[++i], 1, 16384, height)) {
                std::cerr << "Error: --height must be an integer in [1, 16384].\n";
                return 1;
            }
        } else if (args[i] == "--aov") {
            if (i + 1 >= args.size()) {
                std::cerr << "Error: --aov requires a value.\n";
                return 1;
            }
            aov_arg = std::string(args[++i]);
        } else {
            std::cerr << "Error: unknown argument for render: " << args[i] << '\n';
            return 1;
        }
    }

    if (scene_path.empty() || out_dir.empty()) {
        std::cerr << "Error: --scene and --out arguments are required for render.\n";
        return 1;
    }

    std::vector<std::string> aovs;
    std::stringstream ss(aov_arg);
    std::string item;
    while (std::getline(ss, item, ',')) {
        if (!item.empty()) {
            aovs.push_back(item);
        }
    }

    yr::ai_bridge::AovCaptureRequest req{
        .scene_path = scene_path,
        .width = width,
        .height = height,
        .aovs = std::move(aovs),
        .output_dir = out_dir,
    };
    yr::ai_bridge::FrameReport report;
    auto res = yr::cli::render_scene_headless_aovs(req, &report);
    if (!res) {
        std::string err_msg;
        (void)glz::write_json(res.error().message, err_msg);
        std::cout << "{\"ok\":false,\"error\":" << err_msg << "}\n";
        return 1;
    }

    std::string outputs_json;
    (void)glz::write_json(*res, outputs_json);
    const std::u8string u8_report = (path_from_utf8(out_dir) / "frame_report.json").u8string();
    const std::string report_path(reinterpret_cast<const char*>(u8_report.data()), u8_report.size());
    std::string report_path_json;
    (void)glz::write_json(report_path, report_path_json);
    std::cout << "{\"ok\":true,\"validation_errors\":" << report.validation_errors
              << ",\"validation_layer_active\":" << (report.validation_layer_active ? "true" : "false")
              << ",\"total_gpu_ms\":" << report.total_gpu_ms
              << ",\"outputs\":" << outputs_json
              << ",\"frame_report\":" << report_path_json << "}\n";
    return report.validation_errors == 0 ? 0 : 2;
}

int handle_mcp(std::span<std::string_view> args) {
    yr::ecs::World world;
    yr::ai_bridge::McpEngineHooks hooks;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] != "--allowed-root") {
            std::cerr << "Error: unknown argument for mcp: " << args[i] << '\n';
            return 1;
        }
        if (i + 1 >= args.size() || args[i + 1].empty()) {
            std::cerr << "Error: --allowed-root requires a value.\n";
            return 1;
        }
        // argv is in the ANSI code page on Windows, so use the narrow path constructor.
        hooks.allowed_path_roots.emplace_back(args[++i]);
    }
    hooks.capture_aov = [](const yr::ai_bridge::AovCaptureRequest& req) {
        return yr::cli::render_scene_headless_aovs(req, nullptr);
    };
    hooks.profile_frame = [](yr::u32 /*frames*/, std::string_view /*camera*/)
        -> yr::Result<yr::ai_bridge::FrameReport> {
        return yr::ai_bridge::FrameReport{};
    };
    auto registry = yr::ai_bridge::create_mcp_registry();
    yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));
    yr::ai_bridge::run_mcp_stdio_loop(*registry, std::cin, std::cout);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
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
        if (subcommand == "compare-html") {
            return yr::cli::handle_compare_html(sub_args);
        }
        if (subcommand == "render") {
            return handle_render(sub_args);
        }
        if (subcommand == "asset") {
            return yr::cli::handle_asset(sub_args);
        }
        if (subcommand == "polyhaven") {
            return yr::cli::handle_polyhaven(sub_args);
        }
        if (subcommand == "hlod") {
            return yr::cli::handle_hlod(sub_args);
        }
        if (subcommand == "texture") {
            return yr::cli::handle_texture(sub_args);
        }
        if (subcommand == "trellis") {
            return yr::cli::handle_trellis(sub_args);
        }
        if (subcommand == "vt") {
            return yr::cli::handle_vt(sub_args);
        }
#if YR_HAS_VFX_REVIEW
        if (subcommand == "vfx-review") {
            return yr::cli::handle_vfx_review(sub_args);
        }
        if (subcommand == "vfx-lint") {
            return yr::cli::handle_vfx_lint(sub_args);
        }
#endif
#if YR_HAS_PORTRAIT_REVIEW
        if (subcommand == "portrait-review") {
            return yr::cli::handle_portrait_review(sub_args);
        }
#endif
        if (subcommand == "project") {
            return yr::cli::handle_project(sub_args);
        }
        if (subcommand == "pak") {
            return yr::cli::handle_pak(sub_args);
        }
        if (subcommand == "mcp") {
            return handle_mcp(sub_args);
        }

        std::cerr << "Unknown subcommand: " << subcommand << "\n\n";
        print_usage();
        return 1;
    } catch (const std::exception& e) {
        std::cerr << "Unhandled exception: " << e.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "Unhandled unknown exception.\n";
        return 1;
    }
}
