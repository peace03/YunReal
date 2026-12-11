// ECR-G06 acceptance: underwater sun caustics in deferred lighting. A 1 m deep floor shimmers
// frame to frame, red fades first with depth, and floors past caustics_max_depth_m, above the sea,
// inside a shadow or without water are lit bit-identically to the caustics-free pipeline.
#include "test_pbr_water_rig.hpp"

#include <catch2/generators/catch_generators.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

using namespace yr;

namespace {

constexpr u32 kW = 128;
constexpr u32 kH = 96;

/// Mesh-only scene with CSM shadows: a grey floor whose top is at y = -1 and a cube floating above
/// the sea that shadows part of it. Renders G-Buffer -> CSM -> deferred lighting (no water surface
/// on top, so hdr_lit is exactly what the floor receives).
struct CausticsScene {
    std::unique_ptr<rhi::IRhiDevice> device;
    render::PbrPipeline pbr;
    pbr_test::GbufferTargetBundle bundle{};
    pbr_test::UploadedMesh cube{};
    std::vector<render::PbrDrawItem> draws;
    bool reversed_z = false;

    bool init(bool rz) {
        reversed_z = rz;
        device = water_test::make_sync_device();
        if (!device) {
            WARN("Skipping caustics GPU test: no Vulkan device");
            return false;
        }
        REQUIRE(pbr.initialize(*device, {.shadow_map_resolution = 1024, .ibl_env_size = 32, .enable_gtao = false,
                                         .enable_csm = true, .reversed_z = rz})
                    .has_value());
        bundle = pbr_test::GbufferTargetBundle::create(*device, kW, kH);
        cube = pbr_test::upload_mesh(*device, asset::create_procedural_cube(1.0f));
        const auto item = [&](const Mat4& m) {
            return render::PbrDrawItem{.model_matrix = pbr_test::to_array(m),
                                       .prev_model_matrix = pbr_test::to_array(m),
                                       .vertex_buffer = cube.vb,
                                       .index_buffer = cube.ib,
                                       .index_count = cube.index_count,
                                       .material = {.base_color_factor = {0.7f, 0.7f, 0.7f, 1.0f},
                                                    .metallic_factor = 0.0f,
                                                    .roughness_factor = 0.9f}};
        };
        draws.push_back(item(glm::translate(Mat4(1.0f), Vec3(0.0f, -1.1f, 0.0f)) *
                             glm::scale(Mat4(1.0f), Vec3(60.0f, 0.2f, 60.0f))));
        draws.push_back(item(glm::translate(Mat4(1.0f), Vec3(-2.0f, 3.0f, -1.0f)) * glm::scale(Mat4(1.0f), Vec3(2.0f))));
        return true;
    }

    [[nodiscard]] render::PbrCameraData camera() const {
        return water_test::camera(Vec3(0.0f, 14.0f, 6.0f), Vec3(0.0f, -1.0f, 0.0f), kW, kH, reversed_z);
    }

    [[nodiscard]] static render::PbrLightData sun(bool shadows) {
        render::PbrLightData l = water_test::sun_light(60000.0f);
        l.sun.cast_shadows = shadows;
        l.sun_direction = {0.3f, -0.9f, 0.25f};
        return l;
    }

    std::vector<u8> render(const std::optional<render::PbrWaterData>& water, bool shadows = true) {
        pbr.set_water(water);
        return render_set(shadows);
    }

    std::vector<u8> render_bodies(std::vector<render::PbrWaterData> bodies) {
        pbr.set_waters(std::move(bodies));
        return render_set(true);
    }

    std::vector<u8> render_set(bool shadows) {
        const auto cam = camera();
        const auto lights = sun(shadows);
        auto cmd_ret = device->create_command_list();
        REQUIRE(cmd_ret.has_value());
        auto& cmd = **cmd_ret;
        cmd.begin();
        render::CsmCascadeData csm{};
        render::IblResources ibl{};
        REQUIRE(pbr.render_shadow_cascades(*device, cmd, cam, lights, draws, csm).has_value());
        REQUIRE(pbr.render_gbuffer(*device, cmd, cam, draws, bundle.targets).has_value());
        REQUIRE(pbr.render_deferred_lighting(*device, cmd, cam, lights, bundle.targets, ibl, csm, bundle.hdr_lit)
                    .has_value());
        cmd.end();
        REQUIRE(device->submit(cmd).has_value());
        device->wait_idle();
        auto hdr = device->readback_texture(bundle.hdr_lit);
        REQUIRE(hdr.has_value());
        return std::move(*hdr);
    }

