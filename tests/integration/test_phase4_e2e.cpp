#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/frame_report.hpp"
#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/runtime/engine_runtime.hpp"
#include "yunreal/core/source_path.hpp"

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace phase4_e2e_detail {

struct RpcTextContent { std::string type; std::string text; };
struct RpcToolResult { std::vector<RpcTextContent> content; bool isError = true; };
struct RpcEnvelope {
    std::string jsonrpc;
    glz::raw_json id;
    std::optional<RpcToolResult> result;
    std::optional<glz::raw_json> error;
};
struct SceneLoadPayload { bool ok = false; std::string scene_path; yr::u64 entity_count = 0; yr::f64 load_ms = 0.0; };
struct ShaderRecompilePayload { bool ok = false; std::string shader_path; yr::u64 bindings = 0; std::string diagnostics; };

} // namespace phase4_e2e_detail

namespace {

using namespace yr;
using namespace phase4_e2e_detail;

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string_view tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("yr_phase4_e2e_" + std::string(tag) + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::string json_str(std::string_view s) {
    std::string encoded;
    REQUIRE_FALSE(glz::write_json(s, encoded));
    return encoded;
}

std::filesystem::path find_repo_file(const std::filesystem::path& rel) {
    std::error_code ec;
    auto search_up = [&](std::filesystem::path cur) -> std::filesystem::path {
        for (int depth = 0; depth < 10 && !cur.empty(); ++depth) {
            if (std::filesystem::exists(cur / rel, ec) && !ec) return (cur / rel).lexically_normal();
            if (cur.parent_path() == cur) break;
            cur = cur.parent_path();
        }
        return {};
    };
    if (auto cwd = std::filesystem::current_path(ec); !ec) {
        if (auto found = search_up(cwd); !found.empty()) return found;
    }
    return search_up(yr::source_path(__FILE__).parent_path());
}

bool is_valid_ts_sdk_dir(const std::filesystem::path& dir) {
    if (dir.empty()) return false;
    std::error_code ec;
    return (std::filesystem::is_regular_file(dir / "node_modules" / "@esbuild" / "win32-x64" / "esbuild.exe", ec) && !ec) ||
           (std::filesystem::is_regular_file(dir / "node_modules" / ".bin" / "esbuild.cmd", ec) && !ec) ||
           (std::filesystem::is_regular_file(dir / "node_modules" / ".bin" / "esbuild", ec) && !ec);
}

std::filesystem::path find_git_common_root(std::filesystem::path cur) {
    std::error_code ec;
    for (int depth = 0; depth < 10 && !cur.empty(); ++depth) {
        const auto git_path = cur / ".git";
        if (std::filesystem::is_regular_file(git_path, ec) && !ec) {
            std::ifstream ifs(git_path);
            std::string line;
            if (std::getline(ifs, line) && line.starts_with("gitdir:")) {
                std::string_view rest(line.data() + 7, line.size() - 7);
                while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) rest.remove_prefix(1);
                while (!rest.empty() && (rest.back() == '\r' || rest.back() == '\n' || rest.back() == ' ')) rest.remove_suffix(1);
                std::filesystem::path gitdir = path_from_utf8(rest);
                if (gitdir.is_relative()) gitdir = (cur / gitdir).lexically_normal();
                for (auto p = gitdir; !p.empty(); p = p.parent_path()) {
                    if (p.filename() == ".git" && p.has_parent_path()) return p.parent_path();
                    if (p == p.parent_path()) break;
                }
            }
            break;
        }
        if (std::filesystem::is_directory(git_path, ec) && !ec) return cur;
        if (cur.parent_path() == cur) break;
        cur = cur.parent_path();
    }
    return {};
}

std::filesystem::path discover_ts_sdk_dir() {
    auto try_base = [](const std::filesystem::path& base) -> std::filesystem::path {
        std::filesystem::path cur = base;
        for (int depth = 0; depth < 10 && !cur.empty(); ++depth) {
            if (is_valid_ts_sdk_dir(cur / "sdk" / "ts")) return (cur / "sdk" / "ts").lexically_normal();
            if (cur.parent_path() == cur) break;
            cur = cur.parent_path();
        }
        if (const auto common = find_git_common_root(base); !common.empty()) {
            if (is_valid_ts_sdk_dir(common / "sdk" / "ts")) return (common / "sdk" / "ts").lexically_normal();
        }
        return {};
    };
    std::error_code ec;
    if (auto cwd = std::filesystem::current_path(ec); !ec) {
        if (auto found = try_base(cwd); !found.empty()) return found;
    }
    return try_base(yr::source_path(__FILE__).parent_path());
}

std::string call_mcp_tool(ai_bridge::IMcpToolRegistry& reg, int id,
                          std::string_view name, std::string_view args_json) {
    const std::string req = R"({"jsonrpc":"2.0","id":)" + std::to_string(id) +
                            R"(,"method":"tools/call","params":{"name":)" + json_str(name) +
                            R"(,"arguments":)" + std::string(args_json) + "}}";
    const std::string raw_resp = ai_bridge::handle_json_rpc_message(reg, req);
    INFO("MCP tool " << name << " response: " << raw_resp);
    RpcEnvelope env{};
    REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(env, raw_resp));
    REQUIRE(env.jsonrpc == "2.0");
    REQUIRE_FALSE(env.error.has_value());
    REQUIRE(env.result.has_value());
    REQUIRE_FALSE(env.result->isError);
    REQUIRE_FALSE(env.result->content.empty());
    return env.result->content.front().text;
}

