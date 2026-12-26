#include "yunreal/editor/engine_update.hpp"

#include "editor_math.hpp"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <utility>

namespace yr::editor {

namespace {

namespace fs = std::filesystem;

struct HandleCloser {
    HANDLE h = nullptr;
    HandleCloser() = default;
    explicit HandleCloser(HANDLE handle) : h(handle == INVALID_HANDLE_VALUE ? nullptr : handle) {}
    ~HandleCloser() { reset(); }
    HandleCloser(const HandleCloser&) = delete;
    HandleCloser& operator=(const HandleCloser&) = delete;
    void reset() {
        if (h != nullptr) CloseHandle(h);
        h = nullptr;
    }
};

/// Appends one argument quoted for CommandLineToArgvW.
void append_arg(std::wstring& cmd, std::wstring_view arg) {
    if (!cmd.empty()) cmd += L' ';
    cmd += L'"';
    usize backslashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'"') cmd.append(backslashes + 1, L'\\');
        backslashes = (c == L'\\') ? backslashes + 1 : 0;
        cmd += c;
    }
    cmd.append(backslashes, L'\\');
    cmd += L'"';
}

/// This process's environment with everything that could make git ask for a password switched off.
[[nodiscard]] std::wstring quiet_git_environment() {
    constexpr std::array<std::wstring_view, 5> kOverrides = {
        L"GIT_TERMINAL_PROMPT=0", L"GCM_INTERACTIVE=never", L"GIT_ASKPASS=", L"SSH_ASKPASS_REQUIRE=never",
        L"GIT_OPTIONAL_LOCKS=0"};
    std::wstring block;
    if (wchar_t* env = GetEnvironmentStringsW(); env != nullptr) {
        for (const wchar_t* p = env; *p != L'\0';) {
            const std::wstring_view entry(p);
            const bool replaced = std::ranges::any_of(kOverrides, [&](std::wstring_view o) {
                const usize name = o.find(L'=') + 1;
                return entry.size() >= name && _wcsnicmp(entry.data(), o.data(), name) == 0;
            });
            if (!replaced) block.append(entry).push_back(L'\0');
            p += entry.size() + 1;
        }
        FreeEnvironmentStringsW(env);
    }
    for (const std::wstring_view o : kOverrides) block.append(o).push_back(L'\0');
    block.push_back(L'\0');
    return block;
}

/// Runs git without a window. Empty on a missing git, timeout, cancel or non-zero exit.
[[nodiscard]] std::optional<std::string> run_git(const fs::path& root,
                                                 std::initializer_list<std::wstring_view> args,
                                                 u32 timeout_ms,
                                                 const std::atomic<bool>& cancel) {
    std::wstring cmd = L"git";
    for (const std::wstring_view a : args) append_arg(cmd, a);

    SECURITY_ATTRIBUTES sa{.nLength = sizeof(SECURITY_ATTRIBUTES), .lpSecurityDescriptor = nullptr, .bInheritHandle = TRUE};
    HandleCloser out_read;
    HandleCloser out_write;
    if (!CreatePipe(&out_read.h, &out_write.h, &sa, 0)) return std::nullopt;
    SetHandleInformation(out_read.h, HANDLE_FLAG_INHERIT, 0);
    HandleCloser nul(CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                                 OPEN_EXISTING, 0, nullptr));
    // git starts helpers (git-remote-https); closing the job ends all of them.
    HandleCloser job(CreateJobObjectW(nullptr, nullptr));
    if (nul.h == nullptr || job.h == nullptr) return std::nullopt;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits));

    // Only these two handles are inherited: another thread may be starting a process at the same time.
    std::array<HANDLE, 2> inherited = {nul.h, out_write.h};
    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    std::vector<std::byte> attr_storage(attr_size);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_storage.data());
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size)) return std::nullopt;
    UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited.data(), sizeof(inherited),
                              nullptr, nullptr);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = nul.h;
    si.StartupInfo.hStdOutput = out_write.h;
    si.StartupInfo.hStdError = nul.h;
    si.lpAttributeList = attrs;
    std::wstring env = quiet_git_environment();
    PROCESS_INFORMATION pi{};
    const BOOL created = CreateProcessW(
        nullptr, cmd.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, env.data(),
        root.c_str(), &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(attrs);
    if (!created) return std::nullopt;
    const HandleCloser process(pi.hProcess);
    const HandleCloser thread(pi.hThread);
    if (!AssignProcessToJobObject(job.h, process.h)) {
        TerminateProcess(process.h, 1);
        return std::nullopt;
    }
    ResumeThread(thread.h);
    out_write.reset();

    std::string output;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        // Exit first, then drain: nothing written before the exit can be missed.
        const bool exited = WaitForSingleObject(process.h, 10) == WAIT_OBJECT_0;
        DWORD avail = 0;
        while (PeekNamedPipe(out_read.h, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            std::array<char, 4096> chunk{};
            DWORD got = 0;
            if (!ReadFile(out_read.h, chunk.data(), (std::min)(avail, static_cast<DWORD>(chunk.size())), &got, nullptr) ||
                got == 0) {
                break;
            }
            output.append(chunk.data(), got);
        }
        if (exited) break;
        if (cancel.load() || std::chrono::steady_clock::now() >= deadline) return std::nullopt;
    }
    DWORD exit_code = 1;
    GetExitCodeProcess(process.h, &exit_code);
    if (exit_code != 0) return std::nullopt;
    return output;
}

