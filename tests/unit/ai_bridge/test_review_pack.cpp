#include "yunreal/ai_bridge/review_pack.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/transform_math.hpp"
#include "test_temp.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

// Glaze reflection needs external linkage.
struct ReviewPackPatchOp {
    std::string op;
    std::string path;
    std::array<float, 3> value{};
};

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

// Asserts `patch` replaces the camera Transform with the given position / rotation.
void check_transform_patch(const std::string& patch,
                           const std::array<float, 3>& position,
                           const std::array<float, 3>& rotation) {
    std::vector<ReviewPackPatchOp> ops;
    REQUIRE_FALSE(glz::read_json(ops, patch));
    REQUIRE(ops.size() == 2);
    CHECK(ops[0].path == "/entities/0/components/Transform/position");
    CHECK(ops[0].value == position);
    CHECK(ops[1].path == "/entities/0/components/Transform/rotation_euler_deg");
    CHECK(ops[1].value == rotation);
}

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
    const fs::path base = yr::test::unique_temp_path("yr_review_pack_mcp");
    fs::remove_all(base);
    fs::create_directories(base / "root");

    std::vector<yr::ai_bridge::AovCaptureRequest> seen;
    std::vector<std::string> patches;
    std::string fail_view; // capture_aov fails for this view when set
    yr::ai_bridge::McpEngineHooks hooks;
    hooks.allowed_path_roots = {base / "root"};
    hooks.capture_aov = [&seen, &fail_view](const yr::ai_bridge::AovCaptureRequest& req)
        -> yr::Result<std::vector<std::string>> {
        seen.push_back(req);
        const std::string view = fs::path(req.output_dir).filename().string();
        if (view == fail_view) {
            return yr::make_error(yr::ErrorCode::RhiError, "simulated device lost");
        }
        fs::create_directories(fs::path(req.output_dir));
        const std::string png = (fs::path(req.output_dir) / "lit.png").string();
        // top_down renders black so the pack fails; every other view is a healthy gradient.
        const auto img = view == "top_down"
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

    // Live camera whose original Transform must come back after every capture.
    yr::ecs::World world;
    REQUIRE(yr::ecs::load_scene_json(
                world,
                R"({"version":"1.0","entities":[{"id":"cam","components":{"Transform":{"position":[1,2,3],"rotation_euler_deg":[10,45,0]}}}]})")
                .has_value());
    const std::array<float, 3> orig_pos{1.0f, 2.0f, 3.0f};
    const std::array<float, 3> orig_rot{10.0f, 45.0f, 0.0f};
    constexpr std::string_view kCameraArgs =
        R"("width":64,"height":32,"camera_transform_pointer":"/entities/0/components/Transform")";
    auto registry = yr::ai_bridge::create_mcp_registry();
    yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));

    SECTION("writes per-view captures and review_report.json") {
        auto res = registry->invoke(
            "render.capture_review_pack",
            R"({"output_dir":"pack",)" + std::string(kCameraArgs) + "}");
        REQUIRE(res.has_value());
        REQUIRE(seen.size() == 6);
        REQUIRE(patches.size() == 7); // 6 poses + restore
        CHECK(patches[0].find(R"("path":"/entities/0/components/Transform/position")") !=
              std::string::npos);
        check_transform_patch(patches.back(), orig_pos, orig_rot);
        for (const auto& req : seen) {
            CHECK(fs::path(req.output_dir).parent_path().filename() == "pack");
            CHECK(req.camera_entity == "cam"); // the entity behind camera_transform_pointer
            CHECK(req.frames == 16);           // default warm-up: TAA / AE / clouds / SVT settle
            CHECK(req.width == 64);
        }

        yr::ai_bridge::ReviewPackReport report{};
        REQUIRE_FALSE(glz::read_json(report, *res));
        CHECK(report.camera_applied);
        CHECK(report.camera_restored);
        CHECK_FALSE(report.passed);
        REQUIRE(report.views.size() == 6);
        for (const auto& v : report.views) {
            CHECK(v.exposure.warnings.empty() == (v.name != "top_down"));
        }
        const fs::path report_file = base / "root" / "pack" / "review_report.json";
        REQUIRE(fs::exists(report_file));
        CHECK(fs::path(report.report_path) == fs::canonical(report_file));
    }

    SECTION("mid-view failure restores the camera and keeps a partial report") {
        fail_view = "orbit_back";
        auto res = registry->invoke("render.capture_review_pack",
                                    R"({"output_dir":"pack",)" + std::string(kCameraArgs) + "}");
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().code == yr::ErrorCode::RhiError);
        CHECK(res.error().detail.find("review_report.json") != std::string::npos);
        REQUIRE(seen.size() == 4);
        REQUIRE(patches.size() == 5); // hero, front, right, back poses + restore
        check_transform_patch(patches.back(), orig_pos, orig_rot);

        yr::ai_bridge::ReviewPackReport report{};
        REQUIRE_FALSE(glz::read_file_json(
            report, (base / "root" / "pack" / "review_report.json").string(), std::string{}));
        CHECK(report.camera_restored);
        CHECK_FALSE(report.passed);
        REQUIRE(report.views.size() == 4);
        for (std::size_t i = 0; i < 3; ++i) {
            CHECK(report.views[i].error.empty());
            CHECK_FALSE(report.views[i].analyzed_path.empty());
        }
        CHECK(report.views[3].name == "orbit_back");
        CHECK(report.views[3].error.find("simulated device lost") != std::string::npos);
    }

    SECTION("unresolvable camera pointer is rejected before any patch") {
        CHECK_FALSE(registry
                        ->invoke("render.capture_review_pack",
                                 R"({"output_dir":"pack","camera_transform_pointer":"/entities/9/components/Transform"})")
                        .has_value());
        CHECK(patches.empty());
        CHECK(seen.empty());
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

TEST_CASE("Review pack: the primary camera is resolved when no pointer is given",
          "[ai_bridge][review_pack][mcp]") {
    namespace fs = std::filesystem;
    const fs::path base = yr::test::unique_temp_path("yr_review_pack_primary");
    fs::remove_all(base);
    fs::create_directories(base);

    std::vector<yr::ai_bridge::AovCaptureRequest> seen;
    std::vector<std::string> patches;
    yr::ai_bridge::McpEngineHooks hooks;
    hooks.capture_aov = [&seen](const yr::ai_bridge::AovCaptureRequest& req)
        -> yr::Result<std::vector<std::string>> {
        seen.push_back(req);
        fs::create_directories(fs::path(req.output_dir));
        const std::string png = (fs::path(req.output_dir) / "lit.png").string();
        if (auto r = yr::asset::write_png_rgba8(png, make_image(64, 32, kGradient)); !r) {
            return std::unexpected(r.error());
        }
        return std::vector<std::string>{png};
    };
    hooks.patch_live_scene = [&patches](std::string_view patch) -> yr::Result<std::string> {
        patches.emplace_back(patch);
        return std::string("{}");
    };
    yr::ecs::World world;
    REQUIRE(yr::ecs::load_scene_json(world, R"({"version":"1.0","entities":[
        {"id":"spare","components":{"Transform":{"position":[9,9,9]},"Camera":{}}},
        {"id":"hero_cam","components":{"Transform":{"position":[1,2,3]},"Camera":{"primary":true}}}]})")
                .has_value());
    auto registry = yr::ai_bridge::create_mcp_registry();
    yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));

    std::string dir;
    REQUIRE_FALSE(glz::write_json((base / "pack").generic_string(), dir));
    auto res = registry->invoke("render.capture_review_pack",
                                R"({"output_dir":)" + dir + R"(,"width":64,"height":32,"frames":3})");
    REQUIRE(res.has_value());
    yr::ai_bridge::ReviewPackReport report{};
    REQUIRE_FALSE(glz::read_json(report, *res));
    CHECK(report.camera_applied);
    CHECK(report.camera_restored);
    CHECK(report.camera_entity == "hero_cam");
    REQUIRE(seen.size() == 6);
    REQUIRE(patches.size() == 7);
    CHECK(seen.front().camera_entity == "hero_cam");
    CHECK(seen.front().frames == 3); // an explicit frame count is respected
    for (std::size_t i = 0; i < 6; ++i) {
        CHECK(patches[i].find("/entities/") != std::string::npos);
        for (std::size_t j = 0; j < i; ++j) {
            CHECK(patches[i] != patches[j]); // six distinct poses
        }
    }
    fs::remove_all(base);
}

