#include "script_internal.hpp"
#include "yunreal/core/log.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <fstream>
#include <iterator>
#include <string>
#include <glaze/glaze.hpp>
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

namespace yr::script::detail {

namespace {

#ifdef _WIN32
// Daemon startup, daemon request and CLI fallback budget. Only reached when something is stuck or
// the machine is heavily loaded (ECR-13), so it is generous.
constexpr DWORD kBundlerTimeoutMs = 30000;

[[nodiscard]] bool write_all_pipe(HANDLE h, std::string_view data) {
    std::size_t offset = 0;
    while (offset < data.size()) {
        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>(
            std::min<std::size_t>(data.size() - offset, 65536u));
        if (!WriteFile(h, data.data() + offset, chunk, &written, nullptr) || written == 0) {
            return false;
        }
        offset += written;
    }
    return true;
}

[[nodiscard]] std::string read_all_pipe(HANDLE h) {
    std::string out;
    char buf[4096];
    DWORD read_bytes = 0;
    while (ReadFile(h, buf, sizeof(buf), &read_bytes, nullptr) && read_bytes > 0) {
        out.append(buf, read_bytes);
    }
    return out;
}
#endif

} // namespace

struct TsBundler::Impl {
    std::filesystem::path configured_sdk_dir;
    std::filesystem::path resolved_sdk_dir;
    u64 next_request_id = 1;
    std::string stdout_buffer;

#ifdef _WIN32
    HANDLE proc_handle = nullptr;
    HANDLE stdin_write = nullptr;
    HANDLE stdout_read = nullptr;
    bool daemon_failed = false;

    void stop_daemon() {
        if (stdin_write != nullptr) {
            (void)write_all_pipe(stdin_write, "{\"shutdown\":true}\n");
            CloseHandle(stdin_write);
            stdin_write = nullptr;
        }
        if (stdout_read != nullptr) {
            CloseHandle(stdout_read);
            stdout_read = nullptr;
        }
        if (proc_handle != nullptr) {
            if (WaitForSingleObject(proc_handle, 500) == WAIT_TIMEOUT) {
                TerminateProcess(proc_handle, 0);
                WaitForSingleObject(proc_handle, 500);
            }
            CloseHandle(proc_handle);
            proc_handle = nullptr;
        }
        stdout_buffer.clear();
    }

