// Engine update check, banner and dialogs against a temporary local bare repository. No window, no network.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/core/source_path.hpp"
#include "yunreal/editor/editor_app.hpp"
#include "yunreal/editor/engine_update.hpp"

#include <imgui_internal.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using yr::editor::UpdateState;

void write_text(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

[[nodiscard]] std::string read_text(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

/// origin.git (bare), pub (publishes commits) and "엔진 폴더" (the checkout under test).
struct GitSandbox {
    fs::path dir;
    fs::path engine;
    bool ok = false;

    GitSandbox() {
        dir = fs::temp_directory_path() /
              ("yr_update_ui_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        engine = dir / u8"엔진 폴더";
        fs::create_directories(dir);
        // One batch file: a single hidden console child instead of a dozen.
        ok = script("git init -q --bare -b main origin.git\n"
                    "git clone -q origin.git pub\n"
                    "git -C pub checkout -q -B main\n"
                    "echo v1>pub\\engine.txt\n"
                    "mkdir pub\\scripts\n"
                    "copy /y stub.ps1 pub\\scripts\\update_engine.ps1\n"
                    "git -C pub add -A\n"
                    "git -C pub commit -q -m init\n"
                    "git -C pub push -q origin main\n"
                    "git clone -q origin.git \"엔진 폴더\"\n");
    }
    ~GitSandbox() {
        std::error_code ec;
        for (fs::recursive_directory_iterator it(dir, ec), end; it != end; it.increment(ec)) {
            fs::permissions(it->path(), fs::perms::owner_write, fs::perm_options::add, ec); // git objects are read-only
        }
        fs::remove_all(dir, ec);
    }
    [[nodiscard]] bool script(const std::string& lines) const {
        // The stub records its arguments instead of updating anything.
        write_text(dir / "stub.ps1",
                   "\xEF\xBB\xBF[IO.File]::WriteAllText((Join-Path (Split-Path -Parent $PSScriptRoot) 'launched.txt'), "
                   "($args -join '|'))\n");
        std::string batch = "@echo off\ncd /d \"%~dp0\"\n"
                            "set GIT_AUTHOR_NAME=test\nset GIT_AUTHOR_EMAIL=test@example.invalid\n"
                            "set GIT_COMMITTER_NAME=test\nset GIT_COMMITTER_EMAIL=test@example.invalid\n" +
                            lines;
        for (std::size_t at = 0; (at = batch.find('\n', at)) != std::string::npos; at += 2) batch.insert(at, 1, '\r');
        write_text(dir / "run.cmd", batch); // cmd misreads UTF-8 lines that end in LF only
        const std::string cmd = "\"chcp 65001 >nul & \"" + (dir / "run.cmd").string() + "\" >\"" + (dir / "run.log").string() + "\" 2>&1\"";
        return std::system(cmd.c_str()) == 0;
    }
    [[nodiscard]] bool publish(const std::vector<std::string>& subjects) const {
        std::string lines;
        for (usize_t i = 0; i < subjects.size(); ++i) {
            write_text(dir / ("m" + std::to_string(i) + ".txt"), subjects[i]);
            lines += "git -C pub -c i18n.commitEncoding=UTF-8 commit -q --allow-empty -F ../m" + std::to_string(i) + ".txt\n";
        }
        return script(lines + "git -C pub push -q origin main\n");
    }
    using usize_t = std::size_t;
};

[[nodiscard]] yr::editor::UpdateStatus check(const fs::path& root) {
    const std::atomic<bool> cancel{false};
    return yr::editor::check_engine_update(root, 20'000, cancel);
}

struct EditorFixture {
    yr::editor::EditorApp editor;
    fs::path scene;

    [[nodiscard]] bool start(const GitSandbox& sandbox, bool check_updates, yr::u32 width = 1280, yr::u32 height = 720,
                             const fs::path& report = {}) {
        // The scene is a copy, so saving it never touches the repository.
        scene = sandbox.dir / u8"내 게임" / "scenes" / "arena.yun.scene.json";
        fs::create_directories(scene.parent_path());
        write_text(sandbox.dir / u8"내 게임" / "yunreal.project.json", "{}");
        const fs::path repo = yr::source_path(__FILE__).parent_path().parent_path().parent_path().parent_path();
        fs::copy_file(repo / "samples/03_vertical_slice/scenes/arena.yun.scene.json", scene,
                      fs::copy_options::overwrite_existing);
        yr::editor::EditorConfig cfg{};
        cfg.headless = true;
        cfg.enable_audio = false;
        cfg.width = width;
        cfg.height = height;
        cfg.initial_scene = scene;
        cfg.check_updates = check_updates;
        cfg.engine_root = sandbox.engine;
        cfg.update_report = report;
        return editor.initialize(cfg).has_value();
    }
    void wait_check() {
        while (editor.update_check_running()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    void frames(int n) {
        for (int i = 0; i < n; ++i) REQUIRE(editor.tick_and_render_frame().has_value());
    }
    /// Optional review captures: YR_UPDATE_SHOTS=<folder>.
    void shot(const char* name) {
        if (const char* out = std::getenv("YR_UPDATE_SHOTS"); out != nullptr) {
            REQUIRE(editor.export_composite_png(fs::path(out) / name).has_value());
        }
    }
};

/// Presses a widget by its label the way keyboard navigation does (a mouse hunt would render hundreds of frames).
void press(EditorFixture& f, const char* window, const char* label) {
    ImGuiWindow* w = nullptr;
    for (ImGuiWindow* it : ImGui::GetCurrentContext()->Windows) {
        const std::string_view name(it->Name);
        if (it->Active && name.find(window) != std::string_view::npos && name.find('/') == std::string_view::npos) w = it;
    }
    INFO(window << " / " << label);
    REQUIRE(w != nullptr);
    ImGui::ActivateItemByID(w->GetID(label));
    f.frames(4);
}

[[nodiscard]] bool popup_open() { return ImGui::GetCurrentContext()->OpenPopupStack.Size > 0; }

/// Pixels of the editor without the profiler panel, whose numbers are timings.
[[nodiscard]] std::vector<yr::u8> stable_pixels(EditorFixture& f) {
    auto rgba = f.editor.readback_composite_rgba8();
    REQUIRE(rgba.has_value());
    const ImGuiWindow* prof = ImGui::FindWindowByName("GPU Profiler & Telemetry");
    REQUIRE(prof != nullptr);
    const auto width = static_cast<std::size_t>(f.editor.config().width);
    for (auto y = static_cast<std::size_t>(prof->Pos.y); y < static_cast<std::size_t>(prof->Pos.y + prof->Size.y); ++y) {
        for (auto x = static_cast<std::size_t>(prof->Pos.x); x < static_cast<std::size_t>(prof->Pos.x + prof->Size.x); ++x) {
            for (std::size_t c = 0; c < 4; ++c) (*rgba)[(y * width + x) * 4 + c] = 0;
        }
    }
    return std::move(*rgba);
}

[[nodiscard]] std::size_t differing_bytes(const std::vector<yr::u8>& a, const std::vector<yr::u8>& b) {
    REQUIRE(a.size() == b.size());
    std::size_t n = 0;
    for (std::size_t i = 0; i < a.size(); ++i) n += a[i] != b[i] ? 1u : 0u;
    return n;
}

} // namespace

TEST_CASE("Editor update: git check counts commits and names every blocker", "[editor][update]") {
    if (std::system("git --version >nul 2>&1") != 0) SKIP("git is not available");
    const GitSandbox box;
    INFO(read_text(box.dir / "run.log"));
    REQUIRE(box.ok);

    CHECK(check(box.engine).state == UpdateState::UpToDate);
    REQUIRE(box.publish({"feat: 새 기능 하나", "fix: \"quoted\" 100% & more"}));
    auto st = check(box.engine);
    REQUIRE(st.state == UpdateState::Available);
    CHECK(st.commit_count == 2);
    REQUIRE(st.commits.size() == 2);
    CHECK(st.commits[0].ends_with(" fix: \"quoted\" 100% & more"));
    CHECK(st.commits[1].ends_with(" feat: 새 기능 하나"));
    CHECK(st.blocker.empty());

    write_text(box.engine / "untracked.txt", "x"); // git pull itself protects these
    CHECK(check(box.engine).blocker.empty());
    write_text(box.engine / "engine.txt", "local edit");
    CHECK(check(box.engine).blocker.find("커밋하지 않은 변경") != std::string::npos);
    REQUIRE(box.script("git -C \"엔진 폴더\" checkout -q -- engine.txt\ngit -C \"엔진 폴더\" checkout -q -b topic\n"));
    CHECK(check(box.engine).blocker.find("topic") != std::string::npos);

    // Offline (the remote is gone) and "not a checkout" are skipped, not reported as errors.
    fs::rename(box.dir / "origin.git", box.dir / "gone.git");
    CHECK(check(box.engine).state == UpdateState::Skipped);
    CHECK(check(box.dir).state == UpdateState::Skipped);
    CHECK(check({}).state == UpdateState::Skipped);
}

TEST_CASE("Editor update: a check never blocks the caller and stops at once", "[editor][update]") {
    if (std::system("git --version >nul 2>&1") != 0) SKIP("git is not available");
    const GitSandbox box;
    INFO(read_text(box.dir / "run.log"));
    REQUIRE(box.ok);
    // ext:: runs a command as the remote: this one hangs like a dead network.
    REQUIRE(box.script("git -C \"엔진 폴더\" config protocol.ext.allow always\n"
                       "git -C \"엔진 폴더\" remote set-url origin \"ext::sleep 60\"\n"));
    using clock = std::chrono::steady_clock;
    yr::editor::UpdateChecker checker;
    auto t0 = clock::now();
    checker.start(box.engine, 60'000);
    CHECK(clock::now() - t0 < std::chrono::milliseconds(200));
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    CHECK(checker.running());
    t0 = clock::now();
    checker.stop();
    CHECK(clock::now() - t0 < std::chrono::seconds(2));
    CHECK_FALSE(checker.take_result().has_value());

    const std::atomic<bool> cancel{false};
    t0 = clock::now();
    CHECK(yr::editor::check_engine_update(box.engine, 500, cancel).state == UpdateState::Skipped);
    CHECK(clock::now() - t0 < std::chrono::seconds(4));
}

TEST_CASE("Editor update: no pixel changes without an update or after dismissing one", "[editor][update][gpu]") {
    if (std::system("git --version >nul 2>&1") != 0) SKIP("git is not available");
    const GitSandbox box;
    INFO(read_text(box.dir / "run.log"));
    REQUIRE(box.ok);
    constexpr int kFrames = 12;
    std::vector<yr::u8> off;
    {
        EditorFixture f;
        if (!f.start(box, false)) SKIP("Headless Vulkan editor unavailable");
        f.frames(kFrames);
        off = stable_pixels(f);
    }
    {
        EditorFixture f;
        REQUIRE(f.start(box, true));
        f.wait_check();
        f.frames(kFrames);
        CHECK_FALSE(f.editor.update_banner_visible());
        CHECK(differing_bytes(off, stable_pixels(f)) == 0);
        f.shot("01_no_update.png");
    }
    REQUIRE(box.publish({"feat: 새 기능"}));
    {
        EditorFixture f;
        REQUIRE(f.start(box, true));
        f.wait_check();
        f.frames(3);
        REQUIRE(f.editor.update_banner_visible());
        f.editor.dismiss_update();
        f.frames(kFrames - 3);
        CHECK(differing_bytes(off, stable_pixels(f)) == 0);
    }
}

TEST_CASE("Editor update: banner, changelog and approval", "[editor][update][gpu]") {
    if (std::system("git --version >nul 2>&1") != 0) SKIP("git is not available");
    const GitSandbox box;
    INFO(read_text(box.dir / "run.log"));
    REQUIRE(box.ok);
    std::vector<std::string> subjects;
    for (int i = 1; i <= 12; ++i) subjects.push_back("feat: 시험용 커밋 " + std::to_string(i));
    subjects.emplace_back("docs: 창 너비보다 긴 제목은 줄을 바꿔 보여 준다 — ①→② · 그림체 프리셋 7종과 직교·쿼터뷰 카메라, 의복 품질 개선, GPU 렌더 연결까지 한 줄에 적은 커밋");
    REQUIRE(box.publish(subjects));

    EditorFixture f;
    if (!f.start(box, true, 1920, 1080)) SKIP("Headless Vulkan editor unavailable");
    f.wait_check();
    f.frames(4);
    REQUIRE(f.editor.update_banner_visible());
    CHECK(f.editor.update_status().commit_count == 13);
    f.shot("02_banner_1080p.png");
    ImFont* font = ImGui::GetIO().Fonts->Fonts[0];
    for (const char32_t c : std::u32string_view(U"→—↔①⑤")) { // used by this repository's commit subjects
        CHECK(font->GetFontBaked(font->LegacySize)->FindGlyphNoFallback(static_cast<ImWchar>(c)) != nullptr);
    }

    press(f, "##engine_update_banner", "변경 내역");
    REQUIRE(popup_open());
    f.shot("03_changelog_1080p.png");
    press(f, "###update_changelog", "닫기");
    CHECK_FALSE(popup_open());

    // Unsaved edits are noticed, and saving clears them.
    CHECK_FALSE(f.editor.has_unsaved_scene_changes());
    yr::ecs::Transform tr{};
    tr.position = {1.0f, 2.0f, 3.0f};
    REQUIRE(f.editor.patch_entity_transform("hero_drone", tr).has_value());
    CHECK(f.editor.has_unsaved_scene_changes());
    const std::string before = read_text(f.scene);

    press(f, "##engine_update_banner", "업데이트##banner");
    REQUIRE(popup_open());
    CHECK(f.editor.update_unsaved());
    f.shot("04_confirm_unsaved_1080p.png");
    press(f, "###update_confirm", "취소");
    CHECK_FALSE(popup_open());
    CHECK_FALSE(f.editor.exit_requested());
    CHECK_FALSE(fs::exists(box.engine / "launched.txt"));

    press(f, "##engine_update_banner", "업데이트##banner");
    press(f, "###update_confirm", "저장하고 업데이트");
    INFO(f.editor.status_message());
    REQUIRE(f.editor.exit_requested());
    CHECK(read_text(f.scene) != before);
    CHECK_FALSE(f.editor.has_unsaved_scene_changes());
    for (int i = 0; i < 300 && read_text(box.engine / "launched.txt").empty(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    const std::string args = read_text(box.engine / "launched.txt");
    CHECK(args.starts_with("-EditorPid|"));
    CHECK(args.find("arena.yun.scene.json|-Project|") != std::string::npos);
    CHECK(args.ends_with("내 게임|-Headless"));
    CHECK(f.editor.last_metrics().validation_errors == 0);
}

TEST_CASE("Editor update: blocked update and failure report", "[editor][update][gpu]") {
    if (std::system("git --version >nul 2>&1") != 0) SKIP("git is not available");
    const GitSandbox box;
    INFO(read_text(box.dir / "run.log"));
    REQUIRE(box.ok);
    REQUIRE(box.publish({"feat: 새 기능"}));
    write_text(box.engine / "engine.txt", "local edit");
    const fs::path report = box.dir / "result.txt";
    write_text(report, "failed\n업데이트 실패: 빌드에 실패했습니다(코드 1). 이전 버전을 그대로 씁니다.\n"
                       "C:\\YunReal\\build\\update\\logs\\update_20261226_120000_000.log\n");
    EditorFixture f;
    if (!f.start(box, true, 1280, 720, report)) SKIP("Headless Vulkan editor unavailable");
    f.wait_check();
    f.frames(4);
    f.shot("05_failure_720p.png");
    press(f, "##engine_update_banner", "닫기##report");
    CHECK_FALSE(f.editor.update_report().has_value());

    press(f, "##engine_update_banner", "업데이트##banner");
    REQUIRE(popup_open());
    f.shot("06_blocked_720p.png");
    press(f, "###update_confirm", "닫기");
    CHECK_FALSE(f.editor.exit_requested());
    press(f, "##engine_update_banner", "나중에");
    CHECK_FALSE(f.editor.update_banner_visible());

    // The menu item asks again and brings the banner back.
    press(f, "Transport Toolbar", "엔진");
    REQUIRE(popup_open());
    f.shot("07_menu_720p.png");
    f.editor.check_for_updates(true);
    f.wait_check();
    f.frames(2);
    CHECK(f.editor.update_banner_visible());
    CHECK(f.editor.last_metrics().validation_errors == 0);
}
