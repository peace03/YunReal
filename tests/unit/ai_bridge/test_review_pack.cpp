#include "yunreal/ai_bridge/review_pack.hpp"
#include "yunreal/ecs/transform_math.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

namespace {

using yr::u32;
using yr::u8;

yr::asset::ImageRgba8 make_image(u32 w, u32 h, auto&& luma_at) {
    yr::asset::ImageRgba8 img{.width = w, .height = h, .pixels = std::vector<u8>(w * h * 4u)};
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            const u8 v = luma_at(x, y);
            u8* px = &img.pixels[(y * w + x) * 4u];
            px[0] = px[1] = px[2] = v;
            px[3] = 255;
        }
    }
    return img;
}

std::vector<std::string> warnings_of(const yr::asset::ImageRgba8& img) {
    auto s = yr::ai_bridge::analyze_rgba8_exposure(img);
    REQUIRE(s.has_value());
    return s->warnings;
}

const auto kGradient = [](u32 x, u32) { return static_cast<u8>(x * 255u / 63u); };

} // namespace

TEST_CASE("Review pack: default 6-view camera poses aim at the bounds centre",
          "[ai_bridge][review_pack]") {
    const std::array<float, 3> mn{-10.0f, -1.0f, -10.0f};
    const std::array<float, 3> mx{10.0f, 6.0f, 10.0f};
    auto poses = yr::ai_bridge::compute_review_camera_poses(mn, mx);
    REQUIRE(poses.has_value());
    REQUIRE(poses->size() == 6);
    const yr::Vec3 center(0.0f, 2.5f, 0.0f);

    for (std::size_t i = 0; i < poses->size(); ++i) {
        const auto& pose = (*poses)[i];
        CHECK(pose.name == yr::ai_bridge::kDefaultReviewViews[i]);
        for (int k = 0; k < 3; ++k) {
            REQUIRE(std::isfinite(pose.position[k]));
            REQUIRE(std::isfinite(pose.rotation_euler_deg[k]));
        }
        const yr::Vec3 pos(pose.position[0], pose.position[1], pose.position[2]);
        const yr::Vec3 fwd = glm::normalize(yr::Vec3(
            yr::ecs::euler_yxz_deg_to_mat4(pose.rotation_euler_deg) *
            glm::vec4(0.0f, 0.0f, -1.0f, 0.0f)));
        const yr::Vec3 to_center = glm::normalize(center - pos);
        CHECK(glm::dot(fwd, to_center) == Catch::Approx(1.0f).margin(1e-4));
        // Outside the bounding sphere.
        CHECK(glm::length(center - pos) > 10.0f);
        for (std::size_t j = 0; j < i; ++j) {
            const auto& o = (*poses)[j];
            CHECK(glm::length(pos - yr::Vec3(o.position[0], o.position[1], o.position[2])) >
                  1.0f);
        }
    }
    CHECK((*poses)[5].position[1] > 20.0f); // top_down above the scene

    REQUIRE_FALSE(yr::ai_bridge::compute_review_camera_poses(mn, mx, {"nadir"}).has_value());
    REQUIRE_FALSE(yr::ai_bridge::compute_review_camera_poses(mx, mn).has_value());
}

TEST_CASE("Review pack: exposure warnings on synthetic images", "[ai_bridge][review_pack]") {
    using V = std::vector<std::string>;
    CHECK(warnings_of(make_image(64, 64, [](u32, u32) { return u8{0}; })) ==
          V{"near_black_frame", "underexposed", "flat_contrast"});
    CHECK(warnings_of(make_image(64, 64, [](u32 x, u32) { return x < 40 ? u8{255} : u8{128}; })) ==
          V{"overexposed"});
    CHECK(warnings_of(make_image(64, 64, [](u32 x, u32) { return static_cast<u8>(120 + x % 8); })) ==
          V{"flat_contrast"});
    CHECK(warnings_of(make_image(64, 64, kGradient)).empty());

    auto s = yr::ai_bridge::analyze_rgba8_exposure(make_image(64, 64, kGradient));
    REQUIRE(s.has_value());
    CHECK(s->mean_luma == Catch::Approx(0.5).margin(0.01));
    CHECK(s->median_luma == Catch::Approx(0.5).margin(0.02));
    CHECK(s->p05_luma < 0.1);
    CHECK(s->p95_luma > 0.9);

    REQUIRE_FALSE(yr::ai_bridge::analyze_rgba8_exposure({}).has_value());
}

