#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/image_io.hpp"
#include "test_temp.hpp"

#include <filesystem>
#include <fstream>
#include <vector>

using namespace yr;

TEST_CASE("Radiance HDR round-trips through load_hdr_rgba32f", "[asset][image][hdr]") {
    const auto dir = yr::test::unique_temp_path("yr_test_hdr_io");
    std::filesystem::create_directories(dir);
    const auto hdr_path = dir / "roundtrip.hdr";

    // 3x2: strong red, strong blue and a dim grey row. RGBE keeps ~1% precision.
    const std::vector<f32> src = {
        8.0f, 0.1f, 0.1f, 1.0f, 0.1f, 0.1f, 8.0f, 1.0f, 0.25f, 0.25f, 0.25f, 1.0f,
        2.0f, 2.0f, 2.0f, 1.0f, 0.5f, 1.0f, 4.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f,
    };
    REQUIRE(asset::write_hdr_rgba32f(hdr_path.string(), 3, 2, src).has_value());

    auto img = asset::load_hdr_rgba32f(hdr_path);
    REQUIRE(img.has_value());
    REQUIRE(img->width == 3);
    REQUIRE(img->height == 2);
    REQUIRE(img->pixels.size() == src.size());
    for (size_t i = 0; i < src.size(); ++i) {
        if (i % 4 == 3) {
            CHECK(img->pixels[i] == Catch::Approx(1.0f)); // RGBE has no alpha: stb fills 1.0
        } else {
            CHECK(img->pixels[i] == Catch::Approx(src[i]).margin(0.02f).epsilon(0.02f));
        }
    }

    SECTION("missing file is NotFound") {
        auto missing = asset::load_hdr_rgba32f(dir / "does_not_exist.hdr");
        REQUIRE_FALSE(missing.has_value());
        CHECK(missing.error().code == ErrorCode::NotFound);
    }

    SECTION("corrupt data is an error") {
        const auto bad = dir / "corrupt.hdr";
        {
            std::ofstream f(bad, std::ios::binary | std::ios::trunc);
            f << "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 99999999 +X 0\ngarbage";
        }
        auto res = asset::load_hdr_rgba32f(bad);
        REQUIRE_FALSE(res.has_value());
    }

    SECTION("empty file is an error") {
        const auto empty = dir / "empty.hdr";
        { std::ofstream f(empty, std::ios::binary | std::ios::trunc); }
        REQUIRE_FALSE(asset::load_hdr_rgba32f(empty).has_value());
    }

    std::filesystem::remove_all(dir);
}
