// ECR-G09 deferred decals (PbrPipeline::render_decals): box clipping, per-channel writes,
// camera inside the box, Reversed-Z, wall angle fade and sort order.
#include "shading_test_rig.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstdlib>

using namespace yr;
using namespace yr::pbr_test;

namespace {

const render::PbrMaterialData kGray{
    .base_color_factor = {0.5f, 0.5f, 0.5f, 1.0f},
    .metallic_factor = 0.0f,
    .roughness_factor = 0.8f,
};

render::PbrDecalData decal_box(Vec3 center, Vec3 size, std::array<f32, 4> color, i32 sort = 0) {
    render::PbrDecalData d{};
    d.model = to_array(glm::scale(glm::translate(Mat4(1.0f), center), size));
    d.color = color;
    d.roughness = 0.2f;
    d.roughness_strength = 1.0f;
    d.sort_order = sort;
    return d;
}

bool near_u8(u8 a, u8 b, int tol = 1) {
    return std::abs(static_cast<int>(a) - static_cast<int>(b)) <= tol;
}

struct Px {
    std::array<u8, 4> albedo;
    std::array<u8, 4> rm;
    std::array<f32, 4> normal;
};

Px sample(const std::vector<u8>& albedo, const std::vector<u8>& rm, const std::vector<u8>& normal,
          std::array<u32, 2> p) {
    return {read_rgba8(albedo, ShadingRig::kWidth, p[0], p[1]), read_rgba8(rm, ShadingRig::kWidth, p[0], p[1]),
            read_rgba16f(normal, ShadingRig::kWidth, p[0], p[1])};
}

/// G-Buffer readbacks of one frame (with or without decals).
struct Frame {
    std::vector<u8> albedo, rm, normal;
};

Frame capture(ShadingRig& rig, const render::PbrCameraData& cam, const std::vector<render::PbrDrawItem>& draws,
              bool decals) {
    rig.render_gbuffer(cam, draws, decals);
    return {rig.read(rig.bundle.targets.albedo), rig.read(rig.bundle.targets.roughness_metallic),
            rig.read(rig.bundle.targets.normal)};
}

void check_box_clip_and_channels(bool reversed) {
    ShadingRig rig(reversed);
    const auto cam = rig.camera({0.0f, 3.0f, 3.0f}, {0.0f, 0.0f, 0.0f});
    const std::vector<render::PbrDrawItem> draws{rig.ground(kGray)};
    rig.pbr.set_decals({});
    const Frame base = capture(rig, cam, draws, false);
    rig.pbr.set_decals({decal_box({0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f})});
    const Frame dec = capture(rig, cam, draws, true);
    REQUIRE(rig.pbr.last_decal_count() == 1u);

    const auto inside = ShadingRig::pixel_of(cam, {0.0f, 0.0f, 0.0f});
    const auto outside = ShadingRig::pixel_of(cam, {1.5f, 0.0f, 0.0f});
    REQUIRE(inside.has_value());
    REQUIRE(outside.has_value());
    const Px bi = sample(base.albedo, base.rm, base.normal, *inside);
    const Px di = sample(dec.albedo, dec.rm, dec.normal, *inside);
    // Inside: albedo turns red, coverage alpha kept; only roughness (G) of roughness_metallic changes.
    CHECK(di.albedo[0] > 200);
    CHECK(di.albedo[1] < 30);
    CHECK(di.albedo[2] < 30);
    CHECK(di.albedo[3] == bi.albedo[3]);
    CHECK(near_u8(di.rm[1], 51, 3));
    CHECK(di.rm[0] == bi.rm[0]);
    CHECK(di.rm[2] == bi.rm[2]);
    CHECK(di.rm[3] == bi.rm[3]);
    // No normal texture: the normal target is untouched.
    for (int c = 0; c < 4; ++c) {
        CHECK(di.normal[c] == bi.normal[c]);
    }
    // Outside the box: every target identical.
    const Px bo = sample(base.albedo, base.rm, base.normal, *outside);
    const Px dout = sample(dec.albedo, dec.rm, dec.normal, *outside);
    CHECK(bo.albedo == dout.albedo);
    CHECK(bo.rm == dout.rm);

    // Whole image: changed pixels only inside the projected box footprint, R/B/A never change.
    u32 changed = 0;
    for (u32 y = 0; y < ShadingRig::kHeight; ++y) {
        for (u32 x = 0; x < ShadingRig::kWidth; ++x) {
            const auto a0 = read_rgba8(base.rm, ShadingRig::kWidth, x, y);
            const auto a1 = read_rgba8(dec.rm, ShadingRig::kWidth, x, y);
            REQUIRE(a0[0] == a1[0]);
            REQUIRE(a0[2] == a1[2]);
            REQUIRE(a0[3] == a1[3]);
            if (read_rgba8(base.albedo, ShadingRig::kWidth, x, y) != read_rgba8(dec.albedo, ShadingRig::kWidth, x, y)) {
                ++changed;
            }
        }
    }
    CHECK(changed > 100u);
    CHECK(changed < ShadingRig::kWidth * ShadingRig::kHeight / 3u);
    CHECK(rig.device->validation_error_count() == 0u);
}

} // namespace

