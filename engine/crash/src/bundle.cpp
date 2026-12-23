#include "internal.hpp"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <process.h>
#include <system_error>

namespace yr::crash {
namespace fs = std::filesystem;

namespace {

bool write_file(const fs::path& path, std::string data) {
    scrub(data);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    return out.good();
}

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

fs::path new_bundle_dir(const fs::path& root, std::string_view reason) {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    std::tm tm{};
    localtime_s(&tm, &t);
    char stamp[64];
    std::snprintf(stamp, sizeof(stamp), "%04d%02d%02d-%02d%02d%02d-%03d-%d-", tm.tm_year + 1900, tm.tm_mon + 1,
                  tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, static_cast<int>(ms), _getpid());
    const fs::path dir = root / "bundles" / (stamp + std::string(reason));
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

/// Copies (scrubbed) the finished minidumps into `bundle`, then removes the originals.
bool take_minidumps(const fs::path& root, const fs::path& bundle) {
    bool any = false;
    std::error_code ec;
    for (fs::directory_iterator it(root / "db" / "reports", ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != ".dmp") continue;
        std::string data = read_file(it->path());
        if (!data.empty() && write_file(bundle / it->path().filename(), std::move(data))) {
            std::error_code remove_error;
            fs::remove(it->path(), remove_error);
            any = true;
        }
    }
    return any;
}

fs::path g_root;

} // namespace

namespace detail {
void set_root(const fs::path& root) { g_root = root; }
} // namespace detail

void collect_minidumps(const fs::path& root) noexcept {
    try {
        std::error_code ec;
        bool pending = false;
        for (fs::directory_iterator it(root / "db" / "reports", ec), end; !ec && it != end; it.increment(ec)) {
            pending = pending || it->path().extension() == ".dmp";
        }
        if (pending) (void)take_minidumps(root, new_bundle_dir(root, "cpu-crash"));
    } catch (...) {
        // Collection is retried by the next run.
    }
}

namespace detail {
void dump_without_crash() noexcept; // crash.cpp
}

Result<fs::path> write_bundle(std::string_view reason, std::span<const ReportFile> files, const fs::path& extra_dir) {
    if (!initialized()) {
        return make_error(ErrorCode::InvalidArgument, "yr::crash::initialize was not called.");
    }
    try {
        const fs::path dir = new_bundle_dir(g_root, reason);
        for (const auto& f : files) {
            if (!write_file(dir / f.name, f.data)) {
                return make_error(ErrorCode::IoError, "Cannot write the crash report file " + f.name);
            }
        }
        (void)write_file(dir / "flight_recorder.txt", flight_snapshot());
        std::error_code ec;
        if (!extra_dir.empty() && fs::is_directory(extra_dir, ec)) {
            bool all_copied = true;
            for (const auto& entry : fs::recursive_directory_iterator(extra_dir)) {
                if (!entry.is_regular_file()) continue;
                const fs::path to = dir / "layer" / fs::relative(entry.path(), extra_dir);
                fs::create_directories(to.parent_path());
                all_copied = write_file(to, read_file(entry.path())) && all_copied;
            }
            if (all_copied) fs::remove_all(extra_dir, ec); // the originals are not scrubbed
        }
        detail::dump_without_crash();
        (void)take_minidumps(g_root, dir);
        return dir;
    } catch (const std::exception& e) {
        return make_error(ErrorCode::IoError, std::string("Crash bundle failed: ") + e.what());
    }
}

} // namespace yr::crash
