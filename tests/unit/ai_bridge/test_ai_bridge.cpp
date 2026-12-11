#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/ecs/world.hpp"
#include "test_temp.hpp"

#include <filesystem>
#include <glaze/glaze.hpp>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace {

yr::asset::ImageRgba8 make_test_pattern(yr::u32 width, yr::u32 height) {
    yr::asset::ImageRgba8 img{
        .width = width,
        .height = height,
        .pixels = std::vector<yr::u8>(static_cast<size_t>(width) * height * 4, 0),
    };

    for (yr::u32 y = 0; y < height; ++y) {
        for (yr::u32 x = 0; x < width; ++x) {
            const size_t idx = (static_cast<size_t>(y) * width + x) * 4;
            img.pixels[idx] = static_cast<yr::u8>((x * 255) / (width > 1 ? width - 1 : 1));
            img.pixels[idx + 1] = static_cast<yr::u8>((y * 255) / (height > 1 ? height - 1 : 1));
            img.pixels[idx + 2] = static_cast<yr::u8>((x + y) % 256);
            img.pixels[idx + 3] = 255;
        }
    }
    return img;
}

} // namespace

TEST_CASE("Image Diff: compare_images_rgba8 metrics and validation", "[ai_bridge][diff]") {
    SECTION("Identical images produce SSIM == 1.0, PSNR >= 99.0, zero error") {
        const auto img = make_test_pattern(16, 16);
        auto res = yr::ai_bridge::compare_images_rgba8(img, img, 0.99);

        REQUIRE(res.has_value());
        REQUIRE(res->passed == true);
        REQUIRE(res->ssim == 1.0);
        REQUIRE(res->psnr >= 99.0);
        REQUIRE(res->flip_mean == 0.0);
        REQUIRE(res->flip_max == 0.0);
    }

    SECTION("Modified image produces SSIM < 0.99 and failed outcome") {
        const auto golden = make_test_pattern(16, 16);
        auto candidate = golden;

        // Invert half of the candidate pixels
        for (size_t i = 0; i < candidate.pixels.size() / 2; ++i) {
            candidate.pixels[i] = static_cast<yr::u8>(255 - candidate.pixels[i]);
        }

        auto res = yr::ai_bridge::compare_images_rgba8(candidate, golden, 0.99);
        REQUIRE(res.has_value());
        REQUIRE(res->passed == false);
        REQUIRE(res->ssim < 0.99);
        REQUIRE(res->flip_mean > 0.0);
        REQUIRE(res->flip_max > 0.0);
    }

    SECTION("Invalid and mismatched image arguments fail cleanly") {
        const auto valid = make_test_pattern(8, 8);

        yr::asset::ImageRgba8 zero_dim{.width = 0, .height = 8, .pixels = {}};
        auto res1 = yr::ai_bridge::compare_images_rgba8(zero_dim, valid);
        REQUIRE(!res1.has_value());
        REQUIRE(res1.error().code == yr::ErrorCode::InvalidArgument);

        const auto diff_dim = make_test_pattern(8, 16);
        auto res2 = yr::ai_bridge::compare_images_rgba8(diff_dim, valid);
        REQUIRE(!res2.has_value());
        REQUIRE(res2.error().code == yr::ErrorCode::InvalidArgument);

        auto corrupt_buf = valid;
        corrupt_buf.pixels.pop_back();
        auto res3 = yr::ai_bridge::compare_images_rgba8(corrupt_buf, valid);
        REQUIRE(!res3.has_value());
        REQUIRE(res3.error().code == yr::ErrorCode::InvalidArgument);
    }
}