    /// Floor pixel: on the y = -1 plane inside the slab, with the floating cube not in front of it.
    [[nodiscard]] bool floor_pixel(u32 x, u32 y) const {
        const auto cam = camera();
        const Vec3 p = water_test::pixel_on_plane(cam, x, y, -1.0f);
        const Vec3 eye(cam.position[0], cam.position[1], cam.position[2]);
        const Vec3 dir = p - eye;
        // Slab test against the cube's AABB (padded half a meter for edge pixels).
        const Vec3 lo(-3.5f, 1.5f, -2.5f), hi(-0.5f, 4.5f, 0.5f);
        f32 t0 = 0.0f, t1 = 1.0f;
        for (int a = 0; a < 3; ++a) {
            const f32 ta = (lo[a] - eye[a]) / dir[a], tb = (hi[a] - eye[a]) / dir[a];
            t0 = std::max(t0, std::min(ta, tb));
            t1 = std::min(t1, std::max(ta, tb));
        }
        return std::abs(p.x) < 25.0f && std::abs(p.z) < 25.0f && t0 > t1;
    }

    ~CausticsScene() {
        if (!device) return;
        device->wait_idle();
        pbr.destroy(*device);
        cube.destroy(*device);
        bundle.destroy(*device);
    }
};

/// Wavy, foam-free water with caustics; wetness off so only deferred lighting changes.
render::PbrWaterData caustic_water(f32 sea_level = 0.0f) {
    render::PbrWaterData w = water_test::calm_water();
    w.sea_level_y = sea_level;
    w.wave_height_m = 0.6f;
    w.wave_length_m = 8.0f;
    w.time_seconds = 4.0f;
    w.caustics_intensity = 2.0f;
    w.caustics_scale_m = 3.0f;
    w.caustics_max_depth_m = 12.0f;
    return w;
}

std::array<f32, 4> px(const std::vector<u8>& hdr, u32 x, u32 y) {
    return pbr_test::read_rgba16f(hdr, kW, x, y);
}

bool same_px(const std::vector<u8>& a, const std::vector<u8>& b, u32 x, u32 y) {
    const usize off = (static_cast<usize>(y) * kW + x) * 8u;
    return std::equal(a.begin() + static_cast<std::ptrdiff_t>(off), a.begin() + static_cast<std::ptrdiff_t>(off + 8u),
                      b.begin() + static_cast<std::ptrdiff_t>(off));
}

} // namespace

