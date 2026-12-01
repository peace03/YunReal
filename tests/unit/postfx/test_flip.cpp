#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/image_diff.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

yr::asset::ImageRgba8 make_sky_gradient_image(yr::u32 width, yr::u32 height) {
    yr::asset::ImageRgba8 img{
        .width = width,
        .height = height,
        .pixels = std::vector<yr::u8>(static_cast<size_t>(width) * height * 4, 255),
    };

    for (yr::u32 y = 0; y < height; ++y) {
        const yr::f64 fy = static_cast<yr::f64>(y) / static_cast<yr::f64>(height > 1 ? height - 1 : 1);
        for (yr::u32 x = 0; x < width; ++x) {
            const yr::f64 fx = static_cast<yr::f64>(x) / static_cast<yr::f64>(width > 1 ? width - 1 : 1);
            const size_t idx = (static_cast<size_t>(y) * width + x) * 4;
            const yr::f64 sun = std::exp(-((fx - 0.65) * (fx - 0.65) + (fy - 0.25) * (fy - 0.25)) * 18.0);
            const yr::f64 r = std::clamp(0.18 + 0.55 * fy + 0.45 * sun, 0.0, 1.0);
            const yr::f64 g = std::clamp(0.32 + 0.45 * fy + 0.35 * sun, 0.0, 1.0);
            const yr::f64 b = std::clamp(0.75 + 0.15 * (1.0 - fy) + 0.20 * sun, 0.0, 1.0);
            img.pixels[idx + 0] = static_cast<yr::u8>(std::lround(r * 255.0));
            img.pixels[idx + 1] = static_cast<yr::u8>(std::lround(g * 255.0));
            img.pixels[idx + 2] = static_cast<yr::u8>(std::lround(b * 255.0));
            img.pixels[idx + 3] = 255;
        }
    }
    return img;
}

yr::asset::ImageRgba8 apply_subtle_noise(const yr::asset::ImageRgba8& src) {
    auto out = src;
    for (yr::u32 y = 0; y < out.height; ++y) {
        for (yr::u32 x = 0; x < out.width; ++x) {
            const size_t idx = (static_cast<size_t>(y) * out.width + x) * 4;
            const int delta = (((x * 13u + y * 29u) % 7u) == 0u) ? 14 : -6;
            for (int c = 0; c < 3; ++c) {
                const int v = std::clamp(static_cast<int>(out.pixels[idx + c]) + delta, 0, 255);
                out.pixels[idx + c] = static_cast<yr::u8>(v);
            }
        }
    }
    return out;
}

yr::asset::ImageRgba8 make_high_contrast_diff(const yr::asset::ImageRgba8& src) {
    auto out = src;
    for (yr::u32 y = 0; y < out.height; ++y) {
        for (yr::u32 x = 0; x < out.width; ++x) {
            const size_t idx = (static_cast<size_t>(y) * out.width + x) * 4;
            const bool checker = ((x / 4u + y / 4u) % 2u) == 0u;
            const yr::u8 v = checker ? 255 : 0;
            out.pixels[idx + 0] = v;
            out.pixels[idx + 1] = static_cast<yr::u8>(255 - v);
            out.pixels[idx + 2] = static_cast<yr::u8>(255 - out.pixels[idx + 2]);
            out.pixels[idx + 3] = 255;
        }
    }
    return out;
}

} // namespace

TEST_CASE("NVIDIA FLIP image diff metrics in compare_images_rgba8", "[postfx][flip]") {
    const auto golden = make_sky_gradient_image(64, 64);

    SECTION("Identical images produce zero FLIP error, SSIM == 1.0, passed == true") {
        auto res = yr::ai_bridge::compare_images_rgba8(golden, golden, 0.99);
        REQUIRE(res.has_value());
        REQUIRE(res->flip_mean == 0.0);
        REQUIRE(res->flip_max == 0.0);
        REQUIRE(res->ssim == 1.0);
        REQUIRE(res->psnr >= 99.0);
        REQUIRE(res->passed == true);
    }

    SECTION("Subtle noise produces moderate non-zero FLIP error (0 < flip_mean < 0.5)") {
        const auto noisy = apply_subtle_noise(golden);
        auto res = yr::ai_bridge::compare_images_rgba8(noisy, golden, 0.99);
        REQUIRE(res.has_value());
        REQUIRE(res->flip_mean > 0.0);
        REQUIRE(res->flip_mean < 0.5);
        REQUIRE(res->flip_max >= res->flip_mean);
        REQUIRE(res->flip_max <= 1.0);
    }

    SECTION("High-contrast difference raises flip_mean and flip_max significantly") {
        const auto noisy = apply_subtle_noise(golden);
        const auto high_contrast = make_high_contrast_diff(golden);

        auto subtle_res = yr::ai_bridge::compare_images_rgba8(noisy, golden, 0.99);
        auto contrast_res = yr::ai_bridge::compare_images_rgba8(high_contrast, golden, 0.99);
        REQUIRE(subtle_res.has_value());
        REQUIRE(contrast_res.has_value());

        REQUIRE(contrast_res->flip_mean > subtle_res->flip_mean);
        REQUIRE(contrast_res->flip_max > subtle_res->flip_max);
        REQUIRE(contrast_res->flip_mean > 0.25);
        REQUIRE(contrast_res->flip_max > 0.5);
        REQUIRE(contrast_res->passed == false);
    }
}