TEST_CASE("MCP Server: Tool Registry and JSON-RPC 2.0 dispatch", "[ai_bridge][mcp]") {
    yr::ecs::World world;
    auto reg = yr::ai_bridge::create_mcp_registry();
    REQUIRE(reg != nullptr);

    yr::ai_bridge::McpEngineHooks hooks{};
    hooks.profile_frame = [](yr::u32 /*frames*/, std::string_view /*camera*/)
        -> yr::Result<yr::ai_bridge::FrameReport> {
        return yr::ai_bridge::FrameReport{
            .frame_index = 42,
            .width = 1920,
            .height = 1080,
            .total_cpu_ms = 1.25,
            .total_gpu_ms = 3.5,
            .vram_used_mb = 512.0,
            .validation_errors = 0,
        };
    };

    hooks.capture_aov = [](const yr::ai_bridge::AovCaptureRequest&)
        -> yr::Result<std::vector<std::string>> {
        return std::vector<std::string>{"out/lit.png", "out/normals.png"};
    };

    yr::ai_bridge::register_default_tools(*reg, world, hooks);

    SECTION("initialize method returns protocol and server info") {
        const std::string req = R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})";
        const std::string resp = yr::ai_bridge::handle_json_rpc_message(*reg, req);

        REQUIRE(resp.find(R"("id":1)") != std::string::npos);
        REQUIRE(resp.find("protocolVersion") != std::string::npos);
        REQUIRE(resp.find("yunreal-mcp") != std::string::npos);
        REQUIRE(resp.find("0.1.0") != std::string::npos);
    }

    SECTION("notifications/initialized returns valid acknowledgment") {
        const std::string req = R"({"jsonrpc":"2.0","id":2,"method":"notifications/initialized"})";
        const std::string resp = yr::ai_bridge::handle_json_rpc_message(*reg, req);

        REQUIRE(resp.find(R"("id":2)") != std::string::npos);
        REQUIRE(resp.find(R"("result":{})") != std::string::npos);
    }

    SECTION("tools/list enumerates all 7 canonical default tools") {
        const std::string req = R"({"jsonrpc":"2.0","id":3,"method":"tools/list"})";
        const std::string resp = yr::ai_bridge::handle_json_rpc_message(*reg, req);

        REQUIRE(resp.find("scene.load") != std::string::npos);
        REQUIRE(resp.find("scene.inspect") != std::string::npos);
        REQUIRE(resp.find("scene.patch") != std::string::npos);
        REQUIRE(resp.find("render.capture_aov") != std::string::npos);
        REQUIRE(resp.find("render.profile_frame") != std::string::npos);
        REQUIRE(resp.find("render.compare_golden") != std::string::npos);
        REQUIRE(resp.find("shader.recompile") != std::string::npos);
    }

    SECTION("tools/call invokes render.profile_frame and render.capture_aov hooks") {
        const std::string prof_req =
            R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"render.profile_frame","arguments":{"frames":1}}})";
        const std::string prof_resp = yr::ai_bridge::handle_json_rpc_message(*reg, prof_req);
        REQUIRE(prof_resp.find(R"("isError":false)") != std::string::npos);
        REQUIRE(prof_resp.find("1920") != std::string::npos);

        const std::string cap_req =
            R"({"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"render.capture_aov","arguments":{"scene_path":"test.scene","output_dir":"out"}}})";
        const std::string cap_resp = yr::ai_bridge::handle_json_rpc_message(*reg, cap_req);
        REQUIRE(cap_resp.find(R"("isError":false)") != std::string::npos);
        REQUIRE(cap_resp.find("out/lit.png") != std::string::npos);
    }

    SECTION("tools/call invokes scene.inspect against world entities") {
        world.create_entity("MainCamera");
        const std::string insp_req =
            R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"scene.inspect","arguments":{}}})";
        const std::string insp_resp = yr::ai_bridge::handle_json_rpc_message(*reg, insp_req);
        REQUIRE(insp_resp.find(R"("isError":false)") != std::string::npos);
        REQUIRE(insp_resp.find("MainCamera") != std::string::npos);
    }

    SECTION("Malformed requests produce standard JSON-RPC 2.0 error codes") {
        const std::string malformed = "NOT_VALID_JSON";
        const std::string resp1 = yr::ai_bridge::handle_json_rpc_message(*reg, malformed);
        REQUIRE(resp1.find("-32700") != std::string::npos);

        const std::string unknown_method =
            R"({"jsonrpc":"2.0","id":7,"method":"invalid/unknown_service"})";
        const std::string resp2 = yr::ai_bridge::handle_json_rpc_message(*reg, unknown_method);
        REQUIRE(resp2.find("-32601") != std::string::npos);

        const std::string missing_name =
            R"({"jsonrpc":"2.0","id":8,"method":"tools/call","params":{}})";
        const std::string resp3 = yr::ai_bridge::handle_json_rpc_message(*reg, missing_name);
        REQUIRE(resp3.find("-32602") != std::string::npos);
    }
}

