// Render-free silhouette comparison: a self-projected reference matches, an X-stretched mesh and a
// mesh with its top cut off are caught with the right slices and hints, under 100 ms (Release).
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/mesh_recipe.hpp"
#include "yunreal/asset/mesh_shape_diff.hpp"

#include <algorithm>
#include <string>

namespace {

using yr::u32;
using yr::u8;

/// A stepped tower (front view): base 1.0 x 0.4, middle 0.6 x 0.8, top 0.3 x 0.4 meters.
/// `sx` stretches every part along X; `with_top` false cuts the top block off.
std::vector<yr::asset::PartMesh> tower(double sx = 1.0, bool with_top = true) {
    const auto block = [&](const char* name, double w, double h, double y) {
        return std::string(R"({"name":")") + name + R"(","shape":{"op":"translate","offset":[0,)" +
               std::to_string(y + h / 2) + R"(,0],"children":[{"op":"box","size":[)" + std::to_string(w * sx) + "," +
               std::to_string(h) + ",0.5]}]}}";
    };
    std::string json = R"({"parts":[)" + block("base", 1.0, 0.4, 0.0) + "," + block("middle", 0.6, 0.8, 0.4);
    if (with_top) {
        json += "," + block("top", 0.3, 0.4, 1.2);
    }
    json += "]}";
    auto model = yr::asset::build_mesh_recipe(json);
    REQUIRE(model.has_value());
    return model->parts;
}

/// The silhouette as an RGBA image: alpha cut-out, or black on a white background.
yr::asset::ImageRgba8 to_image(const yr::asset::SilhouetteMask& m, bool alpha) {
    yr::asset::ImageRgba8 img{.width = m.width, .height = m.height};
    img.pixels.resize(static_cast<std::size_t>(m.width) * m.height * 4);
    for (std::size_t i = 0; i < m.pixels.size(); ++i) {
        const u8 c = m.pixels[i] ? u8{20} : u8{250};
        img.pixels[i * 4] = img.pixels[i * 4 + 1] = img.pixels[i * 4 + 2] = c;
        img.pixels[i * 4 + 3] = alpha ? (m.pixels[i] ? u8{255} : u8{0}) : u8{255};
    }
    return img;
}

yr::asset::SilhouetteMask reference(bool alpha = true) {
    const auto parts = tower();
    auto mask = yr::asset::render_silhouette(parts, yr::asset::ShapeView::front, 480, 640, 40);
    REQUIRE(mask.has_value());
    auto ref = yr::asset::reference_mask(to_image(*mask, alpha),
                                         alpha ? yr::asset::BackgroundMode::alpha : yr::asset::BackgroundMode::corner_color);
    REQUIRE(ref.has_value());
    CHECK(ref->pixels == mask->pixels);
    return *ref;
}

yr::asset::ShapeDiffResult diff(const std::vector<yr::asset::PartMesh>& parts, const yr::asset::SilhouetteMask& ref) {
    auto r = yr::asset::diff_shape(parts, ref, {.view = yr::asset::ShapeView::front, .slices = 8});
    REQUIRE(r.has_value());
    return std::move(*r);
}

} // namespace

TEST_CASE("Shape diff: a self-projected reference matches", "[asset][shape_diff]") {
    for (const bool alpha : {true, false}) {
        const auto r = diff(tower(), reference(alpha)).report;
        WARN("self: iou " << r.silhouette_iou << " chamfer " << r.contour_chamfer_px << " aspect "
                          << r.aspect_ratio_err_pct << "% align " << r.align.mode << " " << r.diff_ms << " ms");
        CHECK(r.silhouette_iou >= 0.95);
        CHECK(r.aspect_ratio_err_pct <= 2.0);
        CHECK(r.contour_chamfer_px < 1.0);
        CHECK(r.global_scale_x_hint == 1.0);
        for (const auto& s : r.slice_errors) {
            CHECK(s.status == "ok");
        }
    }
}

TEST_CASE("Shape diff: a mesh stretched 1.5x along X is caught slice by slice", "[asset][shape_diff]") {
    const auto ref = reference();
    const auto result = diff(tower(1.5), ref);
    const auto& r = result.report;
    WARN("stretched: iou " << r.silhouette_iou << " aspect " << r.aspect_ratio_err_pct << "% global hint "
                           << r.global_scale_x_hint << " align " << r.align.mode);
    CHECK(r.silhouette_iou < 0.75);
    CHECK(r.aspect_ratio_err_pct == Catch::Approx(50.0).margin(2.0));
    CHECK(r.align.mode == "fit_height");
    CHECK(r.global_scale_x_hint == Catch::Approx(1.0 / 1.5).margin(0.03));
    REQUIRE(r.slice_errors.size() == 8);
    for (const auto& s : r.slice_errors) {
        CHECK(s.status == "too_wide");
        CHECK(s.width_err_pct == Catch::Approx(50.0).margin(5.0));
        CHECK(s.scale_x_hint == Catch::Approx(1.0 / 1.5).margin(0.03));
        CHECK(std::abs(s.offset_x_m) < 0.01);
    }
    // The overlay has mesh-only (red) pixels and no reference-only (blue) ones.
    const auto overlay = yr::asset::shape_diff_overlay(result);
    std::size_t red = 0, blue = 0;
    for (std::size_t i = 0; i < overlay.pixels.size(); i += 4) {
        red += overlay.pixels[i] == 230 ? 1u : 0u;
        blue += overlay.pixels[i + 2] == 235 ? 1u : 0u;
    }
    CHECK(red > 1000);
    CHECK(blue < 50);
}

TEST_CASE("Shape diff: a cut-off top is missing in the top slices only", "[asset][shape_diff]") {
    const auto r = diff(tower(1.0, false), reference()).report;
    WARN("cut: iou " << r.silhouette_iou << " align " << r.align.mode);
    CHECK(r.silhouette_iou < 0.92);
    CHECK(r.silhouette_iou > 0.8);
    CHECK(r.align.mode == "fit_width_bottom");
    REQUIRE(r.slice_errors.size() == 8);
    for (const auto& s : r.slice_errors) {
        if (s.index < 2) { // the top block's bands (a boundary row may round into band 1)
            CHECK(s.mesh_width_px < 0.1 * s.ref_width_px);
            CHECK(s.status != "ok");
        } else {
            CHECK(s.status == "ok");
        }
    }
    CHECK(r.slice_errors[0].status == "missing");
}

TEST_CASE("Shape diff: views, timing and invalid input", "[asset][shape_diff]") {
    const auto parts = tower();
    // Side view: depth 0.5 by height 1.6.
    auto side = yr::asset::render_silhouette(parts, yr::asset::ShapeView::side, 256, 256, 8);
    REQUIRE(side.has_value());
    auto r = yr::asset::diff_shape(parts, *side, {.view = yr::asset::ShapeView::side});
    REQUIRE(r.has_value());
    CHECK(r->report.silhouette_iou >= 0.95);
    CHECK(r->report.mesh_aspect == Catch::Approx(0.5 / 1.6).epsilon(0.01));
    auto top = yr::asset::render_silhouette(parts, yr::asset::ShapeView::top, 256, 256, 8);
    REQUIRE(top.has_value());
    CHECK(yr::asset::diff_shape(parts, *top, {.view = yr::asset::ShapeView::top})->report.silhouette_iou >= 0.95);

    // Single-view diagnosis time (the reference is 480 x 640, working frame 256).
    const auto ref = reference();
    double best = 1e9;
    for (int i = 0; i < 5; ++i) {
        best = std::min(best, diff(parts, ref).report.diff_ms);
    }
    WARN("shape diff best of 5: " << best << " ms");
#ifdef NDEBUG
    CHECK(best < 100.0);
#endif

    CHECK_FALSE(yr::asset::parse_shape_view("back").has_value());
    CHECK_FALSE(yr::asset::parse_background_mode("magic").has_value());
    yr::asset::SilhouetteMask empty{.width = 4, .height = 4, .pixels = std::vector<u8>(16, 0)};
    CHECK_FALSE(yr::asset::diff_shape(parts, empty).has_value());
    CHECK_FALSE(yr::asset::diff_shape({}, ref).has_value());
    CHECK_FALSE(yr::asset::diff_shape(parts, ref, {.slices = 0}).has_value());
    yr::asset::ImageRgba8 blank{.width = 2, .height = 2, .pixels = std::vector<u8>(16, 0)};
    CHECK_FALSE(yr::asset::reference_mask(blank, yr::asset::BackgroundMode::alpha).has_value());
}