[[nodiscard]] std::string trimmed(std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
    return text;
}

} // namespace

UpdateStatus check_engine_update(const fs::path& engine_root, u32 fetch_timeout_ms, const std::atomic<bool>& cancel) {
    UpdateStatus status;
    std::error_code ec;
    // Without this test git would search upward and could find somebody else's repository.
    if (engine_root.empty() || !fs::exists(engine_root / ".git", ec)) {
        status.note = "엔진 폴더가 git 저장소가 아닙니다.";
        return status;
    }
    constexpr u32 kLocalTimeoutMs = 10'000;
    if (!run_git(engine_root,
                 {L"-c", L"core.askPass=", L"-c", L"gc.auto=0", L"-c", L"maintenance.auto=false", L"fetch", L"--quiet",
                  L"--no-tags", L"origin", L"+refs/heads/main:refs/remotes/origin/main"},
                 fetch_timeout_ms, cancel)) {
        status.note = "원격 저장소에 연결하지 못했습니다(오프라인이거나 시간 초과).";
        return status;
    }
    const auto count_text = run_git(engine_root, {L"rev-list", L"--count", L"HEAD..refs/remotes/origin/main"},
                                    kLocalTimeoutMs, cancel);
    const auto log = run_git(engine_root,
                             {L"log", L"--no-color", L"--no-show-signature", L"--encoding=UTF-8", L"--format=%h %s",
                              L"--max-count=200", L"HEAD..refs/remotes/origin/main"},
                             kLocalTimeoutMs, cancel);
    static_assert(kMaxListedCommits == 200, "keep --max-count in step");
    if (!count_text || !log ||
        std::from_chars(count_text->data(), count_text->data() + count_text->size(), status.commit_count).ec != std::errc{}) {
        status.note = "커밋 목록을 읽지 못했습니다.";
        return status;
    }
    if (status.commit_count == 0) {
        status.state = UpdateState::UpToDate;
        return status;
    }
    std::istringstream lines(*log);
    for (std::string line; std::getline(lines, line);) {
        if (line = trimmed(std::move(line)); !line.empty()) status.commits.push_back(std::move(line));
    }
    const std::string branch =
        trimmed(run_git(engine_root, {L"symbolic-ref", L"--quiet", L"--short", L"HEAD"}, kLocalTimeoutMs, cancel)
                    .value_or(std::string{}));
    const auto changes = run_git(engine_root, {L"status", L"--porcelain", L"--untracked-files=no"}, kLocalTimeoutMs, cancel);
    if (branch != "main") {
        status.blocker = "엔진 폴더가 main 브랜치가 아닙니다(현재: " + (branch.empty() ? "분리된 HEAD" : branch) + ").";
    } else if (!changes) {
        status.blocker = "엔진 폴더의 변경 상태를 읽지 못했습니다.";
    } else if (!trimmed(*changes).empty()) {
        status.blocker = "엔진 폴더에 커밋하지 않은 변경이 있습니다.";
    }
    status.state = UpdateState::Available;
    return status;
}

