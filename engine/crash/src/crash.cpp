#include "internal.hpp"

#include "yunreal/core/log.hpp"

#include <spdlog/logger.h>
#include <spdlog/sinks/base_sink.h>

#include <atomic>
#include <mutex>
#include <system_error>

#ifdef _WIN32
#include <windows.h>

#include "client/crash_report_database.h"
#include "client/crashpad_client.h"
#include "client/crashpad_info.h"
#include "client/settings.h"
#include "util/misc/capture_context.h"
#endif

namespace yr::crash {
namespace fs = std::filesystem;

namespace {

std::atomic<bool> g_initialized{false};

class FlightSink final : public spdlog::sinks::base_sink<std::mutex> {
    void sink_it_(const spdlog::details::log_msg& msg) override {
        record(std::string_view(msg.payload.data(), msg.payload.size()));
    }
    void flush_() override {}
};

#ifdef _WIN32
fs::path handler_path() {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::error_code ec;
    const fs::path beside = fs::path(exe).parent_path() / "yr_crash_handler.exe";
    if (fs::exists(beside, ec)) return beside;
    return fs::path(YR_CRASH_HANDLER_BUILD_PATH);
}
#endif

} // namespace

fs::path default_root() {
    wchar_t buffer[MAX_PATH]{};
    if (const DWORD n = GetEnvironmentVariableW(L"YR_CRASH_DIR", buffer, MAX_PATH); n > 0 && n < MAX_PATH) {
        return fs::path(buffer);
    }
    if (const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH); n > 0 && n < MAX_PATH) {
        return fs::path(buffer) / "YunReal" / "crash";
    }
    return fs::temp_directory_path() / "yunreal-crash";
}

bool initialized() noexcept { return g_initialized.load(); }

Result<void> initialize(const fs::path& root) {
    static std::mutex mutex;
    const std::scoped_lock lock(mutex);
    if (g_initialized) return {};
    std::error_code ec;
    fs::create_directories(root / "db", ec);
    fs::create_directories(root / "bundles", ec);
    if (ec) return make_error(ErrorCode::IoError, "Cannot create the crash folder.");
    collect_minidumps(root); // left behind if an earlier handler was killed

    {
        auto database = crashpad::CrashReportDatabase::Initialize(base::FilePath((root / "db").wstring()));
        if (!database) return make_error(ErrorCode::IoError, "Cannot open the Crashpad database.");
        database->GetSettings()->SetUploadsEnabled(false);
    }
    static crashpad::CrashpadClient client;
    const fs::path handler = handler_path();
    // Empty URL: the handler has no upload thread.
    if (!client.StartHandler(base::FilePath(handler.wstring()), base::FilePath((root / "db").wstring()),
                             base::FilePath(), "", "", {}, {}, /*restartable=*/true, /*asynchronous_start=*/false)) {
        return make_error(ErrorCode::IoError, "Cannot start yr_crash_handler.");
    }
    static_cast<void>(crashpad::CrashpadInfo::GetCrashpadInfo()->AddUserDataMinidumpStream(
        0x59520001u /* "YR" flight recorder */, detail::flight_data(), detail::flight_size()));
    detail::set_root(root);
    get_logger()->sinks().push_back(std::make_shared<FlightSink>());
    g_initialized = true;
    record("yr::crash initialized");
    return {};
}

namespace detail {
void dump_without_crash() noexcept {
    CONTEXT context{};
    crashpad::CaptureContext(&context);
    crashpad::CrashpadClient::DumpWithoutCrash(context);
}
} // namespace detail

} // namespace yr::crash