TEST_CASE("Underwater caustics move, fade red first and leave dry, deep, shadowed floors untouched",
          "[pbr][water][caustics][vulkan]") {
    const bool rz = GENERATE(false, true);
    CausticsScene s;
    if (!s.init(rz)) return;

    const auto dry = s.render(std::nullopt);
    auto off_water = caustic_water();
    off_water.caustics_intensity = 0.0f;
    const auto off = s.render(off_water);
    const auto t0 = s.render(caustic_water());
    auto later = caustic_water();
    later.time_seconds = 4.6f;
    const auto t1 = s.render(later);
    const auto above = s.render(caustic_water(-2.0f)); // floor at y = -1 is 1 m above this sea
    auto shallow_cap = caustic_water();
    shallow_cap.caustics_max_depth_m = 0.8f;            // floor is 1 m deep: past the cap
    const auto capped = s.render(shallow_cap);
    const auto deep = s.render(caustic_water(2.0f));    // same floor, 3 m deep
    const auto unshadowed_off = s.render(off_water, false);

    // No water, caustics off, dry floor, floor past the max depth: all bit-identical.
    CHECK(off == dry);
    CHECK(above == dry);
    CHECK(capped == dry);

    const auto sun_color = CausticsScene::sun(true).sun.color;
    u32 floor = 0, lit = 0, moved = 0, umbra = 0, umbra_changed = 0;
    f64 d1[3] = {0.0, 0.0, 0.0}, d3[3] = {0.0, 0.0, 0.0};
    for (u32 y = 3; y + 3 < kH; ++y) {
        for (u32 x = 3; x + 3 < kW; ++x) {
            if (!s.floor_pixel(x, y)) continue;
            // Umbra: this pixel and its 5x5 neighborhood are well inside the cube's CSM shadow.
            bool in_umbra = true;
            for (int dy = -2; dy <= 2 && in_umbra; ++dy) {
                for (int dx = -2; dx <= 2 && in_umbra; ++dx) {
                    const u32 qx = x + static_cast<u32>(dx), qy = y + static_cast<u32>(dy);
                    in_umbra = pbr_test::luminance(px(off, qx, qy)) < 0.6f * pbr_test::luminance(px(unshadowed_off, qx, qy));
                }
            }
            if (in_umbra) {
                ++umbra;
                umbra_changed += same_px(t0, off, x, y) ? 0u : 1u;
                continue;
            }
            if (pbr_test::luminance(px(off, x, y)) < 0.9f * pbr_test::luminance(px(unshadowed_off, x, y))) {
                continue; // penumbra
            }
            ++floor;
            const auto a = px(t0, x, y), b = px(t1, x, y), o = px(off, x, y), d = px(deep, x, y);
            lit += pbr_test::luminance(a) > pbr_test::luminance(o) * 1.001f ? 1u : 0u;
            moved += std::abs(pbr_test::luminance(a) - pbr_test::luminance(b)) > 1e-3f * pbr_test::luminance(o) ? 1u : 0u;
            for (int c = 0; c < 3; ++c) { // per unit of sun color: only the water tints
                d1[c] += static_cast<f64>(a[c] - o[c]) / sun_color[c];
                d3[c] += static_cast<f64>(d[c] - o[c]) / sun_color[c];
            }
        }
    }
    INFO("rz " << rz << " floor " << floor << " lit " << lit << " moved " << moved << " umbra " << umbra
               << " umbra changed " << umbra_changed << " d1 " << d1[0] << "/" << d1[1] << "/" << d1[2] << " d3 "
               << d3[0] << "/" << d3[1] << "/" << d3[2]);
    REQUIRE(floor > 2000u);
    REQUIRE(umbra > 30u);
    CHECK(lit * 2u > floor);        // caustic network covers a good share of the floor
    CHECK(moved * 2u > floor);      // and shimmers between frames
    CHECK(umbra_changed == 0u);     // no caustics inside a shadow
    // Grey floor: red is absorbed first, and more so at 3 m than at 1 m.
    CHECK(d1[0] > 0.0);
    CHECK(d1[0] < d1[1]);
    CHECK(d1[1] < d1[2]);
    CHECK(d3[0] / d3[2] < 0.8 * d1[0] / d1[2]);
    REQUIRE(s.device->validation_error_count() == 0u);
}

