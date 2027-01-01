#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/world.hpp"
#include "yunreal/platform/input_actions.hpp"
#include "yunreal/script/luau_system.hpp"
#include "yunreal/ui/localization.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <map>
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

#if defined(_WIN32) && defined(YR_EXTPROJ_CLI_EXE) && defined(YR_EXTPROJ_PLAYER_EXE)

namespace {

namespace fs = std::filesystem;

/// Removes every junction / symlink below `dir` (the link only) without descending into it.
void unlink_all(const fs::path& dir) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const DWORD attrs = GetFileAttributesW(it->path().c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) continue;
        if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            RemoveDirectoryW(it->path().c_str());
        } else if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            unlink_all(it->path());
        }
    }
}

struct TempDir {
    fs::path dir;
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() / ("yr_extproj_" + std::to_string(stamp));
        fs::create_directories(dir);
    }
    ~TempDir() {
        unlink_all(dir); // a project's .claude/skills is a junction into the engine
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

struct ProcessResult {
    DWORD exit_code = 1;
    std::string out;
    std::string err;
};

std::string read_pipe(HANDLE h) {
    std::string out;
    char buf[4096];
    DWORD n = 0;
    while (ReadFile(h, buf, sizeof(buf), &n, nullptr) && n > 0) out.append(buf, n);
    return out;
}

ProcessResult run(const fs::path& exe, const std::wstring& args) {
    SECURITY_ATTRIBUTES sa{.nLength = sizeof(sa), .lpSecurityDescriptor = nullptr, .bInheritHandle = TRUE};
    HANDLE out_r = nullptr, out_w = nullptr, err_r = nullptr, err_w = nullptr;
    REQUIRE(CreatePipe(&out_r, &out_w, &sa, 0) != 0);
    REQUIRE(CreatePipe(&err_r, &err_w, &sa, 0) != 0);
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = out_w;
    si.hStdError = err_w;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    std::wstring cmd = L"\"" + exe.wstring() + L"\" " + args;
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                   nullptr, nullptr, &si, &pi);
    CloseHandle(out_w);
    CloseHandle(err_w);
    REQUIRE(ok != 0);
    ProcessResult res;
    std::thread t_out([&] { res.out = read_pipe(out_r); });
    std::thread t_err([&] { res.err = read_pipe(err_r); });
    const DWORD wait_rc = WaitForSingleObject(pi.hProcess, 90000);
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

std::string slurp(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

void require_valid_json_no_bom(const fs::path& p) {
    INFO(p.string());
    REQUIRE(fs::is_regular_file(p));
    const std::string text = slurp(p);
    REQUIRE_FALSE(text.starts_with("\xEF\xBB\xBF"));
    glz::generic doc;
    REQUIRE_FALSE(glz::read_json(doc, text));
}

std::wstring quoted(const fs::path& p) { return L"\"" + p.wstring() + L"\""; }

std::string utf8(const fs::path& p) {
    const auto u8 = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

ProcessResult powershell(const std::wstring& args) {
    wchar_t system[MAX_PATH]{};
    REQUIRE(GetSystemDirectoryW(system, MAX_PATH) > 0);
    return run(fs::path(system) / "WindowsPowerShell/v1.0/powershell.exe",
               L"-NoProfile -ExecutionPolicy Bypass " + args);
}

} // namespace

TEST_CASE("NewProject smoke: Korean path, thin launchers, play.luau + frontend, .mcp.json, skills link",
          "[integration][external_project][gpu][newproject]") {
    const fs::path cli = fs::path(YR_EXTPROJ_CLI_EXE);
    const fs::path player = fs::path(YR_EXTPROJ_PLAYER_EXE);
    const fs::path engine = fs::path(YR_EXTPROJ_ENGINE_ROOT);
    const std::wstring preset = player.parent_path().parent_path().parent_path().filename().wstring();
    const fs::path run_ps1 = engine / "scripts/run.ps1";

    TempDir tmp;
    const fs::path proj = tmp.dir / L"한글 폴더" / L"새 게임";
    const auto created = run(cli, L"project new " + quoted(proj) + L" --name SmokeGame --engine-root " + quoted(engine));
    INFO("stdout: " << created.out << " stderr: " << created.err);
    REQUIRE(created.exit_code == 0u);

    for (const char* rel : {"scripts/play.luau", "scripts/play.strings.json", "scripts/main.ts", "AGENTS.md", ".gitignore"}) {
        CHECK(fs::is_regular_file(proj / rel));
    }
    // Launchers hold no path (ASCII only): cmd reads them in the OEM code page.
    for (const char* bat : {"PlayGame.bat", "OpenEditor.bat", "PackageGame.bat"}) {
        const std::string text = slurp(proj / bat);
        INFO(bat << ": " << text);
        CHECK(text.find("run.ps1") != std::string::npos);
        CHECK(text.find(utf8(engine)) == std::string::npos);
        CHECK(std::all_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 128; }));
        CHECK(text.find("--frontend-ui") == std::string::npos);
    }
    require_valid_json_no_bom(proj / ".mcp.json");
    CHECK(slurp(proj / ".mcp.json").find("yunreal_mcp.bat") != std::string::npos);
    CHECK(slurp(proj / ".mcp.json").find("game-assets==0.65.0") != std::string::npos);
    CHECK(slurp(proj / ".mcp.json").find("characters.opengame.io/mcp") != std::string::npos);
    CHECK(slurp(proj / ".gitignore").find("opengame_gcd/") != std::string::npos);
    const fs::path skills = proj / ".claude" / "skills";
    CHECK((GetFileAttributesW(skills.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
    CHECK(fs::is_regular_file(skills / "yunreal-expert" / "SKILL.md"));

    // The engine's run.ps1 is the only place with the play flags; player arguments pass through.
    const auto printed = powershell(L"-File " + quoted(run_ps1) + L" -Launch play -Preset " + preset + L" -Project " +
                                    quoted(proj) + L" -PrintCommand --headless --out shots");
    INFO("run.ps1: " << printed.out << printed.err);
    REQUIRE(printed.exit_code == 0u);
    for (const char* arg : {"--frontend-ui", "--play", "--headless", "--out"}) {
        CHECK(printed.out.find(arg) != std::string::npos);
    }

    const auto headless = run(player, L"--project " + quoted(proj) + L" --headless --frames 3 --width 256 --height 144");
    INFO("headless: " << headless.out << headless.err);
    REQUIRE(headless.exit_code == 0u);
    CHECK(headless.out.find("\"validation_errors\":0") != std::string::npos);

    // .mcp.json's wrapper, run from the project folder as an agent does: JSON-RPC only on stdout.
    const fs::path request = tmp.dir / "init.jsonl";
    std::ofstream(request, std::ios::binary)
        << "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}\n";
    wchar_t comspec[MAX_PATH]{};
    REQUIRE(GetEnvironmentVariableW(L"ComSpec", comspec, MAX_PATH) > 0);
    const auto mcp = run(comspec, L"/s /c \"cd /d " + quoted(proj) + L" && " +
                                      quoted(fs::path(engine / "scripts/yunreal_mcp.bat").make_preferred()) + L" < " +
                                      quoted(request) + L"\"");
    INFO("mcp: " << mcp.out << mcp.err);
    CHECK(mcp.exit_code == 0u);
    CHECK(mcp.out.starts_with("{"));
    CHECK(mcp.out.find("\"serverInfo\"") != std::string::npos);

    // play.luau and its strings load and run (no window: the frontend itself needs one and is not covered here).
    {
        yr::platform::InputActionSystem input;
        std::vector<std::string> calls;
        auto luau = yr::script::LuauSystem::create(
            {}, {.input = &input, .call = [&calls](std::string_view tool, std::string_view) -> yr::Result<std::string> {
                     calls.emplace_back(tool);
                     return std::string("{}");
                 }});
        REQUIRE(luau.has_value());
        const auto loaded = (*luau)->load_file(proj / "scripts/play.luau");
        INFO((loaded ? std::string() : loaded.error().message));
        REQUIRE(loaded.has_value());
        yr::ecs::World world;
        const auto updated = (*luau)->update(world, 1.0f / 60.0f);
        INFO((updated ? std::string() : updated.error().message));
        CHECK(updated.has_value());
        CHECK_FALSE((*luau)->take_hud_commands().empty());
        yr::ui::StringTable strings;
        CHECK(strings.load_json(slurp(proj / "scripts/play.strings.json")).has_value());
    }

    // NewProject.bat's script without UI: same creation and editor launch path, editor headless.
    const fs::path gui = engine / "scripts/new_project_gui.ps1";
    const auto via_gui = powershell(L"-File " + quoted(gui) + L" -NoUi -Name GuiGame -Parent " +
                                    quoted(tmp.dir / L"한글 폴더") + L" -OpenEditor -EditorArgs \"--headless --frames 2\"");
    INFO("gui: " << via_gui.out << via_gui.err);
    CHECK(via_gui.exit_code == 0u);
    CHECK(via_gui.out.find("editor ok") != std::string::npos);
    unlink_all(tmp.dir / L"한글 폴더" / L"GuiGame");
    const auto bad_name = powershell(L"-File " + quoted(gui) + L" -NoUi -Name \"a b\" -Parent " + quoted(tmp.dir));
    CHECK(bad_name.exit_code == 1u);

    // Engine move / old template: sync rewrites engine_root and the link, unlink keeps the target.
    {
        std::string manifest = slurp(proj / "yunreal.project.json");
        const auto at = manifest.find(utf8(engine));
        REQUIRE(at != std::string::npos);
        manifest.replace(at, utf8(engine).size(), "Z:/moved/engine");
        std::ofstream(proj / "yunreal.project.json", std::ios::binary | std::ios::trunc) << manifest;
    }
    const auto synced = run(cli, L"project sync " + quoted(proj) + L" --engine-root " + quoted(engine));
    INFO("sync: " << synced.out << synced.err);
    REQUIRE(synced.exit_code == 0u);
    CHECK(slurp(proj / "yunreal.project.json").find(utf8(engine)) != std::string::npos);
    CHECK(fs::is_regular_file(skills / "yunreal-expert" / "SKILL.md"));
    REQUIRE(run(cli, L"project unlink " + quoted(proj)).exit_code == 0u);
    CHECK_FALSE(fs::exists(skills));
    CHECK(fs::is_regular_file(engine / ".claude/skills/yunreal-expert/SKILL.md"));
}

TEST_CASE("NewProject layout: folders, both skill junctions, active_scene, sync and unlink (no GPU)",
          "[integration][external_project][layout]") {
    const fs::path cli = fs::path(YR_EXTPROJ_CLI_EXE);
    const fs::path engine = fs::path(YR_EXTPROJ_ENGINE_ROOT);
    TempDir tmp;
    const fs::path proj = tmp.dir / "LayoutGame";
    const auto created = run(cli, L"project new " + quoted(proj) + L" --name LayoutGame --engine-root " + quoted(engine));
    INFO("stdout: " << created.out << " stderr: " << created.err);
    REQUIRE(created.exit_code == 0u);
    for (const char* rel : {"design/brief.md", "design/core-loop.md", "design/world-story.md", "design/ui-spec.md",
                            "design/changes.md", "design/tuning/fun_tuning.json", "art/look-dev.md",
                            "art/assets/.gitkeep", "art/materials/ground.yun.mat.json", "scenes/main.yun.scene.json",
                            "scripts/main.ts", "qa/gates/.gitkeep", "qa/playtests/.gitkeep"}) {
        INFO(rel);
        CHECK(fs::is_regular_file(proj / rel));
    }
    CHECK(slurp(proj / "yunreal.project.json").find("\"active_scene\"") != std::string::npos);
    CHECK(slurp(proj / "scenes/main.yun.scene.json").find("../art/materials/hero.yun.mat.json") != std::string::npos);
    CHECK(slurp(proj / "AGENTS.md").find(utf8(engine) + "/skills/INDEX.json") != std::string::npos);
    const fs::path claude = proj / ".claude" / "skills";
    const fs::path agents = proj / ".agents" / "skills";
    const auto is_junction = [](const fs::path& p) {
        const DWORD a = GetFileAttributesW(p.c_str());
        return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    };
    for (const fs::path& link : {claude, agents}) {
        CHECK(is_junction(link));
        CHECK(fs::is_regular_file(link / "yunreal-expert" / "SKILL.md"));
    }
    REQUIRE(run(cli, L"project sync " + quoted(proj) + L" --engine-root " + quoted(engine)).exit_code == 0u);
    CHECK(is_junction(agents));
    REQUIRE(run(cli, L"project unlink " + quoted(proj)).exit_code == 0u);
    CHECK_FALSE(fs::exists(claude));
    CHECK_FALSE(fs::exists(agents));
    CHECK(fs::is_regular_file(engine / ".agents/skills/yunreal-expert/SKILL.md"));
}

TEST_CASE("External project: cli project new + player --project headless",
          "[integration][external_project][gpu]") {
    const fs::path cli = fs::path(YR_EXTPROJ_CLI_EXE);
    const fs::path player = fs::path(YR_EXTPROJ_PLAYER_EXE);
    REQUIRE(fs::is_regular_file(cli));
    REQUIRE(fs::is_regular_file(player));

    TempDir tmp;
    const fs::path proj = tmp.dir / "MyGame";
    const std::wstring proj_arg = L"\"" + proj.wstring() + L"\"";

    const auto created = run(cli, L"project new " + proj_arg + L" --name TestExternalGame");
    INFO("stdout: " << created.out << " stderr: " << created.err);
    REQUIRE(created.exit_code == 0u);
    CHECK(created.out.find("\"ok\":true") != std::string::npos);
    CHECK(created.out.find("\"name\":\"TestExternalGame\"") != std::string::npos);

    for (const char* rel : {"yunreal.project.json", "scenes/main.yun.scene.json",
                            "art/materials/ground.yun.mat.json", "art/materials/hero.yun.mat.json",
                            "tsconfig.json"}) {
        require_valid_json_no_bom(proj / rel);
    }
    CHECK(fs::is_regular_file(proj / "scripts/main.ts"));
    CHECK(fs::is_regular_file(proj / "AGENTS.md"));
    CHECK(fs::is_regular_file(proj / "OpenEditor.bat"));
    CHECK(fs::is_regular_file(proj / "PlayGame.bat"));
    CHECK(fs::is_regular_file(proj / "PackageGame.bat"));
    CHECK(fs::is_directory(proj / "art/assets"));

    const std::string manifest_text = slurp(proj / "yunreal.project.json");
    CHECK(manifest_text.find("TestExternalGame") != std::string::npos);
    CHECK(manifest_text.find("scenes/main.yun.scene.json") != std::string::npos);

    // Existing project must not be overwritten.
    const auto again = run(cli, L"project new " + proj_arg + L" --name Other");
    CHECK(again.exit_code == 1u);
    CHECK(slurp(proj / "yunreal.project.json") == manifest_text);

    // Unsafe names are rejected.
    const auto bad = run(cli, L"project new \"" + (tmp.dir / "Bad").wstring() + L"\" --name \"a/b\"");
    CHECK(bad.exit_code == 1u);

    // Non-empty existing directory without a manifest must not be written into.
    const fs::path busy = tmp.dir / "Busy";
    fs::create_directories(busy);
    { std::ofstream(busy / "AGENTS.md") << "keep"; }
    const auto busy_res = run(cli, L"project new \"" + busy.wstring() + L"\" --name Busy");
    CHECK(busy_res.exit_code == 1u);
    CHECK(slurp(busy / "AGENTS.md") == "keep");
    CHECK_FALSE(fs::exists(busy / "yunreal.project.json"));

    // default_scene escaping the project directory is rejected.
    { std::ofstream(tmp.dir / "outside.yun.scene.json") << "{}"; }
    const fs::path esc = tmp.dir / "Esc";
    REQUIRE(run(cli, L"project new \"" + esc.wstring() + L"\" --name Esc").exit_code == 0u);
    {
        std::string m = slurp(esc / "yunreal.project.json");
        const std::string from = "scenes/main.yun.scene.json";
        m.replace(m.rfind(from), from.size(), "../outside.yun.scene.json"); // the last one is active_scene
        std::ofstream(esc / "yunreal.project.json", std::ios::binary) << m;
    }
    const auto esc_res = run(player, L"--project \"" + esc.wstring() + L"\" --headless --frames 1");
    CHECK(esc_res.exit_code == 1u);
    CHECK(esc_res.err.find("inside the project directory") != std::string::npos);

    const auto played = run(player, L"--project " + proj_arg + L" --headless --frames 5 --width 256 --height 144");
    INFO("player stdout: " << played.out << " stderr: " << played.err);
    REQUIRE(played.exit_code == 0u);
    CHECK(played.out.find("\"ok\":true") != std::string::npos);
    CHECK(played.out.find("\"validation_errors\":0") != std::string::npos);
    CHECK(played.out.find("main.yun.scene.json") != std::string::npos);
}

/// settings.json written by the player (all values numeric in the S6 script).
struct E2eSettingsDoc {
    int version = 0;
    std::map<std::string, double> values;
};

TEST_CASE("External project: settings and saves persist across headless player runs (S6)",
          "[integration][external_project][gpu][ecr-u07]") {
    const fs::path cli = fs::path(YR_EXTPROJ_CLI_EXE);
    const fs::path player = fs::path(YR_EXTPROJ_PLAYER_EXE);
    TempDir tmp;
    const fs::path proj = tmp.dir / "SettingsGame";
    const fs::path user_data = tmp.dir / "userdata";
    REQUIRE(run(cli, L"project new \"" + proj.wstring() + L"\" --name E2eSettingsGame").exit_code == 0u);
    {
        std::ofstream ts(proj / "scripts/main.ts", std::ios::binary | std::ios::trunc);
        ts << R"TS(import type { ScriptContext } from "@yunreal/sdk";
export function onInit(ctx: ScriptContext): void {
    const runs = ctx.settings.get("e2e.runs", 0) + 1;
    ctx.settings.set("e2e.runs", runs);
    const prev = ctx.save.read<{ runs: number }>("progress");
    ctx.settings.set("e2e.loaded", prev === undefined ? -1 : prev.runs);
    ctx.save.write("progress", { runs });
    if (runs === 1) ctx.settings.set("video.width", 320);
}
)TS";
    }
    const auto read_settings = [&] {
        E2eSettingsDoc doc;
        const std::string text = slurp(user_data / "E2eSettingsGame" / "settings.json");
        INFO(text);
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(doc, text));
        return doc;
    };
    const std::wstring args = L"--project \"" + proj.wstring() + L"\" --headless --frames 2 --height 144";

    // Plain headless (no YR_USER_DATA_DIR) never connects the store: deterministic, nothing written.
    REQUIRE(run(player, args).exit_code == 0u);
    CHECK_FALSE(fs::exists(user_data));

    SetEnvironmentVariableW(L"YR_USER_DATA_DIR", user_data.c_str());
    const auto first = run(player, args);
    const auto second = run(player, args);
    const auto third = run(player, args + L" --width 256");
    SetEnvironmentVariableW(L"YR_USER_DATA_DIR", nullptr);

    INFO("run1: " << first.out << first.err << "\nrun2: " << second.out << second.err);
    REQUIRE(first.exit_code == 0u);
    REQUIRE(second.exit_code == 0u);
    REQUIRE(third.exit_code == 0u);
    CHECK(first.out.find("\"width\":1280") != std::string::npos);  // manifest size on first launch
    CHECK(second.out.find("\"width\":320") != std::string::npos);  // video.width from run 1
    CHECK(third.out.find("\"width\":256") != std::string::npos);   // --width beats the setting
    const E2eSettingsDoc doc = read_settings();
    CHECK(doc.values.at("e2e.runs") == 3.0);
    CHECK(doc.values.at("e2e.loaded") == 2.0); // run 3 read the save written by run 2
    CHECK(fs::is_regular_file(user_data / "E2eSettingsGame" / "saves" / "progress.sav.json"));
}

#endif