u64 count_non_black_pixels(const asset::ImageRgba8& img) noexcept {
    u64 count = 0;
    const usize total = static_cast<usize>(img.width) * img.height;
    for (usize i = 0; i < total; ++i) {
        if (img.pixels[i * 4u] > 0u || img.pixels[i * 4u + 1] > 0u || img.pixels[i * 4u + 2] > 0u) ++count;
    }
    return count;
}

#ifdef _WIN32
struct ProcessResult { DWORD exit_code = 1; std::string stdout_text; std::string stderr_text; };

std::string read_pipe_all(HANDLE h) {
    std::string out;
    char buf[4096];
    DWORD n = 0;
    while (ReadFile(h, buf, sizeof(buf), &n, nullptr) && n > 0) out.append(buf, n);
    return out;
}

ProcessResult run_process_windows(const std::filesystem::path& exe, const std::wstring& args) {
    SECURITY_ATTRIBUTES sa{.nLength = sizeof(SECURITY_ATTRIBUTES), .lpSecurityDescriptor = nullptr, .bInheritHandle = TRUE};
    HANDLE out_r = nullptr, out_w = nullptr, err_r = nullptr, err_w = nullptr;
    REQUIRE(CreatePipe(&out_r, &out_w, &sa, 0) != 0);
    REQUIRE(CreatePipe(&err_r, &err_w, &sa, 0) != 0);
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(STARTUPINFOW);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = out_w;
    si.hStdError = err_w;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    std::wstring cmd = L"\"" + exe.wstring() + L"\" " + args;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(out_w);
    CloseHandle(err_w);
    REQUIRE(ok != 0);

    ProcessResult res{};
    std::thread t_out([&] { res.stdout_text = read_pipe_all(out_r); });
    std::thread t_err([&] { res.stderr_text = read_pipe_all(err_r); });
    const DWORD wait_rc = WaitForSingleObject(pi.hProcess, 60000);
    if (wait_rc == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 99);
    t_out.join();
    t_err.join();

    GetExitCodeProcess(pi.hProcess, &res.exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(out_r);
    CloseHandle(err_r);
    REQUIRE(wait_rc == WAIT_OBJECT_0);
    return res;
}
#endif

} // namespace