TEST_CASE("Caustics read the FFT slope Laplacian once the FFT has resolved", "[pbr][water][caustics][fft][vulkan]") {
    CausticsScene s;
    if (!s.init(true)) return;
    // The FFT runs in the water pass, after deferred lighting: draw the water once to resolve it.
    const auto water_pass = [&](const render::PbrWaterData& w) {
        s.pbr.set_water(w);
        const auto cam = s.camera();
        const auto lights = CausticsScene::sun(true);
        auto cmd_ret = s.device->create_command_list();
        REQUIRE(cmd_ret.has_value());
        auto& cmd = **cmd_ret;
        cmd.begin();
        render::CsmCascadeData csm{};
        render::IblResources ibl{};
        REQUIRE(s.pbr.render_gbuffer(*s.device, cmd, cam, s.draws, s.bundle.targets).has_value());
        REQUIRE(s.pbr.render_deferred_lighting(*s.device, cmd, cam, lights, s.bundle.targets, ibl, csm, s.bundle.hdr_lit)
                    .has_value());
        REQUIRE(s.pbr.render_transparent(*s.device, cmd, cam, lights, s.draws, ibl, s.bundle.targets.depth,
                                         s.bundle.hdr_lit)
                    .has_value());
        cmd.end();
        REQUIRE(s.device->submit(cmd).has_value());
        s.device->wait_idle();
        REQUIRE(s.pbr.last_water_patch_count() > 0u);
    };
    auto w = caustic_water();
    w.wave_mode = render::WaterWaveMode::Fft;
    auto off = w;
    off.caustics_intensity = 0.0f;
    // Flat FFT sea (zero spectrum, zero Laplacian) vs a rough one: same cell pattern, so any
    // difference is the FFT slope_div focusing.
    auto flat = w;
    flat.wave_height_m = 0.0f;
    w.wave_height_m = 1.5f;
    w.wave_length_m = 3.0f;
    water_pass(flat);
    const auto flat_frame = s.render(flat);
    water_pass(w);
    const auto rough_frame = s.render(w);
    const auto off_frame = s.render(off);
    u32 floor = 0, lit = 0, focused = 0;
    for (u32 y = 3; y + 3 < kH; ++y) {
        for (u32 x = 3; x + 3 < kW; ++x) {
            if (!s.floor_pixel(x, y)) continue;
            ++floor;
            lit += same_px(flat_frame, off_frame, x, y) ? 0u : 1u;
            focused += same_px(rough_frame, flat_frame, x, y) ? 0u : 1u;
        }
    }
    INFO("floor " << floor << " lit " << lit << " focused " << focused);
    REQUIRE(floor > 2000u);
    CHECK(lit * 2u > floor);
    CHECK(focused * 4u > floor);
    REQUIRE(s.device->validation_error_count() == 0u);
}

TEST_CASE("Caustics are per water body: a disc lake lights only the floor inside its rim",
          "[pbr][water][caustics][bodies][vulkan]") {
    CausticsScene s;
    if (!s.init(true)) return;
    auto ocean = caustic_water();
    ocean.caustics_intensity = 0.0f; // the primary body has caustics off
    auto lake = caustic_water();
    lake.disc_xz_radius = {6.0f, 6.0f, 7.0f};
    lake.edge_softness_m = 1.0f;
    lake.absorption_rgb = {0.1f, 0.6f, 0.9f}; // blue/green absorbed first: unlike the ocean default
    const auto off = s.render(ocean);
    const auto both = s.render_bodies({ocean, lake});
    u32 inside = 0, inside_lit = 0, outside = 0, outside_changed = 0;
    f64 tint[3] = {0.0, 0.0, 0.0};
    const auto cam = s.camera();
    for (u32 y = 3; y + 3 < kH; ++y) {
        for (u32 x = 3; x + 3 < kW; ++x) {
            if (!s.floor_pixel(x, y)) continue;
            const Vec3 p = water_test::pixel_on_plane(cam, x, y, -1.0f);
            const f32 r = std::hypot(p.x - 6.0f, p.z - 6.0f);
            if (r > 8.0f) {
                ++outside;
                outside_changed += same_px(both, off, x, y) ? 0u : 1u;
            } else if (r < 5.0f) {
                const auto a = px(both, x, y), o = px(off, x, y);
                if (pbr_test::luminance(o) < 1e-3f) continue;
                ++inside;
                inside_lit += pbr_test::luminance(a) > pbr_test::luminance(o) * 1.001f ? 1u : 0u;
                for (int c = 0; c < 3; ++c) tint[c] += static_cast<f64>(a[c] - o[c]);
            }
        }
    }
    INFO("inside " << inside << " lit " << inside_lit << " outside " << outside << " changed " << outside_changed
                   << " tint " << tint[0] << "/" << tint[1] << "/" << tint[2]);
    REQUIRE(inside > 100u);
    REQUIRE(outside > 500u);
    CHECK(inside_lit * 3u > inside);
    CHECK(outside_changed == 0u);
    CHECK(tint[0] > tint[2]); // the lake's own absorption (red survives), not the ocean's
    REQUIRE(s.device->validation_error_count() == 0u);
}
