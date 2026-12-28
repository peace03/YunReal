// Interactive water ripples acceptance: off = bit-identical and nothing dispatched; a contact makes a
// ring that travels, decays and puts the solver back to sleep; the camera-following grid never moves or
// cuts a ripple; pool walls reflect; the bed light keeps its energy.
#include <catch2/catch_test_macros.hpp>

#include "test_pbr_water_rig.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

using namespace yr;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;

render::PbrWaterData ripple_water() {
    render::PbrWaterData w = water_test::calm_water();
    w.ripple_strength = 1.0f;
    w.ripple_area_m = 8.0f;
    w.ripple_resolution = 256u;
    w.ripple_decay_s = 1.0f;
    return w;
}

/// The ripple field (or bed light) read back: `at` is bilinear in world XZ, channel 0-2.
struct Field {
    std::vector<u8> data;
    render::PbrWaterRippleInfo info;
    [[nodiscard]] f32 texel(i32 x, i32 y, usize ch) const {
        const i32 n = static_cast<i32>(info.resolution);
        if (x < 0 || y < 0 || x >= n || y >= n) return 0.0f;
        return pbr_test::read_rgba16f(data, info.resolution, static_cast<u32>(x), static_cast<u32>(y))[ch];
    }
    [[nodiscard]] f32 at(f32 wx, f32 wz, usize ch = 0) const {
        const f32 u = (wx - info.origin_xz[0]) / info.cell_m - 0.5f;
        const f32 v = (wz - info.origin_xz[1]) / info.cell_m - 0.5f;
        const i32 x = static_cast<i32>(std::floor(u));
        const i32 y = static_cast<i32>(std::floor(v));
        const f32 fx = u - std::floor(u);
        const f32 fy = v - std::floor(v);
        return glm::mix(glm::mix(texel(x, y, ch), texel(x + 1, y, ch), fx),
                        glm::mix(texel(x, y + 1, ch), texel(x + 1, y + 1, ch), fx), fy);
    }
    [[nodiscard]] f32 peak() const {
        f32 m = 0.0f;
        for (u32 y = 0; y < info.resolution; ++y) {
            for (u32 x = 0; x < info.resolution; ++x) m = std::max(m, std::abs(texel(static_cast<i32>(x), static_cast<i32>(y), 0)));
        }
        return m;
    }
};

Field read_field(water_test::Rig& rig, bool light = false) {
    Field f{.info = rig.pbr.water_ripple_info()};
    auto data = rig.device->readback_texture(light ? f.info.light : f.info.field);
    REQUIRE(data.has_value());
    f.data = std::move(*data);
    return f;
}

/// Looks straight down, so the grid is centred under the eye.
render::PbrCameraData above(const water_test::Rig& rig, f32 x, f32 z, f32 height = 6.0f) {
    return water_test::camera(Vec3(x, height, z), Vec3(x, 0.0f, z), rig.width, rig.height, rig.reversed_z);
}

/// A body falling in at (x, z) for one frame.
render::WaterRippleContact drop(f32 x, f32 z, f32 radius = 0.15f) {
    return {.from = {x, 0.05f, z}, .to = {x, 0.0f, z}, .radius = radius, .impact_mps = 3.0f};
}

void step(water_test::Rig& rig, const render::PbrCameraData& cam, std::vector<render::WaterRippleContact> contacts = {},
          f32 dt = kDt) {
    rig.pbr.set_water_ripples({.dt = dt, .contacts = std::move(contacts)});
    (void)rig.render(cam, water_test::sun_light());
}

} // namespace

