// Cheap-fake ①: the engine's 2D Stable Fluids flipbook bake (vfx_flipbook.hpp) and the recipe field.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/render/vfx_flipbook.hpp"
#include "yunreal/render/vfx_recipe.hpp"

#include <cmath>
#include <fstream>
#include <sstream>
#include <string>

namespace {

using yr::u32;
using yr::render::kVfxFlipbookGrid;
using yr::render::VfxFlipbookImage;

constexpr u32 kCell = 32;

/// Channel c of texel (x, y) of frame k.
double texel(const VfxFlipbookImage& img, u32 k, u32 x, u32 y, u32 c) {
    const u32 ox = (k % kVfxFlipbookGrid) * img.cell_px;
    const u32 oy = (k / kVfxFlipbookGrid) * img.cell_px;
    return img.rgba[(static_cast<std::size_t>(oy + y) * img.width + ox + x) * 4u + c] / 255.0;
}

/// Mean absolute difference of the opacity channel between two frames.
double frame_delta(const VfxFlipbookImage& img, u32 a, u32 b) {
    double sum = 0.0;
    for (u32 y = 0; y < img.cell_px; ++y) {
        for (u32 x = 0; x < img.cell_px; ++x) sum += std::abs(texel(img, a, x, y, 1) - texel(img, b, x, y, 1));
    }
    return sum / (img.cell_px * img.cell_px);
}

std::string read_schema() {
    auto path = yr::render::find_vfx_recipe_schema();
    REQUIRE(path.has_value());
    std::ifstream in(*path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

TEST_CASE("VFX flipbook bake: deterministic looping fire with a rising plume", "[vfx][flipbook]") {
    auto a = yr::render::bake_vfx_flipbook("fire", kCell, 7);
    REQUIRE(a.has_value());
    CHECK(a->width == kCell * kVfxFlipbookGrid);
    CHECK(a->height == kCell * kVfxFlipbookGrid);
    REQUIRE(a->rgba.size() == static_cast<std::size_t>(a->width) * a->height * 4u);
    auto b = yr::render::bake_vfx_flipbook("fire", kCell, 7);
    REQUIRE(b.has_value());
    CHECK(a->rgba == b->rgba);

    // The flame sits in the lower half of the card and never reaches the card border.
    double lower = 0.0, upper = 0.0, border = 0.0, mv_up = 0.0, weight = 0.0;
    for (u32 k = 0; k < yr::render::kVfxFlipbookFrames; ++k) {
        for (u32 y = 0; y < kCell; ++y) {
            for (u32 x = 0; x < kCell; ++x) {
                const double o = texel(*a, k, x, y, 1);
                (y >= kCell / 2 ? lower : upper) += o;
                if (x == 0 || y == 0 || x + 1 == kCell || y + 1 == kCell) border += o;
                mv_up += o * (0.5 - texel(*a, k, x, y, 3)); // image y runs down: rising = A below 0.5
                weight += o;
            }
        }
    }
    INFO("lower " << lower << " upper " << upper << " border " << border);
    CHECK(lower > 1.5 * upper);
    CHECK(upper > 0.0);
    CHECK(border < 1e-3 * weight);
    CHECK(mv_up / weight > 0.01);

    // Loop: the jump from the last frame back to the first is an ordinary step, not a cut.
    double step = 0.0;
    for (u32 k = 0; k + 1 < yr::render::kVfxFlipbookFrames; ++k) step += frame_delta(*a, k, k + 1);
    step /= yr::render::kVfxFlipbookFrames - 1;
    const double seam = frame_delta(*a, yr::render::kVfxFlipbookFrames - 1, 0);
    INFO("mean step " << step << " seam " << seam);
    CHECK(step > 0.0);
    CHECK(seam < 2.5 * step);
}

TEST_CASE("VFX flipbook bake: smoke differs from fire, bad inputs fail", "[vfx][flipbook]") {
    auto fire = yr::render::cached_vfx_flipbook("fire", kCell, 7);
    auto smoke = yr::render::cached_vfx_flipbook("smoke", kCell, 7);
    REQUIRE(fire.has_value());
    REQUIRE(smoke.has_value());
    CHECK((*fire)->rgba != (*smoke)->rgba);
    auto again = yr::render::cached_vfx_flipbook("fire", kCell, 7);
    REQUIRE(again.has_value());
    CHECK(*again == *fire); // cached: baked once
    CHECK_FALSE(yr::render::bake_vfx_flipbook("plasma", kCell, 7).has_value());
    CHECK_FALSE(yr::render::bake_vfx_flipbook("fire", 8, 7).has_value());
}

TEST_CASE("VFX recipe: flipbook field parses, lints as a warning, defaults to off", "[vfx][flipbook]") {
    const std::string schema = read_schema();
    const std::string json = R"({ "version": "0", "name": "fb",
      "layers": [ { "name": "flame", "renderer": "sprite", "count": 4, "lifetime_sec": 2,
                    "flipbook": { "source": "fire", "fps": 30, "resolution": 64 } },
                  { "name": "plain", "renderer": "sprite", "count": 4, "lifetime_sec": 2 } ] })";
    auto r = yr::render::parse_vfx_recipe(json, schema);
    REQUIRE(r.has_value());
    CHECK(r->layers[0].flipbook.source == "fire");
    CHECK(r->layers[0].flipbook.fps == 30.0f);
    CHECK(r->layers[0].flipbook.resolution == 64u);
    CHECK(r->layers[0].flipbook.motion_vectors);
    CHECK(r->layers[1].flipbook.source.empty());
    bool flipbook_warning = false;
    for (const auto& issue : yr::render::lint_vfx_recipe(*r)) {
        CHECK(issue.severity == "warning");
        flipbook_warning = flipbook_warning || issue.path == "$.layers[0].flipbook";
    }
    CHECK(flipbook_warning);

    const std::string bad = R"({ "version": "0", "name": "fb",
      "layers": [ { "name": "flame", "renderer": "sprite", "count": 4, "lifetime_sec": 2,
                    "flipbook": { "source": "lava" } } ] })";
    CHECK_FALSE(yr::render::parse_vfx_recipe(bad, schema).has_value());
}
