// 2.5-B3 acceptance (waterfall): the path resampling carries the gravity speed and the travel-time
// flow coordinate (streaks stretch as the water accelerates); on the GPU the sheet draws only where
// it is in front of the scene, flows over time without a pop at the flowmap phase reset, stretches
// its streaks with `stretch`, foams where it meets the ground, spreads a pool foam disc, and removing
// every waterfall restores the frame bit for bit.
#include "test_pbr_water_rig.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>

using namespace yr;

namespace {

render::PbrWaterfallData straight_fall(f32 top, f32 bottom) {
    render::PbrWaterfallData w{};
    w.path = {{0.0f, top, 0.0f}, {0.0f, bottom, 0.0f}};
    w.width_m = 2.0f;
    w.spread = 1.0f;
    w.bulge_m = 0.0f;
    w.streak_scale_m = 0.3f;
    w.time_seconds = 0.3f;
    return w;
}

/// Pixel (continuous) where world point `p` projects.
Vec2 project(const render::PbrCameraData& cam, Vec3 p) {
    const Vec4 c = glm::make_mat4(cam.view_proj.data()) * Vec4(p, 1.0f);
    return Vec2((c.x / c.w * 0.5f + 0.5f) * static_cast<f32>(cam.width), (0.5f - c.y / c.w * 0.5f) * static_cast<f32>(cam.height));
}

f32 lum(const water_test::Frame& f, u32 x, u32 y) {
    return pbr_test::luminance(f.at(x, y));
}

/// Mean |luminance difference| over the pixel rectangle [x0, x1) x [y0, y1).
f32 mean_diff(const water_test::Frame& a, const water_test::Frame& b, u32 x0, u32 x1, u32 y0, u32 y1) {
    f64 sum = 0.0;
    u32 n = 0;
    for (u32 y = y0; y < y1; ++y) {
        for (u32 x = x0; x < x1; ++x) {
            sum += std::abs(lum(a, x, y) - lum(b, x, y));
            ++n;
        }
    }
    return n > 0u ? static_cast<f32>(sum / n) : 0.0f;
}

/// Vertical roughness over the columns [x0, x1) and rows [y0, y1): mean |second difference| of the
/// luminance at `lag` pixels relative to the mean luminance. Long streaks (and smooth brightness ramps)
/// keep it low; short features raise it.
f32 vertical_roughness(const water_test::Frame& f, u32 x0, u32 x1, u32 y0, u32 y1, u32 lag) {
    f64 rough = 0.0;
    f64 level = 0.0;
    u32 n = 0;
    for (u32 x = x0; x < x1; ++x) {
        for (u32 y = y0 + lag; y + lag < y1; ++y) {
            rough += std::abs(lum(f, x, y + lag) - 2.0f * lum(f, x, y) + lum(f, x, y - lag));
            level += lum(f, x, y);
            ++n;
        }
    }
    return n > 0u && level > 0.0 ? static_cast<f32>(rough / level) : 0.0f;
}

} // namespace

TEST_CASE("Waterfall rows carry the gravity speed and the travel-time flow coordinate", "[pbr][waterfall]") {
    auto w = straight_fall(6.0f, 0.0f);
    w.lip_speed_mps = 1.5f;
    w.width_m = 2.0f;
    w.spread = 2.0f;
    const auto rows = render::waterfall::build_rows(w, 49);
    REQUIRE(rows.size() == 49u);
    CHECK(rows.front().drop_m == Catch::Approx(0.0f).margin(1e-4));
    CHECK(rows.back().drop_m == Catch::Approx(6.0f).margin(1e-3));
    CHECK(rows.front().speed_mps == Catch::Approx(1.5f).margin(1e-4));
    CHECK(rows.back().speed_mps == Catch::Approx(std::sqrt(1.5f * 1.5f + 2.0f * 9.81f * 6.0f)).epsilon(1e-3));
    CHECK(rows.front().half_width_m == Catch::Approx(1.0f));
    CHECK(rows.back().half_width_m == Catch::Approx(2.0f));
    // Sheet frame: falls along -Y, across +X, bulges toward +Z.
    CHECK(rows[10].tangent.y == Catch::Approx(-1.0f).margin(1e-4));
    CHECK(rows[10].side.x == Catch::Approx(1.0f).margin(1e-4));
    CHECK(rows[10].normal.z == Catch::Approx(1.0f).margin(1e-4));
    // The flow coordinate advances by v0 / v per meter: the pattern stretches by v / v0 at the foot.
    for (usize i = 1; i < rows.size(); ++i) REQUIRE(rows[i].flow_y > rows[i - 1u].flow_y);
    const f32 top_rate = (rows[1].flow_y - rows[0].flow_y) / (rows[1].arc_m - rows[0].arc_m);
    const f32 foot_rate = (rows[48].flow_y - rows[47].flow_y) / (rows[48].arc_m - rows[47].arc_m);
    // Near the lip the rate is still close to 1 (trapezoid of 1 and v0 / v over the first 1/8 m).
    CHECK(top_rate > 0.8f);
    CHECK(top_rate > 3.0f * foot_rate);
    CHECK(foot_rate == Catch::Approx(1.5f / rows.back().speed_mps).epsilon(0.05));
    // stretch 0: no gravity stretch (flow coordinate = arc length).
    w.stretch = 0.0f;
    const auto flat = render::waterfall::build_rows(w, 49);
    CHECK(flat.back().flow_y == Catch::Approx(flat.back().arc_m).epsilon(1e-4));
    // A curved path keeps unit frames; degenerate or non-finite paths give no rows.
    w.path = {{0.0f, 5.0f, -1.0f}, {0.0f, 4.8f, 0.0f}, {0.0f, 2.0f, 0.6f}, {0.0f, 0.0f, 0.8f}};
    for (const auto& r : render::waterfall::build_rows(w)) {
        CHECK(glm::length(r.tangent) == Catch::Approx(1.0f).margin(1e-3));
        CHECK(std::abs(glm::dot(r.side, r.tangent)) < 1e-3f);
    }
    w.path = {{1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}};
    CHECK(render::waterfall::build_rows(w).empty());
    w.path = {{0.0f, std::nanf(""), 0.0f}, {0.0f, 0.0f, 0.0f}};
    CHECK(render::waterfall::build_rows(w).empty());
}