TEST_CASE("MCP Server: run_mcp_stdio_loop stream processing", "[ai_bridge][mcp][stream]") {
    yr::ecs::World world;
    auto reg = yr::ai_bridge::create_mcp_registry();
    yr::ai_bridge::register_default_tools(*reg, world);

    std::istringstream in(
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\"}\n"
        "\n"
        "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}\n");
    std::ostringstream out;

    yr::ai_bridge::run_mcp_stdio_loop(*reg, in, out);

    const std::string output = out.str();
    REQUIRE(!output.empty());

    // Expecting 2 output lines for 2 valid requests
    size_t line_count = 0;
    std::istringstream out_lines(output);
    std::string line;
    while (std::getline(out_lines, line)) {
        if (!line.empty()) {
            ++line_count;
        }
    }
    REQUIRE(line_count == 2);
    REQUIRE(output.find(R"("id":1)") != std::string::npos);
    REQUIRE(output.find(R"("id":2)") != std::string::npos);
}

TEST_CASE("MCP JSON-RPC hardening and block SSIM regression tests",
          "[ai_bridge][mcp][diff][regression]") {
    SECTION("Notifications without id produce empty response and wrong version/batch return -32600") {
        yr::ecs::World world;
        auto reg = yr::ai_bridge::create_mcp_registry();
        yr::ai_bridge::register_default_tools(*reg, world);

        const std::string notif_init = R"({"jsonrpc":"2.0","method":"notifications/initialized"})";
        REQUIRE(yr::ai_bridge::handle_json_rpc_message(*reg, notif_init).empty());

        const std::string notif_unknown = R"({"jsonrpc":"2.0","method":"custom/notify"})";
        REQUIRE(yr::ai_bridge::handle_json_rpc_message(*reg, notif_unknown).empty());

        const std::string bad_ver = R"({"jsonrpc":"1.0","id":9,"method":"ping"})";
        REQUIRE(yr::ai_bridge::handle_json_rpc_message(*reg, bad_ver).find("-32600") !=
                std::string::npos);

        const std::string batch_req = R"([{"jsonrpc":"2.0","id":1,"method":"ping"}])";
        REQUIRE(yr::ai_bridge::handle_json_rpc_message(*reg, batch_req).find("-32600") !=
                std::string::npos);

        const std::string ping_req = R"({"jsonrpc":"2.0","id":10,"method":"ping"})";
        const std::string ping_resp = yr::ai_bridge::handle_json_rpc_message(*reg, ping_req);
        REQUIRE(ping_resp.find(R"("id":10)") != std::string::npos);
        REQUIRE(ping_resp.find(R"("result":{})") != std::string::npos);
    }

    SECTION("Unknown tool call returns -32602 and throwing handler is safely caught") {
        yr::ecs::World world;
        auto reg = yr::ai_bridge::create_mcp_registry();
        yr::ai_bridge::register_default_tools(*reg, world);
        reg->register_tool(
            yr::ai_bridge::McpToolInfo{.name = "test.throw", .description = "Throws"},
            [](std::string_view) -> yr::Result<std::string> {
                throw std::runtime_error("boom");
            });

        const std::string unknown_tool =
            R"({"jsonrpc":"2.0","id":11,"method":"tools/call","params":{"name":"no.such.tool","arguments":{}}})";
        const std::string unknown_resp = yr::ai_bridge::handle_json_rpc_message(*reg, unknown_tool);
        REQUIRE(unknown_resp.find("-32602") != std::string::npos);

        auto direct_res = reg->invoke("test.throw", "{}");
        REQUIRE_FALSE(direct_res.has_value());
        REQUIRE(direct_res.error().code == yr::ErrorCode::Unknown);

        const std::string throw_req =
            R"({"jsonrpc":"2.0","id":12,"method":"tools/call","params":{"name":"test.throw","arguments":{}}})";
        const std::string throw_resp = yr::ai_bridge::handle_json_rpc_message(*reg, throw_req);
        REQUIRE(throw_resp.find(R"("isError":true)") != std::string::npos);
        REQUIRE(throw_resp.find("boom") != std::string::npos);
    }

    SECTION("Image Diff validates ssim_threshold and detects local 8x8 block corruption") {
        const auto golden = make_test_pattern(64, 64);
        REQUIRE_FALSE(yr::ai_bridge::compare_images_rgba8(golden, golden, -0.1).has_value());
        REQUIRE_FALSE(yr::ai_bridge::compare_images_rgba8(golden, golden, 1.5).has_value());
        REQUIRE_FALSE(yr::ai_bridge::compare_images_rgba8(
                          golden, golden, std::numeric_limits<double>::quiet_NaN())
                          .has_value());

        auto modified = golden;
        for (yr::u32 y = 16; y < 24; ++y) {
            for (yr::u32 x = 16; x < 24; ++x) {
                const size_t idx = (static_cast<size_t>(y) * 64 + x) * 4;
                modified.pixels[idx + 0] = static_cast<yr::u8>(255 - modified.pixels[idx + 0]);
                modified.pixels[idx + 1] = static_cast<yr::u8>(255 - modified.pixels[idx + 1]);
                modified.pixels[idx + 2] = static_cast<yr::u8>(255 - modified.pixels[idx + 2]);
            }
        }
        auto diff_res = yr::ai_bridge::compare_images_rgba8(modified, golden, 0.99);
        REQUIRE(diff_res.has_value());
        REQUIRE_FALSE(diff_res->passed);
        REQUIRE(diff_res->ssim < 0.99);
    }
}

