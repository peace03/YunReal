#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/heightmap.hpp"
#include "test_temp.hpp"

#include <filesystem>
#include <fstream>
#include <vector>

using namespace yr;

namespace {

void write_bytes(const std::filesystem::path& path, const std::vector<u8>& bytes) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

} // namespace

TEST_CASE("load_heightmap reads little-endian .r16 samples row-major", "[asset][heightmap]") {
    const auto dir = yr::test::unique_temp_path("yr_test_heightmap");
    std::filesystem::create_directories(dir);
    const auto path = dir / "h.r16";
    // 3x2 samples: 0, 65535, 0x1234 / 0x8000, 1, 0xFF00 (LE bytes: low first).
    write_bytes(path, {0x00, 0x00, 0xFF, 0xFF, 0x34, 0x12, 0x00, 0x80, 0x01, 0x00, 0x00, 0xFF});

    auto hm = asset::load_heightmap(path, 3, 2);
    REQUIRE(hm.has_value());
    REQUIRE(hm->width == 3);
    REQUIRE(hm->height == 2);
    REQUIRE(hm->values.size() == 6);
    CHECK(hm->values[0] == 0.0f);
    CHECK(hm->values[1] == 1.0f);
    CHECK(hm->values[2] == Catch::Approx(0x1234 / 65535.0));
    CHECK(hm->values[3] == Catch::Approx(0x8000 / 65535.0));
    CHECK(hm->values[4] == Catch::Approx(1.0 / 65535.0));
    CHECK(hm->values[5] == Catch::Approx(0xFF00 / 65535.0));

    SECTION("size mismatch and bad dimensions are rejected") {
        CHECK(asset::load_heightmap(path, 2, 2).error().code == ErrorCode::InvalidArgument);
        CHECK(asset::load_heightmap(path, 6, 1).error().code == ErrorCode::InvalidArgument);
        CHECK(asset::load_heightmap(dir / "missing.r16", 3, 2).error().code == ErrorCode::NotFound);
    }
    std::filesystem::remove_all(dir);
}