    [[nodiscard]] bool read_daemon_line(std::string& out_line, u32 timeout_ms = kBundlerTimeoutMs) {
        const auto start = std::chrono::steady_clock::now();
        const auto deadline = start + std::chrono::milliseconds(timeout_ms);
        // Yield-poll for the first 100 ms: a sleep on Windows rounds up to the ~15.6 ms timer
        // tick and alone blew the <30 ms hot-reload budget. Back off to sleeping afterwards.
        const auto spin_until = start + std::chrono::milliseconds(100);
        while (true) {
            const std::size_t nl = stdout_buffer.find('\n');
            if (nl != std::string::npos) {
                out_line = stdout_buffer.substr(0, nl);
                if (!out_line.empty() && out_line.back() == '\r') {
                    out_line.pop_back();
                }
                stdout_buffer.erase(0, nl + 1);
                return true;
            }
            DWORD avail = 0;
            if (!PeekNamedPipe(stdout_read, nullptr, 0, nullptr, &avail, nullptr)) {
                return false;
            }
            if (avail == 0) {
                if (std::chrono::steady_clock::now() >= deadline) {
                    return false;
                }
                if (std::chrono::steady_clock::now() < spin_until) {
                    std::this_thread::yield();
                } else {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                continue;
            }
            char chunk[4096];
            DWORD bytes_read = 0;
            const DWORD to_read = (std::min)(avail, static_cast<DWORD>(sizeof(chunk)));
            if (!ReadFile(stdout_read, chunk, to_read, &bytes_read, nullptr) ||
                bytes_read == 0) {
                return false;
            }
            stdout_buffer.append(chunk, bytes_read);
        }
    }

    [[nodiscard]] bool ensure_daemon_started() {
        if (proc_handle != nullptr) {
            if (WaitForSingleObject(proc_handle, 0) == WAIT_TIMEOUT) {
                return true;
            }
            stop_daemon();
        }
        if (daemon_failed || resolved_sdk_dir.empty()) {
            return false;
        }
        const auto daemon_script = resolved_sdk_dir / "bundler_daemon.mjs";
        std::error_code ec;
        if (!std::filesystem::is_regular_file(daemon_script, ec) || ec) {
            daemon_failed = true;
            return false;
        }

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(SECURITY_ATTRIBUTES);
        sa.bInheritHandle = TRUE;

        HANDLE child_stdin_read = nullptr;
        HANDLE parent_stdin_write = nullptr;
        HANDLE parent_stdout_read = nullptr;
        HANDLE child_stdout_write = nullptr;
        HANDLE child_stderr_nul = nullptr;

        auto cleanup_local = [&]() {
            if (child_stdin_read) CloseHandle(child_stdin_read);
            if (parent_stdin_write) CloseHandle(parent_stdin_write);
            if (parent_stdout_read) CloseHandle(parent_stdout_read);
            if (child_stdout_write) CloseHandle(child_stdout_write);
            if (child_stderr_nul && child_stderr_nul != INVALID_HANDLE_VALUE) {
                CloseHandle(child_stderr_nul);
            }
        };

        if (!CreatePipe(&child_stdin_read, &parent_stdin_write, &sa, 0) ||
            !CreatePipe(&parent_stdout_read, &child_stdout_write, &sa, 0)) {
            cleanup_local();
            daemon_failed = true;
            return false;
        }
        SetHandleInformation(parent_stdin_write, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(parent_stdout_read, HANDLE_FLAG_INHERIT, 0);

        child_stderr_nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

        STARTUPINFOW si{};
        si.cb = sizeof(STARTUPINFOW);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = child_stdin_read;
        si.hStdOutput = child_stdout_write;
        si.hStdError = child_stderr_nul != INVALID_HANDLE_VALUE ? child_stderr_nul
                                                                : GetStdHandle(STD_ERROR_HANDLE);

        PROCESS_INFORMATION pi{};
        std::wstring cmd = L"node.exe \"" + daemon_script.wstring() + L"\"";
        const std::wstring workdir = resolved_sdk_dir.wstring();
        const BOOL created = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE,
                                            CREATE_NO_WINDOW, nullptr, workdir.c_str(), &si, &pi);

        CloseHandle(child_stdin_read);
        child_stdin_read = nullptr;
        CloseHandle(child_stdout_write);
        child_stdout_write = nullptr;
        if (child_stderr_nul && child_stderr_nul != INVALID_HANDLE_VALUE) {
            CloseHandle(child_stderr_nul);
            child_stderr_nul = nullptr;
        }

        if (!created) {
            cleanup_local();
            daemon_failed = true;
            return false;
        }

        CloseHandle(pi.hThread);
        proc_handle = pi.hProcess;
        stdin_write = parent_stdin_write;
        stdout_read = parent_stdout_read;

        std::string ready_line;
        if (!read_daemon_line(ready_line) || ready_line.find("ready") == std::string::npos) {
            stop_daemon();
            daemon_failed = true;
            return false;
        }
        return true;
    }

    [[nodiscard]] Result<BundleOutput> bundle_via_daemon(const std::filesystem::path& entry) {
        if (!ensure_daemon_started()) {
            return make_error(ErrorCode::NotFound, "Bundler daemon unavailable");
        }

        const auto t0 = std::chrono::steady_clock::now();
        const u64 req_id = next_request_id++;
        const DaemonRequest req{
            .id = req_id,
            .entry = path_to_utf8(entry),
            .sdkDir = path_to_utf8(resolved_sdk_dir),
        };
        std::string payload;
        if (const auto ec = glz::write_json(req, payload); ec) {
            return make_error(ErrorCode::Unknown, "Failed to serialize bundler request");
        }
        payload.push_back('\n');

        if (!write_all_pipe(stdin_write, payload)) {
            stop_daemon();
            return make_error(ErrorCode::IoError, "Failed to write to bundler daemon");
        }
        std::string resp_line;
        if (!read_daemon_line(resp_line)) {
            stop_daemon();
            return make_error(ErrorCode::IoError, "Bundler daemon read timed out or failed");
        }
        const auto t1 = std::chrono::steady_clock::now();

        DaemonResponse resp;
        if (const auto ec = glz::read<glz::opts{.error_on_unknown_keys = false}>(resp, resp_line);
            ec) {
            stop_daemon();
            return make_error(ErrorCode::ParseError, "Failed to parse bundler daemon response",
                              glz::format_error(ec, resp_line));
        }
        if (resp.id != req_id) {
            stop_daemon();
            return make_error(ErrorCode::IoError,
                              "Bundler daemon response ID mismatch; restarted daemon");
        }

        BundleOutput out;
        out.bundle_ms = std::chrono::duration<f64, std::milli>(t1 - t0).count();
        for (const auto& w : resp.warnings) {
            out.diagnostics.push_back(
                ScriptDiagnostic{w.file, w.line, w.column, w.text, false});
        }
        if (!resp.ok) {
            for (const auto& e : resp.errors) {
                out.diagnostics.push_back(
                    ScriptDiagnostic{e.file, e.line, e.column, e.text, true});
            }
            if (out.diagnostics.empty()) {
                out.diagnostics.push_back(
                    ScriptDiagnostic{path_to_utf8(entry), 0, 0, "TypeScript bundling failed", true});
            }
            return out;
        }
        out.js_code = std::move(resp.code);
        if (resp.deps) {
            out.deps = std::move(*resp.deps);
            out.deps_valid = true;
        } else {
            log_warn("Bundler daemon returned no dependency list; keeping previous hot-reload "
                     "watches for " + path_to_utf8(entry));
        }
        return out;
    }

    [[nodiscard]] Result<BundleOutput> bundle_via_cli(const std::filesystem::path& entry) {
        const auto native_exe =
            resolved_sdk_dir / "node_modules" / "@esbuild" / "win32-x64" / "esbuild.exe";
        const auto cmd_wrapper = resolved_sdk_dir / "node_modules" / ".bin" / "esbuild.cmd";

        std::error_code ec;
        std::wstring cmdline;
        std::wstring alias_arg;
        const auto sdk_entry = resolved_sdk_dir / "src" / "index.ts";
        if (std::filesystem::is_regular_file(sdk_entry, ec) && !ec) {
            alias_arg = L" --alias:@yunreal/sdk=\"" + sdk_entry.wstring() + L"\"";
        }
        // esbuild only writes a metafile (hot-reload deps, ECR-08) next to an output file, so
        // the bundle goes to a temp file instead of stdout. Unique per process + request.
        const auto tmp_base = std::filesystem::temp_directory_path(ec) /
                              ("yr_esbuild_" + std::to_string(GetCurrentProcessId()) + "_" +
                               std::to_string(next_request_id++));
        const auto outfile = std::filesystem::path(tmp_base).concat(".js");
        const auto metafile = std::filesystem::path(tmp_base).concat(".meta.json");
        const std::wstring common_args =
            L" --bundle --format=iife --global-name=__yrModule --platform=neutral --target=es2020" +
            alias_arg + L" --outfile=\"" + outfile.wstring() + L"\" --metafile=\"" + metafile.wstring() +
            L"\" \"" + entry.wstring() + L"\"";

        if (std::filesystem::is_regular_file(native_exe, ec) && !ec) {
            cmdline = L"\"" + native_exe.wstring() + L"\"" + common_args;
        } else if (std::filesystem::is_regular_file(cmd_wrapper, ec) && !ec) {
            cmdline = L"cmd.exe /c \"\"" + cmd_wrapper.wstring() + L"\"" + common_args + L"\"";
        } else {
            return make_error(ErrorCode::NotFound,
                              "esbuild binary not found under sdk/ts: " +
                                  path_to_utf8(resolved_sdk_dir));
        }

        const auto t0 = std::chrono::steady_clock::now();
        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(SECURITY_ATTRIBUTES);
        sa.bInheritHandle = TRUE;

        HANDLE stdout_r = nullptr;
        HANDLE stdout_w = nullptr;
        HANDLE stderr_r = nullptr;
        HANDLE stderr_w = nullptr;
        if (!CreatePipe(&stdout_r, &stdout_w, &sa, 0) ||
            !CreatePipe(&stderr_r, &stderr_w, &sa, 0)) {
            if (stdout_r) CloseHandle(stdout_r);
            if (stdout_w) CloseHandle(stdout_w);
            if (stderr_r) CloseHandle(stderr_r);
            if (stderr_w) CloseHandle(stderr_w);
            return make_error(ErrorCode::IoError, "Failed to create pipes for esbuild");
        }
        SetHandleInformation(stdout_r, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(stderr_r, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{};
        si.cb = sizeof(STARTUPINFOW);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = stdout_w;
        si.hStdError = stderr_w;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

        PROCESS_INFORMATION pi{};
        const std::wstring workdir = resolved_sdk_dir.wstring();
        const BOOL ok = CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, TRUE,
                                       CREATE_NO_WINDOW, nullptr, workdir.c_str(), &si, &pi);
        CloseHandle(stdout_w);
        CloseHandle(stderr_w);

        if (!ok) {
            CloseHandle(stdout_r);
            CloseHandle(stderr_r);
            return make_error(ErrorCode::IoError, "Failed to launch esbuild process");
        }

        std::string stdout_data;
        std::string stderr_data;
        std::thread stdout_reader([&]() { stdout_data = read_all_pipe(stdout_r); });
        std::thread stderr_reader([&]() { stderr_data = read_all_pipe(stderr_r); });

        const DWORD wait_rc = WaitForSingleObject(pi.hProcess, kBundlerTimeoutMs);
        const bool timed_out = (wait_rc == WAIT_TIMEOUT);
        if (timed_out) {
            TerminateProcess(pi.hProcess, 1);
        }
        stdout_reader.join();
        stderr_reader.join();

        DWORD exit_code = 1;
        GetExitCodeProcess(pi.hProcess, &exit_code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        CloseHandle(stdout_r);
        CloseHandle(stderr_r);

        if (timed_out) {
            return make_error(ErrorCode::IoError, "esbuild CLI process timed out after " +
                                                      std::to_string(kBundlerTimeoutMs) + "ms");
        }

        const auto t1 = std::chrono::steady_clock::now();
        BundleOutput out;
        out.bundle_ms = std::chrono::duration<f64, std::milli>(t1 - t0).count();
        const auto slurp = [](const std::filesystem::path& p) {
            std::ifstream in(p, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(in)), {});
        };
        if (exit_code == 0) {
            out.js_code = slurp(outfile);
            if (auto deps = parse_esbuild_metafile_deps(slurp(metafile), resolved_sdk_dir, entry)) {
                out.deps = std::move(*deps);
                out.deps_valid = true;
            } else {
                log_warn("esbuild metafile unreadable; keeping previous hot-reload watches for " +
                         path_to_utf8(entry));
            }
        } else {
            out.diagnostics = parse_esbuild_stderr(stderr_data, path_to_utf8(entry));
        }
        std::filesystem::remove(outfile, ec);
        std::filesystem::remove(metafile, ec);
        return out;
    }
#endif
};

TsBundler::TsBundler(std::filesystem::path configured_sdk_dir)
    : impl_(std::make_unique<Impl>()) {
    impl_->configured_sdk_dir = std::move(configured_sdk_dir);
    impl_->resolved_sdk_dir = resolve_sdk_dir(impl_->configured_sdk_dir, {});
#ifdef _WIN32
    if (!impl_->resolved_sdk_dir.empty()) {
        (void)impl_->ensure_daemon_started();
    }
#endif
}

TsBundler::~TsBundler() {
#ifdef _WIN32
    if (impl_) {
        impl_->stop_daemon();
    }
#endif
}

Result<BundleOutput> TsBundler::bundle(const std::filesystem::path& entry_path_in) {
    try {
        std::error_code ec;
        // The esbuild daemon/CLI runs with its own working directory; relative entries (e.g. a
        // player launched with a relative --scene) must be anchored to this process's cwd.
        std::filesystem::path ts_entry_path = std::filesystem::absolute(entry_path_in, ec);
        if (ec) {
            ts_entry_path = entry_path_in;
            ec.clear();
        }
        ts_entry_path = ts_entry_path.lexically_normal();
        if (!std::filesystem::is_regular_file(ts_entry_path, ec) || ec) {
            return make_error(ErrorCode::NotFound,
                              "TypeScript entry file not found: " + path_to_utf8(ts_entry_path));
        }
        if (impl_->resolved_sdk_dir.empty()) {
            impl_->resolved_sdk_dir = resolve_sdk_dir(impl_->configured_sdk_dir, ts_entry_path);
        }
        if (impl_->resolved_sdk_dir.empty()) {
            return make_error(ErrorCode::NotFound,
                              "Could not locate sdk/ts toolchain directory with esbuild");
        }
#ifdef _WIN32
        if (auto daemon_res = impl_->bundle_via_daemon(ts_entry_path); daemon_res.has_value()) {
            return daemon_res;
        }
        return impl_->bundle_via_cli(ts_entry_path);
#else
        return make_error(ErrorCode::NotImplemented,
                          "esbuild process runner is currently implemented for Windows");
#endif
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown,
                          "Unexpected exception while bundling TypeScript", e.what());
    }
}

} // namespace yr::script::detail