TEST_CASE("ECR-G09 decal changes albedo/roughness inside the box only", "[pbr][decal][vulkan]") {
    SECTION("standard depth") {
        check_box_clip_and_channels(false);
    }
    SECTION("reversed-Z") {
        check_box_clip_and_channels(true);
    }
}

TEST_CASE("ECR-G09 decal: camera inside the box, wall angle fade, sort order", "[pbr][decal][vulkan]") {
    const bool reversed = GENERATE(false, true);
    ShadingRig rig(reversed);

    SECTION("camera inside the decal box still projects it") {
        const auto cam = rig.camera({0.0f, 1.0f, 1.5f}, {0.0f, 0.0f, -1.0f});
        const std::vector<render::PbrDrawItem> draws{rig.ground(kGray)};
        rig.pbr.set_decals({decal_box({0.0f, 0.0f, 0.0f}, {8.0f, 4.0f, 8.0f}, {0.0f, 0.0f, 1.0f, 1.0f})});
        const Frame dec = capture(rig, cam, draws, true);
        const auto p = ShadingRig::pixel_of(cam, {0.0f, 0.0f, -1.0f});
        REQUIRE(p.has_value());
        const auto a = read_rgba8(dec.albedo, ShadingRig::kWidth, (*p)[0], (*p)[1]);
        CHECK(a[2] > 200);
        CHECK(a[0] < 30);
    }

    SECTION("walls inside the box fade out by angle") {
        const auto cam = rig.camera({-2.5f, 2.5f, 3.0f}, {0.5f, 0.5f, 0.0f});
        // Wall face at x = 1.4 facing -X, inside the 4 m decal box.
        const std::vector<render::PbrDrawItem> draws{rig.ground(kGray), rig.box({1.5f, 1.5f, 0.0f}, {0.2f, 3.0f, 6.0f}, kGray)};
        rig.pbr.set_decals({});
        const Frame base = capture(rig, cam, draws, false);
        rig.pbr.set_decals({decal_box({0.0f, 0.0f, 0.0f}, {4.0f, 4.0f, 4.0f}, {1.0f, 0.0f, 0.0f, 1.0f})});
        const Frame dec = capture(rig, cam, draws, true);
        const auto wall = ShadingRig::pixel_of(cam, {1.4f, 1.0f, 0.0f});
        const auto floor = ShadingRig::pixel_of(cam, {-0.5f, 0.0f, 0.5f});
        REQUIRE(wall.has_value());
        REQUIRE(floor.has_value());
        const auto wn = read_rgba16f(base.normal, ShadingRig::kWidth, (*wall)[0], (*wall)[1]);
        REQUIRE(wn[0] < -0.9f); // the sampled pixel really is the wall
        CHECK(read_rgba8(dec.albedo, ShadingRig::kWidth, (*wall)[0], (*wall)[1]) ==
              read_rgba8(base.albedo, ShadingRig::kWidth, (*wall)[0], (*wall)[1]));
        CHECK(read_rgba8(dec.albedo, ShadingRig::kWidth, (*floor)[0], (*floor)[1])[0] > 200);
    }

    SECTION("higher sort_order draws on top, whatever the submission order") {
        const auto cam = rig.camera({0.0f, 3.0f, 3.0f}, {0.0f, 0.0f, 0.0f});
        const std::vector<render::PbrDrawItem> draws{rig.ground(kGray)};
        const auto p = ShadingRig::pixel_of(cam, {0.0f, 0.0f, 0.0f});
        REQUIRE(p.has_value());
        const auto red = decal_box({0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}, 1);
        const auto blue = decal_box({0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f}, 0);
        rig.pbr.set_decals({red, blue});
        auto a = read_rgba8(capture(rig, cam, draws, true).albedo, ShadingRig::kWidth, (*p)[0], (*p)[1]);
        CHECK(rig.pbr.last_decal_count() == 2u);
        CHECK(a[0] > 200);
        CHECK(a[2] < 30);
        auto red_low = red;
        red_low.sort_order = -1;
        rig.pbr.set_decals({red_low, blue});
        a = read_rgba8(capture(rig, cam, draws, true).albedo, ShadingRig::kWidth, (*p)[0], (*p)[1]);
        CHECK(a[2] > 200);
        CHECK(a[0] < 30);
        // Degenerate boxes and transparent decals are skipped.
        auto flat = red;
        flat.model = to_array(glm::scale(Mat4(1.0f), Vec3(1.0f, 0.0f, 1.0f)));
        auto clear = blue;
        clear.color[3] = 0.0f;
        rig.pbr.set_decals({flat, clear});
        (void)capture(rig, cam, draws, true);
        CHECK(rig.pbr.last_decal_count() == 0u);
    }
    CHECK(rig.device->validation_error_count() == 0u);
}