TEST_CASE("MCP default tools enforce allowed_path_roots", "[ai_bridge][mcp][security]") {
    namespace fs = std::filesystem;
    const fs::path base = yr::test::unique_temp_path("yr_path_guard_mcp");
    fs::remove_all(base);
    fs::create_directories(base / "root");

    std::vector<std::string> seen; // paths that reached a hook
    const auto record = [&seen](std::string_view p) -> yr::Result<std::string> {
        seen.emplace_back(p);
        return std::string("{}");
    };
    yr::ai_bridge::McpEngineHooks hooks;
    hooks.allowed_path_roots = {base / "root"};
    hooks.load_scene = record;
    hooks.recompile_shader = record;
    hooks.reload_script = record;
    hooks.capture_aov = [&seen](const yr::ai_bridge::AovCaptureRequest& req)
        -> yr::Result<std::vector<std::string>> {
        seen.push_back(req.output_dir);
        return std::vector<std::string>{};
    };
    hooks.compare_golden = [&seen](std::string_view c, std::string_view g, yr::f64,
                                   std::optional<yr::f64>)
        -> yr::Result<yr::ai_bridge::ImageDiffResult> {
        seen.emplace_back(c);
        seen.emplace_back(g);
        return yr::ai_bridge::ImageDiffResult{};
    };

    yr::ecs::World world;
    auto registry = yr::ai_bridge::create_mcp_registry();
    yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));
    const auto call = [&](std::string_view tool, std::string_view params) {
        return registry->invoke(tool, params);
    };
    const auto rejected = [&](std::string_view tool, std::string_view params) {
        const auto res = call(tool, params);
        return !res && res.error().message.find("allowed roots") != std::string::npos;
    };

    SECTION("outside paths never reach a hook") {
        REQUIRE(rejected("scene.load", R"({"scene_path":"../x.json"})"));
        REQUIRE(rejected("scene.patch", R"({"scene_path":"../x.json","patch":[]})"));
        REQUIRE(rejected("scene.patch",
                         R"({"scene_json":"{}","scene_path":"../x.json","patch":[]})"));
        REQUIRE(rejected("render.capture_aov", R"({"output_dir":"../out"})"));
        REQUIRE(rejected("render.capture_aov", R"({"scene_path":"../x.json","output_dir":"o"})"));
        REQUIRE(rejected("render.compare_golden",
                         R"({"candidate_path":"../a.png","golden_path":"b.png"})"));
        REQUIRE(rejected("render.compare_golden",
                         R"({"candidate_path":"a.png","golden_path":"../b.png"})"));
        REQUIRE(rejected("shader.recompile", R"({"shader_path":"../s.slang"})"));
        REQUIRE(rejected("script.reload", R"({"module_path":"../m.ts"})"));
        REQUIRE(seen.empty());
    }
    SECTION("inside paths reach hooks as resolved absolute paths") {
        REQUIRE(call("scene.load", R"({"scene_path":"x.json"})").has_value());
        REQUIRE(call("render.capture_aov", R"({"output_dir":"out"})").has_value());
        REQUIRE(call("render.compare_golden", R"({"candidate_path":"a.png","golden_path":"b.png"})")
                    .has_value());
        REQUIRE(call("shader.recompile", R"({"shader_path":"s.slang"})").has_value());
        REQUIRE(call("script.reload", R"({"module_path":"m.ts"})").has_value());
        REQUIRE(seen.size() == 6);
        for (const auto& p : seen) {
            REQUIRE(fs::path(p).is_absolute());
        }
        // scene.patch has no file hook: an inside path gets past the guard to the file lookup.
        const auto patch = call("scene.patch", R"({"scene_path":"x.json","patch":[]})");
        REQUIRE_FALSE(patch.has_value());
        REQUIRE(patch.error().code == yr::ErrorCode::NotFound);
    }
    SECTION("workflow tools: unbound hooks are unsupported, sim.playtest replay_path is guarded") {
        for (const char* tool : {"scene.place_grounded", "scene.scatter_grounded",
                                 "scene.checkpoint", "scene.rollback", "sim.playtest"}) {
            const auto res = call(tool, "{}");
            REQUIRE_FALSE(res.has_value());
            REQUIRE(res.error().code == yr::ErrorCode::UnsupportedFeature);
        }

        yr::ai_bridge::McpEngineHooks bound;
        bound.allowed_path_roots = {base / "root"};
        std::string seen_params;
        bound.run_playtest = [&seen_params](std::string_view p) -> yr::Result<std::string> {
            seen_params.assign(p);
            return std::string("{}");
        };
        auto reg2 = yr::ai_bridge::create_mcp_registry();
        yr::ai_bridge::register_default_tools(*reg2, world, std::move(bound));
        const auto bad = reg2->invoke("sim.playtest", R"({"replay_path":"../r.json"})");
        REQUIRE_FALSE(bad.has_value());
        REQUIRE(bad.error().code == yr::ErrorCode::InvalidArgument);
        REQUIRE(seen_params.empty());
        REQUIRE(reg2->invoke("sim.playtest", R"({"max_steps":5,"replay_path":"r.json"})")
                    .has_value());
        REQUIRE(seen_params.find("max_steps") != std::string::npos);
        REQUIRE(seen_params.find("root") != std::string::npos); // rewritten to absolute path
    }
    SECTION("\"all\" is passed through") {
        REQUIRE(call("shader.recompile", R"({"shader_path":"all"})").has_value());
        REQUIRE(call("script.reload", R"({"module_path":"all"})").has_value());
        REQUIRE(call("script.reload", "{}").has_value());
        REQUIRE(seen == std::vector<std::string>{"all", "all", "all"});
    }
    fs::remove_all(base);
}