TEST_CASE("Review pack aborts before posing when the scene cannot be snapshotted",
          "[ai_bridge][review_pack][snapshot]") {
    int patches = 0;
    int captures = 0;
    yr::ai_bridge::McpEngineHooks hooks;
    hooks.capture_aov = [&captures](const yr::ai_bridge::AovCaptureRequest&)
        -> yr::Result<std::vector<std::string>> {
        ++captures;
        return std::vector<std::string>{};
    };
    hooks.patch_live_scene = [&patches](std::string_view) -> yr::Result<std::string> {
        ++patches;
        return std::string("{}");
    };
    hooks.snapshot_entities = []() -> yr::Result<std::string> {
        return yr::make_error(yr::ErrorCode::ParseError, "snapshot failed");
    };
    yr::ecs::World world;
    REQUIRE(yr::ecs::load_scene_json(world, R"({"version":"1.0","entities":[
        {"id":"cam","components":{"Transform":{},"Camera":{"primary":true}}}]})")
                .has_value());
    auto registry = yr::ai_bridge::create_mcp_registry();
    yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));

    const auto res = registry->invoke("render.capture_review_pack", R"({"output_dir":"yr_snapshot_fail"})");
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error().message.find("snapshot failed") != std::string::npos);
    CHECK(patches == 0);
    CHECK(captures == 0);
    CHECK_FALSE(std::filesystem::exists("yr_snapshot_fail"));
}