TEST_CASE("Review pack: render.capture_review_pack MCP end-to-end", "[ai_bridge][review_pack][mcp]") {
    namespace fs = std::filesystem;
    const fs::path base = fs::temp_directory_path() / "yr_review_pack_mcp";
    fs::remove_all(base);
    fs::create_directories(base / "root");

    std::vector<yr::ai_bridge::AovCaptureRequest> seen;
    std::vector<std::string> patches;
    yr::ai_bridge::McpEngineHooks hooks;
    hooks.allowed_path_roots = {base / "root"};
    hooks.capture_aov = [&seen](const yr::ai_bridge::AovCaptureRequest& req)
        -> yr::Result<std::vector<std::string>> {
        seen.push_back(req);
        fs::create_directories(fs::path(req.output_dir));
        const std::string png = (fs::path(req.output_dir) / "lit.png").string();
        // top_down renders black so the pack fails; every other view is a healthy gradient.
        const auto img = req.camera_entity == "top_down"
                             ? make_image(64, 32, [](u32, u32) { return u8{0}; })
                             : make_image(64, 32, kGradient);
        if (auto r = yr::asset::write_png_rgba8(png, img); !r) {
            return std::unexpected(r.error());
        }
        return std::vector<std::string>{png};
    };
    hooks.patch_live_scene = [&patches](std::string_view patch) -> yr::Result<std::string> {
        patches.emplace_back(patch);
        return std::string("{}");
    };

    yr::ecs::World world;
    auto registry = yr::ai_bridge::create_mcp_registry();
    yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));

    SECTION("writes per-view captures and review_report.json") {
        auto res = registry->invoke(
            "render.capture_review_pack",
            R"({"output_dir":"pack","width":64,"height":32,"camera_transform_pointer":"/entities/0/components/Transform"})");
        REQUIRE(res.has_value());
        REQUIRE(seen.size() == 6);
        REQUIRE(patches.size() == 6);
        CHECK(patches[0].find(R"("path":"/entities/0/components/Transform/position")") !=
              std::string::npos);
        for (const auto& req : seen) {
            CHECK(fs::path(req.output_dir).parent_path().filename() == "pack");
            CHECK(fs::path(req.output_dir).filename() == req.camera_entity);
            CHECK(req.width == 64);
        }

        yr::ai_bridge::ReviewPackReport report{};
        REQUIRE_FALSE(glz::read_json(report, *res));
        CHECK(report.camera_applied);
        CHECK_FALSE(report.passed);
        REQUIRE(report.views.size() == 6);
        for (const auto& v : report.views) {
            CHECK(v.exposure.warnings.empty() == (v.name != "top_down"));
        }
        const fs::path report_file = base / "root" / "pack" / "review_report.json";
        REQUIRE(fs::exists(report_file));
        CHECK(fs::path(report.report_path) == fs::canonical(report_file));
    }

    SECTION("rejects escapes and limits before capturing") {
        const auto rejected = [&](std::string_view params) {
            return !registry->invoke("render.capture_review_pack", params).has_value();
        };
        const auto escape = registry->invoke("render.capture_review_pack", R"({"output_dir":"../out"})");
        REQUIRE_FALSE(escape.has_value());
        CHECK(escape.error().code == yr::ErrorCode::InvalidArgument);
        CHECK(rejected(R"({"output_dir":"p","scene_path":"../x.json"})"));
        CHECK(rejected(R"({"output_dir":"p","width":5000})"));
        CHECK(rejected(
            R"({"output_dir":"p","views":["hero","hero","hero","hero","hero","hero","hero","hero","hero","hero","hero","hero","hero"]})"));
        CHECK(rejected(R"({"output_dir":"p","views":["nadir"]})"));
        CHECK(seen.empty());
        CHECK_FALSE(fs::exists(base / "out"));
    }
}
