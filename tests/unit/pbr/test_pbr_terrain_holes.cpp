// Terrain hole acceptance tests: hole rectangles are cut out of the G-Buffer (the rest stays
// bit-identical to a hole-free render) and out of the CSM casters.
#include "terrain_test_helpers.hpp"

#include <glm/gtc/type_ptr.hpp>

#include <cmath>

using namespace yr;
using namespace yr::pbr_test;
using namespace yr::terrain_test;

namespace {

/// World XZ where the center of pixel (px, py) hits the y = 0 plane.
Vec2 ground_at(const render::PbrCameraData& cam, u32 px, u32 py) {
    const Mat4 inv = glm::make_mat4(cam.inv_view_proj.data());
    const Vec2 ndc(((static_cast<f32>(px) + 0.5f) / static_cast<f32>(cam.width)) * 2.0f - 1.0f,
                   1.0f - ((static_cast<f32>(py) + 0.5f) / static_cast<f32>(cam.height)) * 2.0f);
    const glm::vec4 a = inv * glm::vec4(ndc, 1.0f, 1.0f);
    const glm::vec4 b = inv * glm::vec4(ndc, 0.01f, 1.0f);
    const Vec3 pa = Vec3(a) / a.w;
    const Vec3 pb = Vec3(b) / b.w;
    const f32 t = pa.y / (pa.y - pb.y);
    return Vec2(pa.x + (pb.x - pa.x) * t, pa.z + (pb.z - pa.z) * t);
}

bool inside(Vec2 p, const std::array<f32, 4>& r, f32 margin) {
    return p.x >= r[0] + margin && p.x < r[2] - margin && p.y >= r[1] + margin && p.y < r[3] - margin;
}

std::vector<u8> render_albedo(TerrainRig& rig, const render::PbrCameraData& cam) {
    rig.gbuffer(cam);
    auto albedo = rig.device->readback_texture(rig.bundle.targets.albedo);
    REQUIRE(albedo.has_value());
    return std::move(*albedo);
}

} // namespace

