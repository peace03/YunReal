#include <catch2/catch_test_macros.hpp>

#include "yunreal/hot_reload/hot_reloader.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using yr::hot_reload::Commit;
using yr::hot_reload::HotReloader;

struct Fixture {
    fs::path dir = fs::temp_directory_path() /
                   ("yr_hotreload_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::mutex mutex;
    std::vector<std::vector<std::string>> builds;
    std::vector<std::vector<std::string>> commits;
    bool broken = false; ///< under mutex

    Fixture() { fs::create_directories(dir); }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    fs::path write(const char* name, const std::string& text) const {
        std::ofstream(dir / name, std::ios::binary | std::ios::trunc) << text;
        return dir / name;
    }
    yr::hot_reload::Builder builder() {
        return [this](std::span<const std::string> ids) -> yr::Result<Commit> {
            std::scoped_lock lock(mutex);
            std::vector<std::string> list(ids.begin(), ids.end());
            builds.push_back(list);
            if (broken) return yr::make_error(yr::ErrorCode::ParseError, "syntax error");
            return Commit([this, list]() -> yr::Result<void> {
                commits.push_back(list); // pump() thread only
                return {};
            });
        };
    }
};

/// Pumps until `done` or 5 s.
bool wait_for(HotReloader& reloader, const std::function<bool()>& done) {
    const auto end = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < end) {
        reloader.pump();
        if (done()) return true;
        std::this_thread::sleep_for(5ms);
    }
    return false;
}

void settle(HotReloader& reloader) {
    for (int i = 0; i < 80; ++i) {
        reloader.pump();
        std::this_thread::sleep_for(5ms);
    }
}

} // namespace

TEST_CASE("Hot reload rebuilds only what depends on the changed file, dependencies first", "[hot_reload]") {
    Fixture f;
    const auto header = f.write("common.h", "1");
    const auto a = f.write("a.sh", "1");
    const auto b = f.write("b.sh", "1");
    HotReloader r({.debounce_ms = 50, .poll_ms = 5});
    r.set_group("g", f.builder());
    r.set_node("header", "g", {{.file = header, .node = {}}});
    r.set_node("uses_header", "g", {{.file = a, .node = {}}, {.file = {}, .node = "header"}});
    r.set_node("alone", "g", {{.file = b, .node = {}}});

    f.write("common.h", "2");
    REQUIRE(wait_for(r, [&] { return !f.commits.empty(); }));
    CHECK(f.commits.back() == std::vector<std::string>{"header", "uses_header"});
    CHECK(r.stats().last_latency_ms >= 50.0);

    f.write("b.sh", "2");
    REQUIRE(wait_for(r, [&] { return f.commits.size() == 2; }));
    CHECK(f.commits.back() == std::vector<std::string>{"alone"});
}

TEST_CASE("Hot reload ignores writes that keep the content and coalesces a burst", "[hot_reload]") {
    Fixture f;
    const auto a = f.write("a.sh", "same");
    HotReloader r({.debounce_ms = 100, .poll_ms = 5});
    r.set_group("g", f.builder());
    r.set_node("a", "g", {{.file = a, .node = {}}});

    fs::last_write_time(a, fs::last_write_time(a) + 3s);
    REQUIRE(wait_for(r, [&] { return r.stats().unchanged_writes == 1; }));
    CHECK(f.commits.empty());

    for (int i = 0; i < 8; ++i) { // writes closer together than the debounce
        f.write("a.sh", std::string(static_cast<size_t>(i) + 1, 'x'));
        std::this_thread::sleep_for(15ms);
    }
    REQUIRE(wait_for(r, [&] { return !f.commits.empty(); }));
    settle(r);
    CHECK(f.commits.size() == 1);
}

TEST_CASE("A failed hot reload keeps the running version and retries every dirty node", "[hot_reload]") {
    Fixture f;
    const auto a = f.write("a.sh", "1");
    const auto b = f.write("b.sh", "1");
    HotReloader r({.debounce_ms = 50, .poll_ms = 5});
    r.set_group("g", f.builder());
    r.set_node("a", "g", {{.file = a, .node = {}}});
    r.set_node("b", "g", {{.file = b, .node = {}}});
    {
        std::scoped_lock lock(f.mutex);
        f.broken = true;
    }
    f.write("a.sh", "broken");
    REQUIRE(wait_for(r, [&] { return !r.diagnostics().empty(); }));
    CHECK(f.commits.empty());
    CHECK(r.diagnostics().front().message.find("syntax error") != std::string::npos);
    const auto failures = r.stats().failures;
    f.write("a.sh", "broken"); // same bytes: a failing group retries anyway
    REQUIRE(wait_for(r, [&] { return r.stats().failures > failures; }));
    {
        std::scoped_lock lock(f.mutex);
        f.broken = false;
    }
    f.write("b.sh", "2"); // the next change carries the still dirty "a" with it
    REQUIRE(wait_for(r, [&] { return !f.commits.empty(); }));
    CHECK(f.commits.back().size() == 2);
    CHECK(r.diagnostics().empty());

    r.remove_group("g");
    f.write("a.sh", "3");
    settle(r);
    CHECK(f.commits.size() == 1);
}
