#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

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

struct TempDir {
    fs::path dir;
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() / ("yr_extproj_" + std::to_string(stamp));
        fs::create_directories(dir);
    }
    ~TempDir() {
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

} // namespace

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
                            "materials/ground.yun.mat.json", "materials/hero.yun.mat.json",
                            "tsconfig.json"}) {
        require_valid_json_no_bom(proj / rel);
    }
    CHECK(fs::is_regular_file(proj / "scripts/main.ts"));
    CHECK(fs::is_regular_file(proj / "AGENTS.md"));
    CHECK(fs::is_regular_file(proj / "OpenEditor.bat"));
    CHECK(fs::is_regular_file(proj / "PlayGame.bat"));
    CHECK(fs::is_regular_file(proj / "PackageGame.bat"));
    CHECK(fs::is_directory(proj / "assets"));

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
        m.replace(m.find(from), from.size(), "../outside.yun.scene.json");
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

#endif
