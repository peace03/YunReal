// Atomic file replacement: every failure stage keeps the old file and leaves no temp file behind.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/core/vfs.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <ostream>
#include <set>
#include <stdexcept>
#include <string>

namespace {

namespace fs = std::filesystem;

struct TempDir {
    fs::path dir;
    TempDir() {
        dir = fs::temp_directory_path() /
              ("yr_atomic_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    [[nodiscard]] std::set<std::string> entries() const {
        std::set<std::string> out;
        for (const auto& e : fs::directory_iterator(dir)) out.insert(e.path().filename().string());
        return out;
    }
};

std::string read(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

} // namespace

TEST_CASE("write_file_atomic replaces the target and nothing else", "[core][atomic_write]") {
    TempDir tmp;
    const fs::path target = tmp.dir / "s.json";
    std::ofstream(target) << "old";
    std::ofstream(tmp.dir / "s.json.tmp") << "someone else's file";
    REQUIRE(yr::write_file_atomic(target, [](std::ostream& os) { os << "new"; }).has_value());
    CHECK(read(target) == "new");
    CHECK(read(tmp.dir / "s.json.tmp") == "someone else's file");
    CHECK(tmp.entries() == std::set<std::string>{"s.json", "s.json.tmp"});
}

TEST_CASE("write_file_atomic removes its temp file when any stage fails", "[core][atomic_write]") {
    TempDir tmp;
    const fs::path target = tmp.dir / "s.json";
    std::ofstream(target) << "old";
    const std::set<std::string> only_target{"s.json"};

    // Write / flush failure.
    CHECK_FALSE(yr::write_file_atomic(target, [](std::ostream& os) {
                    os << "half";
                    os.setstate(std::ios::badbit);
                }).has_value());
    CHECK(tmp.entries() == only_target);
    CHECK(read(target) == "old");

    // Exception while writing.
    CHECK_FALSE(yr::write_file_atomic(target, [](std::ostream& os) {
                    os << "half";
                    throw std::runtime_error("disk gone");
                }).has_value());
    CHECK(tmp.entries() == only_target);
    CHECK(read(target) == "old");

    // Open failure: nothing is created.
    CHECK_FALSE(yr::write_file_atomic(tmp.dir / "missing" / "s.json", [](std::ostream&) {}).has_value());
    CHECK(tmp.entries() == only_target);

    // Rename failure: the target is a directory.
    fs::create_directory(tmp.dir / "d.json");
    CHECK_FALSE(yr::write_file_atomic(tmp.dir / "d.json", [](std::ostream& os) { os << "x"; }).has_value());
    CHECK(tmp.entries() == std::set<std::string>{"d.json", "s.json"});

    yr::ecs::World world;
    CHECK_FALSE(yr::ecs::save_scene_file(world, tmp.dir / "d.json").has_value());
    CHECK(tmp.entries() == std::set<std::string>{"d.json", "s.json"});
}