TEST_CASE("Phase 4 E2E: Vertical Slice 9 MCP tools + deterministic sim + FLIP",
          "[integration][phase4][mcp][gpu]") {
    TempDirGuard tmp("arena_mcp9");
    const auto arena_scene = find_repo_file("samples/03_vertical_slice/scenes/arena.yun.scene.json");
    REQUIRE(std::filesystem::is_regular_file(arena_scene));

    const auto ts_sdk_dir = discover_ts_sdk_dir();
    const bool has_ts_sdk = !ts_sdk_dir.empty();

    runtime::EngineRuntime runtime;
    auto init_res = runtime.initialize({
        .headless = true, .enable_validation = true, .enable_gpu_timestamps = true,
        .enable_rhi = true, .enable_physics = true, .enable_audio = true,
        .enable_animation = true, .enable_scripts = has_ts_sdk,
        .enable_meshlets = true, .enable_rt_gi = true, .enable_particles = true,
        .width = 256, .height = 144, .fixed_dt = 1.0f / 60.0f, .seed = 42,
        .ts_sdk_dir = ts_sdk_dir,
    });
    REQUIRE(init_res.has_value());
    REQUIRE(runtime.rhi_device() != nullptr);
    auto& reg = runtime.mcp_registry();

    // 0. tools/list exposes all 9 canonical MCP tools
    const std::string list_resp = ai_bridge::handle_json_rpc_message(
        reg, R"({"jsonrpc":"2.0","id":1,"method":"tools/list"})");
    for (std::string_view tool : {"scene.load", "scene.inspect", "scene.patch", "render.capture_aov",
                                  "render.profile_frame", "render.compare_golden",
                                  "shader.recompile", "script.reload", "sim.step"}) {
        REQUIRE(list_resp.find(tool) != std::string::npos);
    }

    // 1. scene.load -> scene.inspect (17 entities & components)
    {
        SceneLoadPayload loaded{};
        const std::string load_text = call_mcp_tool(
            reg, 2, "scene.load", R"({"scene_path":)" + json_str(to_utf8(arena_scene)) + "}");
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(loaded, load_text));
        CHECK(loaded.ok);
        REQUIRE(loaded.entity_count == 17u);

        const std::string inspect_text = call_mcp_tool(reg, 3, "scene.inspect", "{}");
        ecs::SceneDocument inspected_doc{};
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(inspected_doc, inspect_text));
        REQUIRE(inspected_doc.entities.size() == 17u);
        for (std::string_view id : {"main_camera", "sun_main", "sky_env", "arena_floor", "hero_drone",
                                    "orb_alpha", "orb_beta", "orb_gamma", "crate_dynamic_a",
                                    "crate_dynamic_b", "arena_rules"}) {
            CHECK(inspect_text.find(id) != std::string::npos);
        }
        CHECK(inspect_text.find("Transform") != std::string::npos);
        CHECK(inspect_text.find("RigidBody") != std::string::npos);
        CHECK(inspect_text.find("ScriptComponent") != std::string::npos);
    }

    // 2. render.capture_aov Frame 1 (lit, albedo, normal, roughness_metallic + optional meshlet/GI)
    const auto frame1_dir = tmp.dir / "frame1";
    {
        std::vector<std::string> aovs = {"lit", "albedo", "normal", "roughness_metallic"};
        const auto& caps = runtime.rhi_device()->capabilities();
        if (caps.mesh_shaders_supported) aovs.push_back("meshlet_id");
        if (caps.ray_query_supported) aovs.push_back("gi_irradiance");
        std::string aovs_json;
        REQUIRE_FALSE(glz::write_json(aovs, aovs_json));
        (void)call_mcp_tool(reg, 4, "render.capture_aov",
                            R"({"width":256,"height":144,"aovs":)" + aovs_json +
                                R"(,"output_dir":)" + json_str(to_utf8(frame1_dir)) + "}");
        for (const auto& aov : aovs) {
            const auto png_path = frame1_dir / (aov + ".png");
            REQUIRE(std::filesystem::is_regular_file(png_path));
            auto img = asset::load_image_rgba8(to_utf8(png_path));
            REQUIRE(img.has_value());
            CHECK(img->width == 256u);
            CHECK(img->height == 144u);
            CHECK(count_non_black_pixels(*img) > 100u);
        }
    }

    // 3. sim.step (steps=30, fixed_dt=1/60, seed=42) + independent determinism check
    {
        runtime::SimStepResult step_a{};
        const std::string step_text = call_mcp_tool(
            reg, 5, "sim.step", R"({"steps":30,"fixed_dt":0.016666667,"seed":42})");
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(step_a, step_text));
        REQUIRE(step_a.steps == 30u);
        REQUIRE(step_a.physics_state_hash != 0u);

        bool crate_a_moved = false, crate_b_moved = false, orb_moved = false, drone_diff = false;
        for (const auto& d : step_a.diffs) {
            if (d.entity == "crate_dynamic_a") crate_a_moved = d.position[1] < d.prev_position[1];
            else if (d.entity == "crate_dynamic_b") crate_b_moved = d.position[1] < d.prev_position[1];
            else if (d.entity == "orb_alpha" || d.entity == "orb_beta" || d.entity == "orb_gamma") orb_moved = true;
            else if (d.entity == "hero_drone") {
                // Script-driven kinematic drone must actually travel its orbit (physics used to
                // overwrite the scripted pose every step when it was a dynamic body).
                const f32 dx = d.position[0] - d.prev_position[0];
                const f32 dz = d.position[2] - d.prev_position[2];
                drone_diff = (dx * dx + dz * dz) > 0.3f * 0.3f;
            }
        }
        CHECK(crate_a_moved);
        CHECK(crate_b_moved);
        if (has_ts_sdk) {
            CHECK(orb_moved);
            CHECK(drone_diff);
        }

        runtime::EngineRuntime det_rt;
        REQUIRE(det_rt.initialize({.headless = true, .enable_rhi = false, .enable_physics = true,
                                   .enable_audio = true, .enable_animation = true,
                                   .enable_scripts = has_ts_sdk, .width = 64, .height = 64,
                                   .fixed_dt = 1.0f / 60.0f, .seed = 42, .ts_sdk_dir = ts_sdk_dir}).has_value());
        REQUIRE(det_rt.load_scene_file(arena_scene).has_value());
        auto step_b = det_rt.step_simulation(30u, 1.0f / 60.0f, 42u);
        REQUIRE(step_b.has_value());
        CHECK(step_b->physics_state_hash == step_a.physics_state_hash);
        CHECK(step_b->diffs.size() == step_a.diffs.size());
        det_rt.shutdown();
    }

    // 4. scene.patch (RFC 6902) atomic Transform patch -> scene.inspect immediate reflection
    {
        auto saved = ecs::save_scene_json(runtime.world());
        REQUIRE(saved.has_value());
        ecs::SceneDocument doc{};
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(doc, *saved));
        std::optional<usize> drone_idx;
        for (usize i = 0; i < doc.entities.size(); ++i) {
            if (doc.entities[i].id == "hero_drone") { drone_idx = i; break; }
        }
        REQUIRE(drone_idx.has_value());

        const std::string idx_s = std::to_string(*drone_idx);
        const std::string patch_args =
            R"({"atomic":true,"patch":[{"op":"replace","path":"/entities/)" + idx_s +
            R"(/components/Transform/position","value":[2.6,2.1,1.2]},{"op":"replace","path":"/entities/)" + idx_s +
            R"(/components/Transform/scale","value":[1.9,1.9,1.9]}]})";
        (void)call_mcp_tool(reg, 6, "scene.patch", patch_args);

        const std::string insp = call_mcp_tool(reg, 7, "scene.inspect", R"({"query":"hero_drone"})");
        CHECK(insp.find("hero_drone") != std::string::npos);
        CHECK(insp.find("2.6") != std::string::npos);
        CHECK(insp.find("2.1") != std::string::npos);
    }

    // 5. render.capture_aov Frame 2 -> render.compare_golden (NVIDIA FLIP)
    const auto frame2_dir = tmp.dir / "frame2";
    {
        (void)call_mcp_tool(reg, 8, "render.capture_aov",
                            R"({"width":256,"height":144,"aovs":["lit"],"output_dir":)" +
                                json_str(to_utf8(frame2_dir)) + "}");
        const std::string f1_png = json_str(to_utf8(frame1_dir / "lit.png"));
        const std::string f2_png = json_str(to_utf8(frame2_dir / "lit.png"));

        ai_bridge::ImageDiffResult self_diff{};
        const std::string self_text = call_mcp_tool(
            reg, 9, "render.compare_golden",
            R"({"candidate_path":)" + f1_png + R"(,"golden_path":)" + f1_png +
                R"(,"ssim_threshold":0.99,"flip_threshold":0.01})");
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(self_diff, self_text));
        CHECK(self_diff.flip_mean == Catch::Approx(0.0).margin(1e-6));
        CHECK(self_diff.passed);

        ai_bridge::ImageDiffResult moved_diff{};
        const std::string moved_text = call_mcp_tool(
            reg, 10, "render.compare_golden",
            R"({"candidate_path":)" + f2_png + R"(,"golden_path":)" + f1_png +
                R"(,"ssim_threshold":0.99,"flip_threshold":0.01})");
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(moved_diff, moved_text));
        CHECK(moved_diff.flip_mean > 0.001);
    }

    // 6. render.profile_frame, shader.recompile, script.reload
    {
        ai_bridge::FrameReport rep{};
        const std::string prof = call_mcp_tool(reg, 11, "render.profile_frame", R"({"frames":1})");
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(rep, prof));
        CHECK(rep.width == 256u);
        CHECK(rep.height == 144u);
        CHECK(rep.validation_errors == 0u);
        CHECK_FALSE(rep.passes.empty());

        ShaderRecompilePayload sh{};
        const std::string sh_text = call_mcp_tool(
            reg, 12, "shader.recompile", R"({"shader_path":"shaders/passes/pbr_forward.slang"})");
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(sh, sh_text));
        CHECK(sh.ok);

        if (has_ts_sdk) {
            runtime::ScriptReloadSummary scr{};
            const std::string scr_text = call_mcp_tool(reg, 13, "script.reload", R"({"module_path":"all"})");
            REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(scr, scr_text));
            CHECK(scr.ok);
            CHECK(scr.reloaded_count >= 1u);
        }
    }

    // 8. Zero Vulkan validation errors
    REQUIRE(runtime.rhi_device()->validation_error_count() == 0u);
    runtime.shutdown();
}