TEST_CASE("Ripples off: bit-identical output and no work", "[pbr][water][ripple][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true)) return;
    rig.seabed(33, 1.0f, Vec3(-16.0f, -1.0f, -16.0f), [](f32, f32) { return 0.0f; });
    const auto cam = water_test::camera(Vec3(0.0f, 2.0f, 5.0f), Vec3(0.0f), rig.width, rig.height, true);
    render::PbrWaterData w = ripple_water();
    w.wave_height_m = 0.1f;
    w.wave_length_m = 5.0f;
    w.caustics_intensity = 1.0f;
    w.ripple_strength = 0.0f;
    rig.pbr.set_waters({w});
    const auto plain = rig.render(cam, water_test::sun_light());
    rig.pbr.set_water_ripples({.dt = kDt, .contacts = {drop(0.0f, 0.0f)}});
    const auto off = rig.render(cam, water_test::sun_light());
    CHECK(off.hdr == plain.hdr);
    CHECK_FALSE(rig.pbr.water_ripple_info().field.is_valid());

    // On but untouched: still asleep, still identical.
    w.ripple_strength = 1.0f;
    rig.pbr.set_waters({w});
    rig.pbr.set_water_ripples({.dt = kDt});
    const auto idle = rig.render(cam, water_test::sun_light());
    CHECK(idle.hdr == plain.hdr);
    CHECK(rig.pbr.water_ripple_info().total_steps == 0u);

    // Touched: the surface and the bed light change.
    rig.pbr.set_water_ripples({.dt = kDt, .contacts = {drop(0.0f, 0.0f)}});
    const auto wet = rig.render(cam, water_test::sun_light());
    CHECK(wet.hdr != plain.hdr);
    CHECK(rig.pbr.water_ripple_info().active);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("A drop makes a travelling ring that decays until the solver sleeps", "[pbr][water][ripple][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true, 32, 24)) return;
    rig.pbr.set_waters({ripple_water()});
    const auto cam = above(rig, 0.0f, 0.0f);
    step(rig, cam, {drop(0.0f, 0.0f)});
    CHECK(rig.pbr.water_ripple_info().last_steps >= 1u);
    CHECK(read_field(rig).at(0.0f, 0.0f) < -0.002f); // the body opens a hollow
    CHECK(std::abs(read_field(rig).at(1.5f, 0.0f)) < 1e-5f);

    // 1.4 m/s: after 60 frames the front is about 1.4 m out, equal in every direction.
    for (int i = 0; i < 59; ++i) step(rig, cam);
    const Field ring = read_field(rig);
    f32 front = 0.0f;
    f32 best = 0.0f;
    for (f32 r = 0.5f; r < 3.0f; r += 0.02f) {
        if (std::abs(ring.at(r, 0.0f)) > best) {
            best = std::abs(ring.at(r, 0.0f));
            front = r;
        }
    }
    INFO("front " << front << " m, " << best << " m high");
    CHECK(best > 1e-4f);
    CHECK(front > 1.0f);
    CHECK(front < 1.8f);
    const f32 east = ring.at(front, 0.0f);
    for (const Vec2 d : {Vec2(-1.0f, 0.0f), Vec2(0.0f, 1.0f), Vec2(0.70711f, 0.70711f)}) {
        CHECK(std::abs(ring.at(front * d.x, front * d.y) - east) < 0.2f * std::abs(east));
    }

    // dt 0 (paused): nothing is computed and the ring holds still.
    const u64 steps = rig.pbr.water_ripple_info().total_steps;
    step(rig, cam, {}, 0.0f);
    CHECK(rig.pbr.water_ripple_info().total_steps == steps);
    CHECK(read_field(rig).data == ring.data);

    const f32 early = ring.peak();
    for (int i = 0; i < 60; ++i) step(rig, cam);
    const f32 later = read_field(rig).peak();
    INFO("peak " << early << " -> " << later);
    CHECK(later < 0.6f * early);
    for (int i = 0; i < 330 && rig.pbr.water_ripple_info().active; ++i) step(rig, cam);
    CHECK_FALSE(rig.pbr.water_ripple_info().active); // 7 decay times after the last contact
    CHECK(read_field(rig).peak() < 1e-4f);           // nothing left to pop away
    const u64 asleep = rig.pbr.water_ripple_info().total_steps;
    step(rig, cam);
    CHECK(rig.pbr.water_ripple_info().total_steps == asleep);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("The ripple grid follows the camera without moving or cutting ripples", "[pbr][water][ripple][vulkan]") {
    water_test::Rig still;
    if (!still.init(true, 32, 24)) return;
    water_test::Rig moving;
    REQUIRE(moving.init(true, 32, 24));
    still.pbr.set_waters({ripple_water()});
    moving.pbr.set_waters({ripple_water()});
    // The camera wanders over a metre at uneven, sub-cell and multi-cell speeds.
    const auto path = [](int i) {
        const f32 t = static_cast<f32>(i) * kDt;
        return Vec2(1.3f * std::sin(2.1f * t), 0.9f * std::sin(3.7f * t + 0.4f) - 0.35f);
    };
    f32 worst = 0.0f;
    f32 size = 0.0f;
    std::array<f32, 2> first_origin{};
    for (int i = 0; i < 45; ++i) {
        std::vector<render::WaterRippleContact> c;
        if (i < 20) { // a body swimming along x
            const f32 x = -0.3f + 0.03f * static_cast<f32>(i);
            c.push_back({.from = {x, 0.0f, 0.0f}, .to = {x + 0.03f, 0.0f, 0.0f}, .radius = 0.12f});
        }
        step(still, above(still, 0.0f, 0.0f), c);
        const Vec2 p = path(i);
        step(moving, above(moving, p.x, p.y), c);
        if (i == 0) first_origin = moving.pbr.water_ripple_info().origin_xz;
        if (i % 11 != 0 && i != 44) continue;
        const Field a = read_field(still);
        const Field b = read_field(moving);
        // Middle of both grids, clear of the border damping.
        for (f32 z = -1.2f; z <= 1.2f; z += 0.05f) {
            for (f32 x = -1.2f; x <= 1.2f; x += 0.05f) {
                worst = std::max(worst, std::abs(a.at(x, z) - b.at(x, z)));
                size = std::max(size, std::abs(a.at(x, z)));
            }
        }
        // No step at the grid border: the outermost texels are flat.
        for (i32 k = 0; k < static_cast<i32>(b.info.resolution); ++k) {
            CHECK(b.texel(k, 0, 0) == 0.0f);
            CHECK(b.texel(0, k, 0) == 0.0f);
        }
    }
    INFO("worst difference " << worst << " m of " << size << " m");
    CHECK(first_origin != moving.pbr.water_ripple_info().origin_xz);
    CHECK(size > 0.005f);
    CHECK(worst < 0.01f * size);
    CHECK(moving.device->validation_error_count() == 0u);
}

TEST_CASE("Hard pool walls reflect ripples, a soft rim absorbs them", "[pbr][water][ripple][vulkan]") {
    const auto inner_peak = [](f32 softness) {
        water_test::Rig rig;
        if (!rig.init(true, 32, 24)) return -1.0f;
        render::PbrWaterData w = ripple_water();
        w.bounds_xz = {-1.0f, -3.0f, 1.0f, 3.0f};
        w.edge_softness_m = softness;
        rig.pbr.set_waters({w});
        const auto cam = above(rig, 0.0f, 0.0f);
        step(rig, cam, {drop(0.0f, 0.0f)});
        for (int i = 0; i < 75; ++i) step(rig, cam); // out to the walls (1 m) and back
        const Field f = read_field(rig);
        CHECK(f.at(1.3f, 0.0f) == 0.0f); // dry outside
        CHECK(rig.device->validation_error_count() == 0u);
        f32 m = 0.0f;
        for (f32 x = -0.8f; x <= 0.8f; x += 0.03f) m = std::max(m, std::abs(f.at(x, 0.0f)));
        return m;
    };
    const f32 hard = inner_peak(0.0f);
    if (hard < 0.0f) return;
    const f32 soft = inner_peak(0.5f);
    INFO("inside after the bounce: hard " << hard << " m, soft " << soft << " m");
    CHECK(hard > 2.0f * soft);
}

TEST_CASE("Ripples focus sunlight on the bed and keep its energy", "[pbr][water][ripple][vulkan]") {
    water_test::Rig rig;
    if (!rig.init(true)) return;
    rig.seabed(33, 1.0f, Vec3(-16.0f, -1.0f, -16.0f), [](f32, f32) { return 0.0f; });
    render::PbrWaterData w = ripple_water(); // no Voronoi caustics: ripples bring their own light
    w.ripple_caustics = 0.0f;
    const auto cam = above(rig, 0.0f, 0.0f, 4.0f);
    const auto lit = [&](f32 caustics) {
        w.ripple_caustics = caustics;
        rig.pbr.set_waters({w});
        rig.pbr.set_water_ripples({.dt = kDt, .contacts = {drop(0.0f, 0.0f)}});
        (void)rig.render(cam, water_test::sun_light());
        water_test::Frame f;
        for (int i = 0; i < 20; ++i) {
            rig.pbr.set_water_ripples({.dt = kDt});
            f = rig.render(cam, water_test::sun_light());
        }
        return f;
    };
    const auto dark = lit(0.0f);
    rig.pbr.set_waters({water_test::calm_water()}); // back to still water in between
    rig.pbr.set_water_ripples({.dt = kDt});
    (void)rig.render(cam, water_test::sun_light());
    const auto bright = lit(1.0f);
    CHECK(bright.hdr != dark.hdr);

    const Field light = read_field(rig, true);
    f64 sum = 0.0;
    f32 lo = 1.0f;
    f32 hi = 1.0f;
    const i32 n = static_cast<i32>(light.info.resolution);
    for (i32 y = 0; y < n; ++y) {
        for (i32 x = 0; x < n; ++x) {
            const f32 v = light.texel(x, y, 0);
            sum += v;
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
    }
    INFO("bed light " << lo << " .. " << hi << ", mean " << sum / (static_cast<f64>(n) * n));
    CHECK(hi > 1.1f);
    CHECK(lo < 0.95f);
    CHECK(lo >= 0.0f);
    CHECK(std::abs(sum / (static_cast<f64>(n) * n) - 1.0) < 2e-3);
    CHECK(rig.device->validation_error_count() == 0u);
}
