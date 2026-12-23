// yr_crash_handler: Crashpad's handler process. It returns once its client is gone; the minidumps
// written for a crash are then moved into scrubbed bundles.
#include "yunreal/crash/crash.hpp"

#include <windows.h>

#include "handler/handler_main.h"
#include "tools/tool_support.h"

#include <filesystem>
#include <string_view>

namespace {

int handler_adaptor(int argc, char* argv[]) {
    std::filesystem::path database;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg.starts_with("--database=")) {
            const std::string_view v = arg.substr(11);
            database = std::filesystem::path(std::u8string(v.begin(), v.end()));
        }
    }
    const int result = crashpad::HandlerMain(argc, argv, nullptr);
    if (!database.empty()) yr::crash::collect_minidumps(database.parent_path());
    return result;
}

} // namespace

int APIENTRY wWinMain(HINSTANCE, HINSTANCE, wchar_t*, int) {
    return crashpad::ToolSupport::Wmain(__argc, __wargv, handler_adaptor);
}
