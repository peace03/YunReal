// ECR-G03 octahedral impostor tests: hemi-oct round trip and cell directions (CPU mirror of the
// shaders), and the impostor silhouette matching the mesh from 8 directions.
#include "foliage_test_helpers.hpp"

#include <catch2/catch_approx.hpp>

#include "yunreal/core/rng.hpp"

#include <cmath>
#include <set>

using namespace yr;
using namespace yr::pbr_test;
using namespace yr::terrain_test;
using namespace yr::foliage_test;
namespace fo = yr::render::foliage;

TEST_CASE("Hemi-octahedral mapping round-trips upper-hemisphere directions", "[pbr][foliage][impostor]") {
    Rng rng(7);
    f32 worst = 0.0f;
    for (int i = 0; i < 10000; ++i) {
        const Vec3 d = glm::normalize(Vec3(rng.range_f32(-1.0f, 1.0f), rng.range_f32(0.0f, 1.0f), rng.range_f32(-1.0f, 1.0f)));
        const Vec2 uv = fo::hemi_oct_encode(d);
        REQUIRE(uv.x >= 0.0f);
        REQUIRE(uv.x <= 1.0f);
        REQUIRE(uv.y >= 0.0f);
        REQUIRE(uv.y <= 1.0f);
        worst = std::max(worst, glm::length(fo::hemi_oct_decode(uv) - d));
    }
    CHECK(worst < 1e-5f);
    CHECK(glm::length(fo::hemi_oct_decode(Vec2(0.5f)) - Vec3(0.0f, 1.0f, 0.0f)) < 1e-6f);
    std::set<std::pair<int, int>> distinct;
    for (u32 y = 0; y < render::kFoliageImpostorGrid; ++y) {
        for (u32 x = 0; x < render::kFoliageImpostorGrid; ++x) {
            const Vec3 d = fo::impostor_cell_direction(x, y);
            CHECK(d.y >= 0.0f);
            CHECK(glm::length(d) == Catch::Approx(1.0f).margin(1e-5f));
            const Vec2 uv = fo::hemi_oct_encode(d) * static_cast<f32>(render::kFoliageImpostorGrid);
            CHECK(static_cast<u32>(uv.x) == x); // the direction lands back in its own cell
            CHECK(static_cast<u32>(uv.y) == y);
            distinct.insert({static_cast<int>(d.x * 1e4f), static_cast<int>(d.z * 1e4f)});
        }
    }
    CHECK(distinct.size() == 64u);
}

TEST_CASE("Foliage impostors match the mesh silhouette from 8 directions", "[pbr][foliage][impostor][vulkan]") {
    FoliageRig rig;
    if (!rig.init_foliage(false, [](f32, f32) { return -500.0f; })) return;
    auto& sp = rig.data.species[0];
    auto baked = rig.pbr.bake_foliage_impostor(*rig.device, sp.lod0, sp.bounds);
    REQUIRE(baked.has_value());
    sp.impostor = *baked;
    sp.fade_width_m = 0.01f;
    sp.cull_distance_m = 1000.0f;
    rig.set_instances({render::FoliageInstance{.yaw = 0.3f}});
    DepthReader reader;
    reader.init(*rig.device);
    const auto coverage = [&](const render::PbrCameraData& cam, bool impostor_only) {
        sp.lod1_distance_m = impostor_only ? 0.0f : 1000.0f;
        sp.impostor_distance_m = impostor_only ? 0.01f : 1000.0f;
        rig.pbr.set_foliage(rig.data);
        auto cmd = rig.device->create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        REQUIRE(rig.pbr.render_gbuffer(*rig.device, **cmd, cam, {}, rig.bundle.targets).has_value());
        reader.record(*rig.device, **cmd, rig.bundle.targets.depth, rig.width, rig.height);
        (*cmd)->end();
        REQUIRE(rig.device->submit(**cmd).has_value());
        rig.device->wait_idle();
        std::vector<bool> mask;
        for (const f32 d : reader.read(*rig.device)) mask.push_back(d > 0.0f);
        return mask;
    };
    for (u32 k = 0; k < 8u; ++k) {
        const f32 a = static_cast<f32>(k) * glm::radians(45.0f) + 0.1f;
        const Vec3 eye(4.0f * std::cos(a), 1.8f, 4.0f * std::sin(a));
        const auto cam = camera_at(eye, Vec3(0.0f, 1.0f, 0.0f), rig.width, rig.height);
        const auto mesh = coverage(cam, false);
        const auto imp = coverage(cam, true);
        u32 both = 0;
        u32 either = 0;
        u32 mesh_px = 0;
        u32 imp_px = 0;
        for (usize i = 0; i < mesh.size(); ++i) {
            both += (mesh[i] && imp[i]) ? 1u : 0u;
            either += (mesh[i] || imp[i]) ? 1u : 0u;
            mesh_px += mesh[i] ? 1u : 0u;
            imp_px += imp[i] ? 1u : 0u;
        }
        const f32 iou = either > 0u ? static_cast<f32>(both) / static_cast<f32>(either) : 0.0f;
        const f32 count_error = std::abs(static_cast<f32>(imp_px) - static_cast<f32>(mesh_px)) /
                                std::max(static_cast<f32>(mesh_px), 1.0f);
        INFO("direction " << k << ": mesh " << mesh_px << " px, impostor " << imp_px << " px, IoU " << iou);
        CHECK(mesh_px > 300u);
        CHECK(count_error < 0.2f);
        CHECK(iou > 0.7f);
    }
    reader.destroy(*rig.device);
    rig.device->wait_idle();
    rig.device->destroy_texture(sp.impostor.albedo_alpha);
    rig.device->destroy_texture(sp.impostor.normal_thickness);
    CHECK(rig.device->validation_error_count() == 0u);
}