TEST_CASE("Waterfall sheet draws over the scene, flows without a phase pop and stretches with gravity",
          "[pbr][waterfall][vulkan]") {
    const bool rz = GENERATE(false, true);
    water_test::Rig rig;
    if (!rig.init(rz)) return;
    const auto cam = water_test::camera(Vec3(0.0f, 2.0f, 8.0f), Vec3(0.0f, 2.0f, 0.0f), rig.width, rig.height, rz);
    const auto lights = water_test::sun_light();
    const auto base = rig.render(cam, lights);
    CHECK(rig.pbr.last_waterfall_draw_count() == 0u);

    auto fall = straight_fall(4.5f, 0.0f);
    const auto at = [&](f32 t, f32 stretch = 1.0f) {
        auto w = fall;
        w.time_seconds = t;
        w.stretch = stretch;
        rig.pbr.set_waterfalls({w});
        return rig.render(cam, lights);
    };
    const auto f0 = at(0.30f);
    CHECK(rig.pbr.last_waterfall_draw_count() == 1u);
    // Sheet rectangle (inner 80% of its width, 0.5-4 m) and a column well outside it.
    const Vec2 a = project(cam, Vec3(-0.8f, 4.0f, 0.0f));
    const Vec2 b = project(cam, Vec3(0.8f, 0.5f, 0.0f));
    const u32 x0 = static_cast<u32>(a.x), x1 = static_cast<u32>(b.x), y0 = static_cast<u32>(a.y), y1 = static_cast<u32>(b.y);
    REQUIRE(x1 > x0 + 10u);
    REQUIRE(y1 > y0 + 40u);
    u32 covered = 0, total = 0, outside_changed = 0;
    for (u32 y = y0; y < y1; ++y) {
        for (u32 x = x0; x < x1; ++x) {
            covered += lum(f0, x, y) > lum(base, x, y) + 1e-3f ? 1u : 0u;
            ++total;
        }
        for (u32 x : {2u, rig.width - 3u}) outside_changed += f0.at(x, y) != base.at(x, y) ? 1u : 0u;
    }
    INFO("rz " << rz << " covered " << covered << "/" << total << " outside changed " << outside_changed);
    CHECK(covered * 10u > total * 8u);
    CHECK(outside_changed == 0u);

    // Deterministic, moving, and no pop where a flowmap phase resets (cycle 1 s: one of the two
    // phases wraps every half cycle). A single-phase reset would jump to an unrelated pattern; with
    // the cross-blend the 0.04 s step across a reset stays like a step between resets.
    CHECK(at(0.30f).hdr == f0.hdr);
    const auto step = [&](f32 t) { return mean_diff(at(t - 0.02f), at(t + 0.02f), x0, x1, y0, y1); };
    const f32 d_between = (step(1.25f) + step(1.75f) + step(2.25f)) / 3.0f;
    const f32 d_reset = (step(1.0f) + step(1.5f) + step(2.0f)) / 3.0f;
    INFO("rz " << rz << " step diff between resets " << d_between << " across a reset " << d_reset);
    CHECK(d_between > 1e-3f);
    CHECK(d_reset < 1.6f * d_between);

    // Gravity stretch: near the foot the streaks get longer, so the luminance varies less down the sheet.
    const Vec2 foot0 = project(cam, Vec3(0.0f, 1.6f, 0.0f));
    const Vec2 foot1 = project(cam, Vec3(0.0f, 0.3f, 0.0f));
    const u32 fy0 = static_cast<u32>(foot0.y), fy1 = static_cast<u32>(foot1.y);
    const f32 r_stretch = vertical_roughness(at(0.30f, 1.0f), x0, x1, fy0, fy1, 3u);
    const f32 r_flat = vertical_roughness(at(0.30f, 0.0f), x0, x1, fy0, fy1, 3u);
    INFO("rz " << rz << " foot roughness at 3 px: stretch 1 " << r_stretch << " stretch 0 " << r_flat);
    CHECK(r_stretch < 0.6f * r_flat);

    // No waterfall left: no pass, bit-identical to the frame without one.
    rig.pbr.set_waterfalls({});
    const auto none = rig.render(cam, lights);
    CHECK(rig.pbr.last_waterfall_draw_count() == 0u);
    CHECK(none.hdr == base.hdr);
    REQUIRE(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Waterfall foams where it meets the ground, hides behind it and spreads a pool foam disc",
          "[pbr][waterfall][vulkan]") {
    const bool rz = GENERATE(false, true);
    water_test::Rig rig;
    if (!rig.init(rz)) return;
    rig.seabed(129, 0.25f, Vec3(-16.0f, 0.0f, -16.0f), [](f32, f32) { return 0.0f; });
    const auto cam = water_test::camera(Vec3(0.0f, 2.0f, 8.0f), Vec3(0.0f, 1.0f, 0.0f), rig.width, rig.height, rz);
    const auto lights = water_test::sun_light();
    const auto base = rig.render(cam, lights);
    const auto with = [&](f32 foam_depth, f32 pool, f32 bottom) {
        auto w = straight_fall(4.0f, bottom);
        w.foam = 0.2f; // glassy sheet: the contact foam is what turns it white
        w.foam_depth_m = foam_depth;
        w.pool_foam_radius_m = pool;
        rig.pbr.set_waterfalls({w});
        return rig.render(cam, lights);
    };
    const auto plain = with(0.0f, 0.0f, -1.0f);
    const auto contact = with(1.2f, 0.0f, -1.0f);
    const auto plain_foot = with(0.0f, 0.0f, 0.0f);
    const auto pool = with(0.0f, 1.5f, 0.0f);
    CHECK(rig.pbr.last_waterfall_draw_count() == 2u); // sheet + pool disc

    const auto band_mean = [&](const water_test::Frame& f, f32 wy) {
        const Vec2 p = project(cam, Vec3(0.0f, wy, 0.0f));
        const Vec2 l = project(cam, Vec3(-0.7f, wy, 0.0f));
        const Vec2 r = project(cam, Vec3(0.7f, wy, 0.0f));
        const u32 y = static_cast<u32>(p.y);
        f64 s = 0.0;
        u32 n = 0;
        for (u32 x = static_cast<u32>(l.x); x < static_cast<u32>(r.x); ++x, ++n) s += lum(f, x, y);
        return n > 0u ? static_cast<f32>(s / n) : 0.0f;
    };
    const f32 low_plain = band_mean(plain, 0.08f);
    const f32 low_contact = band_mean(contact, 0.08f);
    const f32 high_plain = band_mean(plain, 2.6f);
    const f32 high_contact = band_mean(contact, 2.6f);
    INFO("rz " << rz << " foot band plain " << low_plain << " contact " << low_contact << " | high band plain "
               << high_plain << " contact " << high_contact);
    CHECK(low_contact > low_plain * 1.15f);
    CHECK(high_contact == Catch::Approx(high_plain).epsilon(1e-4)); // no ground behind: no contact foam

    // The part of the sheet below the ground (y < 0) is hidden: those pixels keep the ground.
    u32 hidden_changed = 0, hidden = 0;
    for (const f32 wy : {-0.3f, -0.6f, -0.9f}) {
        const Vec2 p = project(cam, Vec3(0.0f, wy, 0.0f));
        if (p.y < 0.0f || p.y >= static_cast<f32>(rig.height)) continue;
        for (i32 dx = -3; dx <= 3; ++dx) {
            const u32 x = static_cast<u32>(static_cast<i32>(p.x) + dx);
            const u32 y = static_cast<u32>(p.y);
            // Only pixels whose ground lies in front of the sheet (ground hit closer than z = 0).
            const Vec3 g = water_test::pixel_on_plane(cam, x, y, 0.0f);
            if (g.z <= 0.15f) continue;
            ++hidden;
            hidden_changed += plain.at(x, y) != base.at(x, y) ? 1u : 0u;
        }
    }
    INFO("rz " << rz << " hidden pixels " << hidden << " changed " << hidden_changed);
    CHECK(hidden > 0u);
    CHECK(hidden_changed == 0u);

    // Pool disc: the ground in front of the foot gets foam (bright) within the radius only.
    const auto ground_lum = [&](const water_test::Frame& f, f32 z) {
        const Vec2 p = project(cam, Vec3(0.0f, 0.0f, z));
        return lum(f, static_cast<u32>(p.x), static_cast<u32>(p.y));
    };
    INFO("rz " << rz << " ground at z 0.6 plain " << ground_lum(plain_foot, 0.6f) << " pool " << ground_lum(pool, 0.6f)
               << " | z 3 plain " << ground_lum(plain_foot, 3.0f) << " pool " << ground_lum(pool, 3.0f));
    CHECK(ground_lum(pool, 0.6f) > ground_lum(plain_foot, 0.6f) * 1.05f);
    CHECK(ground_lum(pool, 3.0f) == Catch::Approx(ground_lum(plain_foot, 3.0f)).epsilon(1e-5));
    REQUIRE(rig.device->validation_error_count() == 0u);
}
