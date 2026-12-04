// ECR-G03 GPU-driven foliage acceptance tests: constant draw calls, frustum and 2-phase Hi-Z
// culling (exact image with occlusion on/off, also right after a camera cut), CSM casters behind
// the camera and hole-free LOD cross-fades.
#include "foliage_test_helpers.hpp"

#include <cmath>

using namespace yr;
using namespace yr::pbr_test;
using namespace yr::terrain_test;
using namespace yr::foliage_test;

namespace {

const auto kFlat = [](f32, f32) { return 0.0f; };

} // namespace

TEST_CASE("Foliage draw calls stay constant from 1k to 200k visible instances", "[pbr][foliage][vulkan]") {
    FoliageRig rig;
    if (!rig.init_foliage(false, kFlat)) return;
    rig.data.occlusion_culling = false;
    const auto cam = camera_at(Vec3(0.0f, 300.0f, 0.0f), Vec3(0.0f, 0.0f, 0.01f), rig.width, rig.height);

    rig.set_instances(grid(32, 32, -8.0f, -8.0f, 0.5f));
    rig.frame(cam);
    const auto small = rig.stats();
    const u64 small_calls = rig.foliage_draw_calls();

    rig.set_instances(grid(450, 450, -112.25f, -112.25f, 0.5f));
    rig.frame(cam);
    const auto big = rig.stats();
    const u64 big_calls = rig.foliage_draw_calls();
    INFO("visible " << small.visible_instances << " -> " << big.visible_instances << ", calls " << small_calls
                    << " -> " << big_calls);
    CHECK(small.visible_instances == 1024u);
    CHECK(big.visible_instances >= 200000u);
    CHECK(big.total_instances == 202500u);
    CHECK(small_calls > 0u);
    CHECK(small_calls == big_calls);
    // The CPU-side draw count exposed to scripts / frame_report matches the RHI count of the
    // G-Buffer passes (both phases); cull / Hi-Z dispatches are not draws of the foliage.
    u64 gbuffer_calls = 0;
    for (const auto& t : rig.device->last_pass_timings()) {
        if (t.pass_name.starts_with("foliage_gbuffer")) gbuffer_calls += t.draw_calls;
    }
    CHECK(big.camera_draw_calls > 0u);
    CHECK(big.camera_draw_calls == gbuffer_calls);
    CHECK(big.shadow_draw_calls == 0u);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Foliage behind the camera is frustum culled", "[pbr][foliage][vulkan]") {
    FoliageRig rig;
    if (!rig.init_foliage(false, kFlat)) return;
    rig.set_instances(grid(100, 100, 5.0f, -25.0f, 0.5f));
    rig.frame(camera_at(Vec3(0.0f, 2.0f, 0.0f), Vec3(60.0f, 2.0f, 0.0f), rig.width, rig.height));
    const auto front = rig.stats();
    rig.frame(camera_at(Vec3(0.0f, 2.0f, 0.0f), Vec3(-60.0f, 2.0f, 0.0f), rig.width, rig.height));
    const auto back = rig.stats();
    INFO("front " << front.visible_instances << ", rotated 180 degrees " << back.visible_instances);
    CHECK(front.visible_instances > 3000u);
    CHECK(back.visible_instances == 0u);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Foliage 2-phase Hi-Z culls behind walls without changing the image", "[pbr][foliage][vulkan]") {
    FoliageRig rig;
    // 30 m wall at world x in [20, 22].
    const auto wall = [](f32 x, f32) { return (x >= 148.0f && x <= 150.0f) ? 30.0f : 0.0f; };
    if (!rig.init_foliage(false, wall)) return;
    rig.set_instances(grid(80, 80, 40.0f, -20.0f, 0.5f));
    const auto behind = camera_at(Vec3(0.0f, 2.0f, 0.0f), Vec3(60.0f, 2.0f, 0.0f), rig.width, rig.height);
    const auto over = camera_at(Vec3(10.0f, 60.0f, 0.0f), Vec3(60.0f, 0.0f, 0.0f), rig.width, rig.height);

    rig.data.occlusion_culling = false;
    rig.frame(behind);
    const auto open = rig.stats();
    rig.data.occlusion_culling = true;
    rig.frame(behind); // builds the Hi-Z
    rig.frame(behind);
    const auto walled = rig.stats();
    INFO("visible without occlusion " << open.visible_instances << ", behind the wall " << walled.visible_instances
                                      << ", phase-1 rejected " << walled.phase1_rejected);
    CHECK(open.visible_instances > 3000u);
    CHECK(walled.visible_instances * 20u < open.visible_instances);

    // Camera cut: the first frame over the wall still tests against the old Hi-Z in phase 1;
    // phase 2 must recover everything so the image equals the occlusion-free one.
    rig.frame(over);
    const auto cut = rig.stats();
    const auto albedo_on = rig.device->readback_texture(rig.bundle.targets.albedo);
    const auto normal_on = rig.device->readback_texture(rig.bundle.targets.normal);
    rig.data.occlusion_culling = false;
    rig.frame(over);
    const auto albedo_off = rig.device->readback_texture(rig.bundle.targets.albedo);
    const auto normal_off = rig.device->readback_texture(rig.bundle.targets.normal);
    REQUIRE(albedo_on.has_value());
    REQUIRE(albedo_off.has_value());
    REQUIRE(normal_on.has_value());
    REQUIRE(normal_off.has_value());
    INFO("cut frame: phase-1 rejected " << cut.phase1_rejected << ", recovered " << cut.phase2_recovered);
    CHECK(cut.phase2_recovered > 1000u);
    // Exact up to depth ties: the crossed quads of neighbouring plants meet at equal depth and the
    // atomic list order (not the occlusion test) picks the winner there.
    const usize tie_budget = static_cast<usize>(rig.width) * rig.height / 2000u;
    CHECK(differing_texels(*albedo_on, *albedo_off, 4u) <= tie_budget);
    CHECK(differing_texels(*normal_on, *normal_off, 8u) <= tie_budget);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Foliage stats start over with new instance data and are invalid without foliage",
          "[pbr][foliage][vulkan]") {
    FoliageRig rig;
    if (!rig.init_foliage(false, kFlat)) return;
    rig.data.occlusion_culling = false;
    const auto cam = camera_at(Vec3(0.0f, 300.0f, 0.0f), Vec3(0.0f, 0.0f, 0.01f), rig.width, rig.height);

    rig.set_instances(grid(32, 32, -8.0f, -8.0f, 0.5f));
    rig.frame(cam);
    CHECK(rig.stats().total_instances == 1024u);

    // New instance data (scene change / rebuild): the old counters are not reported against it.
    rig.set_instances(grid(8, 8, -2.0f, -2.0f, 0.5f));
    CHECK_FALSE(rig.pbr.last_foliage_stats(*rig.device).valid);
    rig.frame(cam);
    const auto s = rig.stats();
    CHECK(s.total_instances == 64u);
    CHECK(s.visible_instances == 64u);
    CHECK(s.camera_draw_calls > 0u);

    // A field with zero instances renders nothing: invalid, not the previous counters.
    rig.data.instance_count = 0;
    rig.data.species[0].instance_count = 0;
    rig.frame(cam);
    const auto empty = rig.pbr.last_foliage_stats(*rig.device);
    CHECK_FALSE(empty.valid);
    CHECK(empty.total_instances == 0u);
    CHECK(empty.camera_draw_calls == 0u);

    rig.pbr.set_foliage(std::nullopt);
    CHECK_FALSE(rig.pbr.last_foliage_stats(*rig.device).valid);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Foliage behind the camera still casts a ground shadow", "[pbr][foliage][vulkan][csm]") {
    FoliageRig rig;
    if (!rig.init_foliage(true, kFlat)) return;
    render::PbrLightData lights{};
    lights.sun.color = {1.0f, 1.0f, 1.0f};
    lights.sun.intensity_lux = 100000.0f;
    lights.sun.cast_shadows = true;
    lights.sun_direction = {0.9f, -0.44f, 0.0f}; // low sun from -x: shadows reach toward +x
    const auto cam = camera_at(Vec3(0.0f, 3.0f, 0.0f), Vec3(10.0f, 0.0f, 0.0f), rig.width, rig.height);
    // A row of 3x plants (6 m tall) 6 m behind the camera, and the same row far away (no shadow).
    auto row = grid(1, 9, -6.0f, -4.0f, 1.0f);
    for (auto& i : row) i.scale = 3.0f;
    auto far_row = row;
    for (auto& i : far_row) i.position[2] += 100.0f;

    rig.set_instances(far_row);
    rig.frame(cam, &lights);
    const auto lit = rig.device->readback_texture(rig.bundle.hdr_lit);
    rig.set_instances(row);
    rig.frame(cam, &lights);
    const auto shaded = rig.device->readback_texture(rig.bundle.hdr_lit);
    const auto s = rig.stats();
    REQUIRE(lit.has_value());
    REQUIRE(shaded.has_value());
    u32 darker = 0;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            const f32 a = luminance(read_rgba16f(*lit, rig.width, x, y));
            const f32 b = luminance(read_rgba16f(*shaded, rig.width, x, y));
            darker += (a > 0.0f && b < 0.5f * a) ? 1u : 0u;
        }
    }
    INFO("visible " << s.visible_instances << ", shadow casters " << s.shadow_casters << ", shadowed pixels "
                    << darker);
    CHECK(s.visible_instances == 0u);
    CHECK(s.shadow_casters > 0u);
    CHECK(s.shadow_draw_calls > 0u);
    CHECK(darker > 200u);
    bool timed = false;
    for (const auto& t : rig.device->last_pass_timings()) timed = timed || t.pass_name.starts_with("foliage_shadow_");
    CHECK(timed);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Foliage LOD cross-fades leave no holes and never pop", "[pbr][foliage][vulkan]") {
    FoliageRig rig;
    if (!rig.init_foliage(false, [](f32, f32) { return -500.0f; })) return;
    DepthReader reader;
    reader.init(*rig.device);
    // A wall of plants 28 m away: inside the LOD0 -> LOD1 band [26, 30] m with fade width 4.
    auto wall = grid(1, 21, 28.0f, -5.0f, 0.5f);
    for (auto& i : wall) i.scale = 1.5f;
    rig.data.species[0].fade_width_m = 4.0f;
    rig.data.species[0].lod1_distance_m = 30.0f;
    rig.data.species[0].lod1 = rig.data.species[0].lod0;
    rig.data.species[0].lod1.parts[0].material.base_color_factor = {0.8f, 0.1f, 0.1f, 1.0f};
    rig.set_instances(wall);
    const auto coverage = [&](f32 eye_x, f32 lod1_distance) {
        rig.data.species[0].lod1_distance_m = lod1_distance;
        const auto cam = camera_at(Vec3(eye_x, 1.5f, 0.0f), Vec3(eye_x + 10.0f, 1.5f, 0.0f), rig.width, rig.height);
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
        for (const f32 d : reader.read(*rig.device)) mask.push_back(d > 0.0f); // reversed-Z clear = 0
        return mask;
    };
    for (const f32 eye_x : {-3.0f, -0.5f, 0.0f, 1.0f, 2.5f, 3.9f, 4.1f}) {
        const auto reference = coverage(eye_x, 1000.0f); // LOD0 only
        const auto faded = coverage(eye_x, 30.0f);
        u32 covered = 0;
        u32 holes = 0;
        u32 extra = 0;
        for (usize i = 0; i < reference.size(); ++i) {
            covered += reference[i] ? 1u : 0u;
            holes += (reference[i] && !faded[i]) ? 1u : 0u;
            extra += (!reference[i] && faded[i]) ? 1u : 0u;
        }
        INFO("eye x " << eye_x << ": covered " << covered << ", holes " << holes << ", extra " << extra);
        CHECK(covered > 500u);
        CHECK(holes == 0u);
        CHECK(extra == 0u);
    }
    reader.destroy(*rig.device);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Foliage GPU time at 1080p with 500k total and 200k visible instances", "[pbr][foliage][vulkan][perf]") {
    FoliageRig rig;
    rig.width = 1920;
    rig.height = 1080;
    if (!rig.init_foliage(false, kFlat)) return;
    rig.set_instances(grid(1000, 500, -250.0f, -125.0f, 0.5f));
    const auto cam = camera_at(Vec3(0.0f, 150.0f, 0.0f), Vec3(0.0f, 0.0f, 0.01f), rig.width, rig.height);
    rig.frame(cam);
    rig.frame(cam);
    const auto s = rig.stats();
    f64 gpu_ms = 0.0;
    for (const auto& t : rig.device->last_pass_timings()) {
        if (t.pass_name.starts_with("foliage_")) {
            gpu_ms += t.gpu_time_ms;
            UNSCOPED_INFO(t.pass_name << ": " << t.gpu_time_ms << " ms, " << t.draw_calls << " draws");
        }
    }
    WARN("foliage GPU time (Debug build) " << gpu_ms << " ms for " << s.visible_instances << " / "
                                           << s.total_instances << " instances");
    CHECK(s.total_instances == 500000u);
    CHECK(s.visible_instances >= 200000u);
    CHECK(gpu_ms > 0.0);
    CHECK(gpu_ms < 250.0); // loose: Debug build, any GPU
    CHECK(rig.device->validation_error_count() == 0u);
}
