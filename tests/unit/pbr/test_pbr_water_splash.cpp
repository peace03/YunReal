// Interactive water splashes and the meniscus: off = bit-identical and nothing simulated or drawn; a
// body falling in throws a film and droplets that fall back; the contact line only touches the water
// next to a solid.
#include <catch2/catch_test_macros.hpp>

#include "test_pbr_water_rig.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace yr;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;

render::PbrWaterData splash_water() {
    render::PbrWaterData w = water_test::calm_water();
    w.splash_strength = 1.0f;
    return w;
}

render::WaterRippleContact plunge(f32 x, f32 z) {
    return {.from = {x, 0.08f, z}, .to = {x, 0.0f, z}, .radius = 0.18f, .impact_mps = 5.0f, .body = 7u};
}

water_test::Frame step(water_test::Rig& rig, const render::PbrCameraData& cam, std::vector<render::WaterRippleContact> contacts = {},
                       f32 dt = kDt) {
    rig.pbr.set_water_ripples({.dt = dt, .contacts = std::move(contacts)});
    return rig.render(cam, water_test::sun_light());
}

/// Pixels whose colour differs, and the lowest and highest row they are on.
struct Changed {
    u32 count = 0;
    u32 top = 1000000u;
    u32 bottom = 0;
};
Changed compare(const water_test::Rig& rig, const water_test::Frame& a, const water_test::Frame& b) {
    Changed c;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            if (a.at(x, y) == b.at(x, y)) continue;
            ++c.count;
            c.top = std::min(c.top, y);
            c.bottom = std::max(c.bottom, y);
        }
    }
    return c;
}

} // namespace

