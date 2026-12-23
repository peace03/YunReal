// Phase G3-a: Runtime MCP integration (`anim_graph.*`) and off-by-default 0-pixel determinism check.

#include "yunreal/runtime/engine_runtime.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace yr;

namespace {

std::vector<u8> read_bytes(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

} // namespace

TEST_CASE("g3a runtime: anim_graph MCP tools drive SkinnedCharacter and off-by-default is 0-pixel identical",
          "[g3a][runtime][gpu]") {
    const std::filesystem::path scene =
        std::filesystem::path(YR_SAMPLES_DIR) / "skyline42" / "skyline42_pose.yun.scene.json";
    REQUIRE(std::filesystem::exists(scene));

    const auto tmp = std::filesystem::temp_directory_path() / "yr_g3a_runtime_test";
    std::filesystem::create_directories(tmp);

    auto run_off_capture = [&](const std::filesystem::path& out_png) {
        runtime::EngineRuntime rt;
        runtime::RuntimeConfig cfg;
        cfg.headless = true;
        cfg.enable_validation = true;
        cfg.width = 320;
        cfg.height = 180;
        cfg.allowed_path_roots = {std::filesystem::path(YR_ROOT_DIR), tmp};
        cfg.writable_roots = {tmp};
        REQUIRE(rt.initialize(cfg));
        REQUIRE(rt.load_scene_file(scene));
        REQUIRE(rt.step_simulation(1u, 1.0f / 60.0f));
        REQUIRE(rt.render_frame());
        REQUIRE(rt.render_frame());
        auto cap = rt.capture_screenshot(320u, 180u, out_png);
        REQUIRE(cap.has_value());
        CHECK(rt.last_frame_stats().validation_errors == 0u);
        rt.shutdown();
    };

    // 1. Off by default: repeated headless renders produce 0-pixel byte-identical PNGs.
    const auto p0 = tmp / "off_a.png";
    const auto p1 = tmp / "off_b.png";
    run_off_capture(p0);
    run_off_capture(p1);
    const auto b0 = read_bytes(p0);
    const auto b1 = read_bytes(p1);
    REQUIRE(!b0.empty());
    CHECK(b0 == b1);

    // 2. Attach AnimGraph via MCP, test blendspace + inertialization + bone mask + IK + root motion + notifies + detach.
    runtime::EngineRuntime rt;
    runtime::RuntimeConfig cfg;
    cfg.headless = true;
    cfg.enable_validation = true;
    cfg.width = 320;
    cfg.height = 180;
    cfg.allowed_path_roots = {std::filesystem::path(YR_ROOT_DIR), tmp};
    cfg.writable_roots = {tmp};
    REQUIRE(rt.initialize(cfg));
    REQUIRE(rt.load_scene_file(scene));
    REQUIRE(rt.render_frame());

    auto& mcp = rt.mcp_registry();
    auto attach = mcp.invoke("anim_graph.attach", R"({"entity":"Pose0Deform","root_motion_enabled":true})");
    REQUIRE(attach.has_value());
    CHECK(attach->find("\"attached\":true") != std::string::npos);

    auto set_walk = mcp.invoke(
        "anim_graph.set",
        R"({"entity":"Pose0Deform","state":"walk","transition_sec":0.25,"transition_mode":"quintic","upper_weight":0.6,"aim_ik":{"name":"head_aim","enabled":true,"target":[0.5,1.7,1.5],"weight":1.0}})");
    REQUIRE(set_walk.has_value());

    for (int f = 0; f < 45; ++f) {
        REQUIRE(rt.step_simulation(1u, 1.0f / 30.0f));
        REQUIRE(rt.render_frame());
    }

    auto st = mcp.invoke("anim_graph.status", R"({"entity":"Pose0Deform"})");
    REQUIRE(st.has_value());
    CHECK(st->find("\"footstep_l\"") != std::string::npos);
    CHECK(st->find("\"footstep_r\"") != std::string::npos);
    CHECK(st->find("\"head_aim\"") != std::string::npos);

    auto seek_r = mcp.invoke("anim_graph.set", R"({"entity":"Pose0Deform","seek_time_s":0.35})");
    REQUIRE(seek_r.has_value());
    REQUIRE(rt.render_frame());

    auto detach = mcp.invoke("anim_graph.detach", R"({"entity":"Pose0Deform"})");
    REQUIRE(detach.has_value());
    CHECK(detach->find("\"attached_count\":0") != std::string::npos);
    CHECK(rt.last_frame_stats().validation_errors == 0u);

    rt.shutdown();
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
}