TEST_CASE("Terrain holes cut the G-Buffer and leave every other pixel bit-identical", "[pbr][terrain][holes][vulkan]") {
    TerrainRig rig;
    const auto bumps = [](f32 x, f32 z) { return 2.0f * std::sin(x * 0.11f) * std::cos(z * 0.07f); };
    if (!rig.init(false, 129, 1.0f, Vec3(0.0f), bumps)) return;
    auto t = terrain_data(rig.heights, 129, 129, 1.0f, Vec3(0.0f));
    rig.pbr.set_terrain(t);
    const auto cam = camera_at(Vec3(64.0f, 80.0f, 64.0f), Vec3(64.0f, 0.0f, 64.0f), rig.width, rig.height);
    const auto plain = render_albedo(rig, cam);

    // A hole outside the terrain binds the hole pipelines but discards nothing: identical image.
    t.holes[0] = {500.0f, 500.0f, 510.0f, 510.0f};
    t.hole_count = 1;
    rig.pbr.set_terrain(t);
    CHECK((render_albedo(rig, cam) == plain)); // parenthesized: no multi-KB expansion

    const std::array<f32, 4> hole{40.0f, 50.0f, 80.0f, 70.0f};
    t.holes[1] = hole;
    t.hole_count = 2;
    rig.pbr.set_terrain(t);
    const auto cut = render_albedo(rig, cam);
    // Heights reach +-2 m: a 4 m margin keeps parallax off the y = 0 classification.
    u32 in = 0, in_empty = 0, out = 0, out_same = 0;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            const Vec2 p = ground_at(cam, x, y);
            const usize i = (static_cast<usize>(y) * rig.width + x) * 4u;
            if (inside(p, hole, 4.0f)) {
                ++in;
                in_empty += cut[i + 3u] == 0u ? 1u : 0u;
            } else if (!inside(p, hole, -4.0f)) {
                ++out;
                out_same += std::equal(cut.begin() + i, cut.begin() + i + 4u, plain.begin() + i) ? 1u : 0u;
            }
        }
    }
    INFO("in " << in_empty << "/" << in << " out " << out_same << "/" << out);
    REQUIRE(in > 1000u);
    REQUIRE(out > 10000u);
    CHECK(in_empty == in);
    CHECK(out_same == out);

    // hole_count 0 ignores stale rectangles.
    t.hole_count = 0;
    rig.pbr.set_terrain(t);
    CHECK((render_albedo(rig, cam) == plain)); // parenthesized: no multi-KB expansion
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain holes are cut out of the CSM shadow casters", "[pbr][terrain][holes][vulkan][csm]") {
    TerrainRig rig;
    // Flat ground with a 25 m ridge at world x in [0, 6] (local 256-262), as in the CSM test.
    const auto ridge = [](f32 x, f32) { return (x >= 256.0f && x <= 262.0f) ? 25.0f : 0.0f; };
    if (!rig.init(true, 513, 1.0f, Vec3(-256.0f, 0.0f, -256.0f), ridge)) return;
    auto t = terrain_data(rig.heights, 513, 513, 1.0f, Vec3(-256.0f, 0.0f, -256.0f));
    // The ridge is cut for world z >= 0 (local z >= 256): no shadow there.
    t.holes[0] = {250.0f, 256.0f, 270.0f, 600.0f};
    t.hole_count = 1;
    rig.pbr.set_terrain(t);
    const Vec3 eye(-10.0f, 120.0f, 0.0f);
    const auto cam = camera_at(eye, Vec3(-10.0f, 0.0f, 0.0f), rig.width, rig.height);
    render::PbrLightData lights{};
    lights.sun.color = {1.0f, 1.0f, 1.0f};
    lights.sun.intensity_lux = 100000.0f;
    lights.sun.cast_shadows = true;
    lights.sun_direction = {-0.82f, -0.57f, 0.0f}; // from +x: the shadow falls toward -x

    auto cmd = rig.device->create_command_list();
    REQUIRE(cmd.has_value());
    render::CsmCascadeData csm{};
    (*cmd)->begin();
    REQUIRE(rig.pbr.render_shadow_cascades(*rig.device, **cmd, cam, lights, {}, csm).has_value());
    REQUIRE(rig.pbr.render_gbuffer(*rig.device, **cmd, cam, {}, rig.bundle.targets).has_value());
    REQUIRE(rig.pbr.render_deferred_lighting(*rig.device, **cmd, cam, lights, rig.bundle.targets, {}, csm,
                                             rig.bundle.hdr_lit)
                .has_value());
    (*cmd)->end();
    REQUIRE(rig.device->submit(**cmd).has_value());
    const auto hdr = rig.device->readback_texture(rig.bundle.hdr_lit);
    REQUIRE(hdr.has_value());

    // Top-down, screen right = +x, screen down = +z (0.77 m per row).
    const f32 half_w = 120.0f * std::tan(glm::radians(30.0f)) * static_cast<f32>(rig.width) / static_cast<f32>(rig.height);
    const auto lum_at = [&](f32 world_x, u32 row) {
        const auto px = static_cast<u32>((world_x - eye.x + half_w) / (2.0f * half_w) * static_cast<f32>(rig.width));
        return luminance(read_rgba16f(*hdr, rig.width, px, row));
    };
    const u32 north = rig.height / 2u - 30u; // world z ~ -23: ridge kept
    const u32 south = rig.height / 2u + 30u; // world z ~ +23: ridge cut
    const f32 lit = lum_at(-80.0f, north);
    const f32 shadow_kept = lum_at(-15.0f, north);
    const f32 shadow_cut = lum_at(-15.0f, south);
    INFO("lit " << lit << " kept " << shadow_kept << " cut " << shadow_cut);
    CHECK(lit > 0.0f);
    CHECK(shadow_kept < 0.3f * lit);
    CHECK(shadow_cut > 0.85f * lit);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain holes are cut by the legacy G-Buffer pipeline (no emissive MRT)", "[pbr][terrain][holes][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, 129, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    rig.bundle.targets.emissive = {}; // the rig still owns and destroys rig.emissive
    auto t = terrain_data(rig.heights, 129, 129, 1.0f, Vec3(0.0f));
    rig.pbr.set_terrain(t);
    const auto cam = camera_at(Vec3(64.0f, 80.0f, 64.0f), Vec3(64.0f, 0.0f, 64.0f), rig.width, rig.height);
    const auto plain = render_albedo(rig, cam);

    const std::array<f32, 4> hole{40.0f, 50.0f, 80.0f, 70.0f};
    t.holes[0] = hole;
    t.hole_count = 1;
    rig.pbr.set_terrain(t);
    const auto cut = render_albedo(rig, cam);
    u32 in = 0, in_empty = 0, out = 0, out_same = 0;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            const Vec2 p = ground_at(cam, x, y);
            const usize i = (static_cast<usize>(y) * rig.width + x) * 4u;
            if (inside(p, hole, 1.0f)) {
                ++in;
                in_empty += cut[i + 3u] == 0u ? 1u : 0u;
            } else if (!inside(p, hole, -1.0f)) {
                ++out;
                out_same += std::equal(cut.begin() + i, cut.begin() + i + 4u, plain.begin() + i) ? 1u : 0u;
            }
        }
    }
    INFO("in " << in_empty << "/" << in << " out " << out_same << "/" << out);
    REQUIRE(in > 1000u);
    REQUIRE(out > 10000u);
    CHECK(in_empty == in);
    CHECK(out_same == out);
    rig.bundle.targets.emissive = rig.emissive;
    CHECK(rig.device->validation_error_count() == 0u);
}