#ifdef _WIN32
TEST_CASE("Phase 4 E2E: yunreal_player headless process execution",
          "[integration][phase4][player][gpu]") {
    TempDirGuard tmp("player_proc");
    const auto arena_scene = find_repo_file("samples/03_vertical_slice/scenes/arena.yun.scene.json");
    REQUIRE(std::filesystem::is_regular_file(arena_scene));

#ifdef YR_PHASE4_PLAYER_EXE
    const std::filesystem::path player_exe = path_from_utf8(YR_PHASE4_PLAYER_EXE);
#else
    const std::filesystem::path player_exe =
        find_repo_file("build/windows-msvc-debug/apps/yunreal_player/yunreal_player.exe");
#endif
    REQUIRE(std::filesystem::is_regular_file(player_exe));

    const auto help_res = run_process_windows(player_exe, L"--help");
    CHECK(help_res.exit_code == 0u);
    CHECK(help_res.stdout_text.find("--headless") != std::string::npos);
    CHECK(help_res.stdout_text.find("--mcp") != std::string::npos);

    const auto out_dir = tmp.dir / "player_out";
    const std::wstring args =
        L"--headless --scene \"" + arena_scene.wstring() +
        L"\" --frames 5 --width 256 --height 144 --aov lit,albedo,depth,physics_colliders --out \"" +
        out_dir.wstring() + L"\"";
    const auto run_res = run_process_windows(player_exe, args);
    INFO("yunreal_player stdout: " << run_res.stdout_text);
    INFO("yunreal_player stderr: " << run_res.stderr_text);
    REQUIRE(run_res.exit_code == 0u);

    for (const char* filename : {"lit.png", "albedo.png", "depth.png", "physics_colliders.png"}) {
        const auto png_path = out_dir / filename;
        REQUIRE(std::filesystem::is_regular_file(png_path));
        auto img = asset::load_image_rgba8(to_utf8(png_path));
        REQUIRE(img.has_value());
        CHECK(img->width == 256u);
        CHECK(img->height == 144u);
        CHECK(count_non_black_pixels(*img) > 50u);
    }

    const auto report_path = out_dir / "frame_report.json";
    REQUIRE(std::filesystem::is_regular_file(report_path));
    std::ifstream ifs(report_path, std::ios::in | std::ios::binary);
    REQUIRE(ifs.is_open());
    const std::string report_text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    ai_bridge::FrameReport report{};
    REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(report, report_text));
    CHECK(report.width == 256u);
    CHECK(report.height == 144u);
    CHECK(report.validation_errors == 0u);
    CHECK_FALSE(report.passes.empty());
}
#endif