void UpdateChecker::start(fs::path engine_root, u32 fetch_timeout_ms) {
    if (running_.load()) return;
    stop();
    cancel_.store(false);
    running_.store(true);
    worker_ = std::thread([this, root = std::move(engine_root), fetch_timeout_ms] {
        UpdateStatus status = check_engine_update(root, fetch_timeout_ms, cancel_);
        {
            const std::scoped_lock lock(mutex_);
            result_ = std::move(status);
        }
        running_.store(false);
    });
}

void UpdateChecker::stop() {
    cancel_.store(true);
    if (worker_.joinable()) worker_.join();
    const std::scoped_lock lock(mutex_);
    result_.reset();
}

std::optional<UpdateStatus> UpdateChecker::take_result() {
    const std::scoped_lock lock(mutex_);
    return std::exchange(result_, std::nullopt);
}

fs::path find_engine_root() {
    std::wstring exe(32768, L'\0');
    exe.resize(GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size())));
    std::error_code ec;
    for (fs::path dir = fs::path(exe).parent_path(); !dir.empty(); dir = dir.parent_path()) {
        if (fs::is_regular_file(dir / "scripts" / "update_engine.ps1", ec)) return dir;
        if (dir == dir.parent_path()) break;
    }
    return {};
}

fs::path find_scene_project(const fs::path& scene, const fs::path& engine_root) {
    std::error_code ec;
    for (fs::path dir = fs::absolute(scene, ec).parent_path(); !dir.empty(); dir = dir.parent_path()) {
        if (fs::equivalent(dir, engine_root, ec)) return {}; // engine samples are not external projects
        if (fs::is_regular_file(dir / "yunreal.project.json", ec)) {
            for (fs::path up = dir.parent_path(); !up.empty() && up != up.parent_path(); up = up.parent_path()) {
                if (fs::equivalent(up, engine_root, ec)) return {};
            }
            return dir;
        }
        if (dir == dir.parent_path()) break;
    }
    return {};
}

Result<void> launch_engine_updater(const UpdateLaunch& launch) {
    std::error_code ec;
    const fs::path script = launch.engine_root / "scripts" / "update_engine.ps1";
    if (launch.engine_root.empty() || !fs::is_regular_file(script, ec)) {
        return make_error(ErrorCode::NotFound, "scripts/update_engine.ps1 not found.");
    }
    std::wstring cmd = L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File";
    append_arg(cmd, script.native());
    cmd += L" -EditorPid " + std::to_wstring(GetCurrentProcessId());
    if (!launch.scene.empty()) {
        cmd += L" -Scene";
        append_arg(cmd, fs::absolute(launch.scene, ec).native());
    }
    if (!launch.project.empty()) {
        cmd += L" -Project";
        append_arg(cmd, launch.project.native());
    }
    if (launch.headless) cmd += L" -Headless";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const auto create = [&](DWORD extra) {
        return CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | extra, nullptr,
                              launch.engine_root.c_str(), &si, &pi) != FALSE;
    };
    // A launcher may hold the editor in a job that dies with it; leave the job when it allows that.
    if (!create(CREATE_BREAKAWAY_FROM_JOB) && !create(0)) {
        return make_error(ErrorCode::IoError, "Could not start update_engine.ps1 (error " +
                                                  std::to_string(GetLastError()) + ").");
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return {};
}

std::optional<UpdateReport> read_update_report(const fs::path& file) {
    std::ifstream in(file);
    std::string state;
    UpdateReport report;
    if (!std::getline(in, state) || !std::getline(in, report.message)) return std::nullopt;
    std::getline(in, report.log_path);
    report.ok = trimmed(state) == "ok";
    report.message = trimmed(std::move(report.message));
    report.log_path = trimmed(std::move(report.log_path));
    return report;
}

} // namespace yr::editor