TEST_CASE("Splashes and meniscus off: bit-identical output and nothing in the air", "[pbr][water][splash][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true)) return;
    rig.seabed(33, 1.0f, Vec3(-16.0f, -1.0f, -16.0f), [](f32, f32) { return 0.0f; });
    const auto cam = water_test::camera(Vec3(0.0f, 1.2f, 3.0f), Vec3(0.0f), rig.width, rig.height, true);
    render::PbrWaterData w = splash_water();
    w.splash_strength = 0.0f;
    rig.pbr.set_waters({w});
    const auto plain = rig.render(cam, water_test::sun_light());
    CHECK(step(rig, cam, {plunge(0.0f, 0.0f)}).hdr == plain.hdr);
    CHECK(rig.pbr.water_splash_info().droplets == 0u);

    // On but untouched, and a body that is not in this pool: still identical.
    w = splash_water();
    w.bounds_xz = {-30.0f, -30.0f, 30.0f, 30.0f};
    rig.pbr.set_waters({w});
    const auto idle = step(rig, cam);
    CHECK(step(rig, cam, {plunge(40.0f, 0.0f)}).hdr == idle.hdr);
    CHECK(rig.pbr.water_splash_info().films == 0u);

    // Not a number in, nothing out.
    CHECK(step(rig, cam, {plunge(std::nanf(""), 0.0f)}).hdr == idle.hdr);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("A plunge throws a film and droplets that fall back", "[pbr][water][splash][vulkan]") {
    for (const bool reversed_z : {true, false}) {
        water_test::Rig rig;
        if (!rig.init(reversed_z)) return;
        rig.seabed(33, 1.0f, Vec3(-16.0f, -1.0f, -16.0f), [](f32, f32) { return 0.0f; });
        rig.pbr.set_waters({splash_water()});
        const auto cam = water_test::camera(Vec3(0.0f, 0.8f, 3.0f), Vec3(0.0f, 0.15f, 0.0f), rig.width, rig.height, reversed_z);
        const auto still = step(rig, cam);
        (void)step(rig, cam, {plunge(0.0f, 0.0f)});
        CHECK(rig.pbr.water_splash_info().films == 1u);
        water_test::Frame up;
        for (int i = 0; i < 7; ++i) up = step(rig, cam);
        const auto info = rig.pbr.water_splash_info();
        INFO("films " << info.films << " droplets " << info.droplets);
        CHECK(info.droplets > 60u);
        const Changed c = compare(rig, still, up);
        INFO("changed " << c.count << " rows " << c.top << ".." << c.bottom);
        CHECK(c.count > 200u);
        CHECK(c.count < rig.width * rig.height / 2u);

        // Paused: the same picture again.
        CHECK(step(rig, cam, {}, 0.0f).hdr == up.hdr);

        // It all comes down within two seconds and leaves the still picture.
        for (int i = 0; i < 110; ++i) (void)step(rig, cam);
        CHECK(rig.pbr.water_splash_info().films == 0u);
        CHECK(rig.pbr.water_splash_info().droplets == 0u);
        CHECK(step(rig, cam).hdr == still.hdr);
        CHECK(rig.device->validation_error_count() == 0u);
    }
}

TEST_CASE("Splash size follows the hit and stays inside its limits", "[pbr][water][splash][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true, 32, 24)) return;
    const auto cam = water_test::camera(Vec3(0.0f, 1.0f, 4.0f), Vec3(0.0f), rig.width, rig.height, true);
    const auto most = [&](f32 impact, f32 droplets) {
        render::PbrWaterData w = splash_water();
        rig.pbr.set_waters({water_test::calm_water()});
        (void)step(rig, cam); // empties the air
        w.splash_droplets = droplets;
        rig.pbr.set_waters({w});
        auto hit = plunge(0.0f, 0.0f);
        hit.impact_mps = impact;
        hit.from = hit.to; // no wake droplets
        (void)step(rig, cam, {hit});
        u32 n = 0;
        for (int i = 0; i < 25; ++i) {
            (void)step(rig, cam);
            n = std::max(n, rig.pbr.water_splash_info().droplets);
        }
        return n;
    };
    const u32 hard = most(6.0f, 1.0f);
    const u32 soft = most(0.6f, 1.0f);
    INFO("hard " << hard << " soft " << soft);
    CHECK(hard > 3u * soft);
    CHECK(soft > 0u);
    CHECK(most(6.0f, 0.0f) == 0u);
    // A flood of hits stays inside the fixed limits.
    std::vector<render::WaterRippleContact> many;
    for (u32 i = 0; i < 40u; ++i) {
        many.push_back(plunge(0.1f * static_cast<f32>(i), 0.0f));
        many.back().body = i;
    }
    rig.pbr.set_waters({splash_water()});
    for (int i = 0; i < 12; ++i) (void)step(rig, cam, many);
    CHECK(rig.pbr.water_splash_info().films <= 6u);
    CHECK(rig.pbr.water_splash_info().droplets <= 2048u);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("The meniscus touches only the water next to a solid and a wet band on it", "[pbr][water][splash][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true)) return;
    // A step in the bed: solid ground 0.3 m above the water for x < 0, 1 m deep water for x > 0.1.
    rig.seabed(161, 0.1f, Vec3(-8.0f, -1.0f, -8.0f), [](f32 x, f32) { return x < 8.05f ? 1.3f : 0.0f; });
    render::PbrWaterData w = water_test::calm_water();
    w.edge_fade_m = 0.0f;
    const auto cam = water_test::camera(Vec3(0.6f, 1.2f, 1.6f), Vec3(0.3f, 0.0f, 0.0f), rig.width, rig.height, true);
    rig.pbr.set_waters({w});
    const auto plain = rig.render(cam, water_test::sun_light());
    w.meniscus_strength = 1.0f;
    w.meniscus_width_m = 0.02f;
    rig.pbr.set_waters({w});
    const auto wet = rig.render(cam, water_test::sun_light());
    u32 near_count = 0;
    u32 far_count = 0;
    u32 wall_darker = 0;
    u32 wall_brighter = 0;
    u32 dry_top = 0;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            if (plain.at(x, y) == wet.at(x, y)) continue;
            const Vec3 p = water_test::pixel_on_plane(cam, x, y, 0.0f);
            (p.x < 0.25f ? near_count : far_count) += 1u;
            // Behind the waterline: the wall above the water, then the flat top 0.3 m up.
            if (p.x < 0.0f) (wet.at(x, y)[1] < plain.at(x, y)[1] ? wall_darker : wall_brighter) += 1u;
            if (water_test::pixel_on_plane(cam, x, y, 0.3f).x < -0.05f) dry_top += 1u;
        }
    }
    INFO("near " << near_count << " far " << far_count << " wall darker " << wall_darker << " brighter " << wall_brighter << " top " << dry_top);
    CHECK(near_count > 40u);
    CHECK(far_count == 0u);
    CHECK(wall_darker > 20u);
    CHECK(wall_darker > 4u * wall_brighter);
    CHECK(dry_top == 0u);
    CHECK(near_count < rig.width * rig.height / 10u);
    CHECK(rig.device->validation_error_count() == 0u);
}