TEST_CASE("Phase 4 E2E: drone collects an orb it touches and nothing self-collects",
          "[integration][phase4][gameplay]") {
    const auto arena_scene = find_repo_file("samples/03_vertical_slice/scenes/arena.yun.scene.json");
    REQUIRE(std::filesystem::is_regular_file(arena_scene));
    const auto ts_sdk_dir = discover_ts_sdk_dir();
    if (ts_sdk_dir.empty()) {
        SKIP("TypeScript SDK unavailable; gameplay scripts cannot run.");
    }

    runtime::EngineRuntime rt;
    REQUIRE(rt.initialize({.headless = true, .enable_rhi = false, .enable_physics = true,
                           .enable_audio = false, .enable_animation = false,
                           .enable_scripts = true, .fixed_dt = 1.0f / 60.0f, .seed = 42,
                           .ts_sdk_dir = ts_sdk_dir})
                .has_value());
    REQUIRE(rt.load_scene_file(arena_scene).has_value());

    auto orb_y = [&](const char* id) {
        const flecs::entity e = rt.world().raw().lookup(id);
        REQUIRE(e.is_valid());
        return e.get<ecs::Transform>().position[1];
    };

    // Without input the autopilot orbit must not collect anything (the player has to steer).
    // Full 60 s match on autopilot (sim.step is capped at 10000 steps per call).
    REQUIRE(rt.step_simulation(3600, 1.0f / 60.0f, 42).has_value());
    for (const char* id : {"orb_alpha", "orb_beta", "orb_gamma"}) {
        CHECK(orb_y(id) > 0.0f);
    }

    // Move orb_beta onto the drone's path (the scene rebuild restarts the drone at its spawn).
    auto saved = ecs::save_scene_json(rt.world());
    REQUIRE(saved.has_value());
    ecs::SceneDocument doc{};
    REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(doc, *saved));
    std::optional<usize> beta_idx;
    for (usize i = 0; i < doc.entities.size(); ++i) {
        if (doc.entities[i].id == "orb_beta") beta_idx = i;
    }
    REQUIRE(beta_idx.has_value());
    REQUIRE(rt.patch_scene_atomic(R"([{"op":"replace","path":"/entities/)" +
                                  std::to_string(*beta_idx) +
                                  R"(/components/Transform/position","value":[0.0,1.05,1.4]}])")
                .has_value());

    REQUIRE(rt.step_simulation(3, 1.0f / 60.0f, 42).has_value());
    CHECK(orb_y("orb_beta") < -10.0f);
    CHECK(orb_y("orb_alpha") > 0.0f);
    CHECK(orb_y("orb_gamma") > 0.0f);
}
