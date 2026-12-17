// ECR-G09 shading parameters: sun contact shadows (on/off, length), AO micro-shadowing and
// material layering (moss / dust / wetness) in the G-Buffer.
#include "shading_test_rig.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace yr;
using namespace yr::pbr_test;

namespace {

const render::PbrMaterialData kGray{
    .base_color_factor = {0.5f, 0.5f, 0.5f, 1.0f},
    .metallic_factor = 0.0f,
    .roughness_factor = 0.7f,
};

render::PbrLightData low_sun(Vec3 dir) {
    render::PbrLightData lights{};
    lights.sun.color = {1.0f, 1.0f, 1.0f};
    lights.sun.intensity_lux = 100000.0f;
    lights.sun.cast_shadows = true;
    const Vec3 d = glm::normalize(dir);
    lights.sun_direction = {d.x, d.y, d.z};
    return lights;
}

struct LumaDiff {
    u32 darker = 0;
    u32 brighter = 0;
    u32 non_finite = 0;
};

LumaDiff compare(const std::vector<u8>& test, const std::vector<u8>& ref, f32 ratio) {
    LumaDiff d{};
    for (u32 y = 0; y < ShadingRig::kHeight; ++y) {
        for (u32 x = 0; x < ShadingRig::kWidth; ++x) {
            const auto t = read_rgba16f(test, ShadingRig::kWidth, x, y);
            const f32 lt = luminance(t);
            const f32 lr = luminance(read_rgba16f(ref, ShadingRig::kWidth, x, y));
            if (!std::isfinite(lt) || !std::isfinite(t[3])) {
                ++d.non_finite;
                continue;
            }
            if (lr > 1e-3f && lt < lr * ratio) {
                ++d.darker;
            }
            if (lt > lr * 1.01f + 1e-4f) {
                ++d.brighter;
            }
        }
    }
    return d;
}

} // namespace

TEST_CASE("ECR-G09 contact shadows follow PostProcessVolume on/off and length", "[pbr][contact][vulkan]") {
    ShadingRig rig(false);
    const auto lights = low_sun({0.75f, -0.45f, 0.0f});
    auto cam = rig.camera({0.9f, 0.7f, 1.0f}, {0.35f, 0.0f, 0.0f});
    const std::vector<render::PbrDrawItem> prop{rig.ground(kGray), rig.box({0.0f, 0.2f, 0.0f}, {0.4f, 0.4f, 0.4f}, kGray)};
    const std::vector<render::PbrDrawItem> plane{rig.ground(kGray)};

    auto lit = [&](const render::PbrCameraData& c, const std::vector<render::PbrDrawItem>& draws) {
        rig.render_lit(c, draws, lights);
        return rig.read(rig.bundle.hdr_lit);
    };
    // Default = off: an untouched camera renders bit-identically to an explicitly disabled one.
    REQUIRE_FALSE(cam.contact_shadows_enabled);
    REQUIRE(cam.contact_shadow_max_length_m == 0.5f);
    const auto def = lit(cam, prop);
    cam.contact_shadows_enabled = true;
    const auto on = lit(cam, prop);
    cam.contact_shadows_enabled = false;
    const auto off = lit(cam, prop);
    CHECK(def == off);
    cam.contact_shadows_enabled = true;
    cam.contact_shadow_max_length_m = 0.0f;
    const auto zero_len = lit(cam, prop);

    const LumaDiff d = compare(on, off, 0.8f);
    CHECK(d.darker >= 10u);   // the prop's foot gets a contact shadow
    CHECK(d.brighter == 0u);  // contact shadows only ever darken
    CHECK(d.non_finite == 0u);
    CHECK(zero_len == off);   // length 0 = off

    // A lone plane never shadows itself.
    cam.contact_shadow_max_length_m = 0.5f;
    cam.contact_shadows_enabled = true;
    const auto plane_on = lit(cam, plane);
    cam.contact_shadows_enabled = false;
    const auto plane_off = lit(cam, plane);
    CHECK(compare(plane_on, plane_off, 0.98f).darker == 0u);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("ECR-G09 micro-shadowing darkens the sun only where AO is low", "[pbr][micro][vulkan]") {
    ShadingRig rig(false, /*gtao=*/true);
    const auto lights = low_sun({0.8f, -0.6f, 0.2f});
    auto cam = rig.camera({0.5f, 2.5f, 3.0f}, {0.0f, 0.3f, 0.0f});
    const std::vector<render::PbrDrawItem> draws{
        rig.ground(kGray),
        rig.box({0.0f, 0.5f, 0.0f}, {1.0f, 1.0f, 1.0f}, kGray),
        rig.box({0.9f, 0.3f, 0.0f}, {0.6f, 0.6f, 1.5f}, kGray),
    };
    REQUIRE(cam.micro_shadow_intensity == 0.0f);
    rig.render_lit(cam, draws, lights);
    const auto base = rig.read(rig.bundle.hdr_lit);
    rig.render_lit(cam, draws, lights);
    CHECK(rig.read(rig.bundle.hdr_lit) == base); // deterministic baseline

    cam.micro_shadow_intensity = 1.0f;
    rig.render_lit(cam, draws, lights);
    const auto micro = rig.read(rig.bundle.hdr_lit);
    const LumaDiff d = compare(micro, base, 0.97f);
    CHECK(d.darker > 0u);
    CHECK(d.brighter == 0u);
    CHECK(d.non_finite == 0u);

    // Open ground far from the props (AO ~ 1): unchanged.
    const auto open = ShadingRig::pixel_of(cam, {-1.8f, 0.0f, 0.0f});
    REQUIRE(open.has_value());
    const f32 l0 = luminance(read_rgba16f(base, ShadingRig::kWidth, (*open)[0], (*open)[1]));
    const f32 l1 = luminance(read_rgba16f(micro, ShadingRig::kWidth, (*open)[0], (*open)[1]));
    CHECK(std::abs(l1 - l0) <= l0 * 0.02f + 1e-4f);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("ECR-G09 material layering: amounts 0 identical, moss on top faces, wetness", "[pbr][layering][vulkan]") {
    ShadingRig rig(false);
    const auto cam = rig.camera({2.0f, 2.5f, 2.5f}, {0.0f, 0.5f, 0.0f});
    auto frame = [&](const render::PbrMaterialData& m) {
        rig.render_gbuffer(cam, {rig.ground(kGray), rig.box({0.0f, 0.5f, 0.0f}, {1.0f, 1.0f, 1.0f}, m)}, false);
        return std::array<std::vector<u8>, 3>{rig.read(rig.bundle.targets.albedo),
                                              rig.read(rig.bundle.targets.roughness_metallic),
                                              rig.read(rig.bundle.targets.normal)};
    };
    const auto base = frame(kGray);
    const auto top = ShadingRig::pixel_of(cam, {0.0f, 1.0f, 0.0f});
    const auto side = ShadingRig::pixel_of(cam, {0.5f, 0.5f, 0.1f});
    REQUIRE(top.has_value());
    REQUIRE(side.has_value());
    REQUIRE(read_rgba16f(base[2], ShadingRig::kWidth, (*top)[0], (*top)[1])[1] > 0.9f);
    REQUIRE(read_rgba16f(base[2], ShadingRig::kWidth, (*side)[0], (*side)[1])[0] > 0.9f);
    auto at = [](const std::vector<u8>& img, const std::optional<std::array<u32, 2>>& p) {
        return read_rgba8(img, ShadingRig::kWidth, (*p)[0], (*p)[1]);
    };

    SECTION("all amounts 0 is pixel-identical whatever the other layer parameters") {
        auto m = kGray;
        m.layering.moss_color = {1.0f, 0.0f, 1.0f};
        m.layering.dust_roughness = 0.1f;
        m.layering.up_threshold = -1.0f;
        m.layering.use_occlusion = true;
        CHECK_FALSE(m.layering.active());
        CHECK(frame(m) == base);
    }
    SECTION("moss covers up-facing surfaces only") {
        auto m = kGray;
        m.layering.moss_amount = 1.0f;
        m.layering.curvature_strength = 0.0f;
        const auto f = frame(m);
        const auto a = at(f[0], top);
        CHECK(a[1] > a[0]);
        CHECK(a[1] > a[2]);
        CHECK(a != at(base[0], top));
        CHECK(std::abs(static_cast<int>(at(f[1], top)[1]) - 217) <= 3); // moss roughness 0.85
        CHECK(at(f[0], side) == at(base[0], side));
        CHECK(at(f[1], side) == at(base[1], side));
    }
    SECTION("dust lightens flat tops, wetness darkens and smooths everything") {
        auto m = kGray;
        m.layering.dust_amount = 1.0f;
        const auto dust = frame(m);
        CHECK(at(dust[0], top)[0] > at(base[0], top)[0]);
        CHECK(at(dust[0], side) == at(base[0], side));
        m.layering.dust_amount = 0.0f;
        m.layering.wetness = 1.0f;
        const auto wet = frame(m);
        for (const auto& p : {top, side}) {
            CHECK(at(wet[0], p)[0] < at(base[0], p)[0]);
            CHECK(at(wet[1], p)[1] < 30);                     // roughness -> 0.08
            CHECK(at(wet[1], p)[2] == at(base[1], p)[2]);     // metallic untouched
        }
    }
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("ssr_sky_occlusion: a glossy floor reflects the wall standing on it, not the sky", "[pbr][ssr][vulkan]") {
    ShadingRig rig(false);
    const auto lights = low_sun({0.0f, -0.5f, -0.8f}); // sun behind the camera: the floor point stays lit
    auto cam = rig.camera({0.0f, 0.6f, 4.0f}, {0.0f, 0.4f, 0.0f});
    auto glossy = kGray;
    glossy.roughness_factor = 0.15f;
    auto dark = kGray;
    dark.base_color_factor = {0.05f, 0.08f, 0.05f, 1.0f};
    const std::vector<render::PbrDrawItem> draws{
        rig.ground(glossy),
        rig.box({0.0f, 1.0f, -1.0f}, {4.0f, 2.0f, 0.3f}, dark),
    };
    REQUIRE(cam.ssr_sky_occlusion == 0.0f);
    rig.render_lit(cam, draws, lights);
    const auto base = rig.read(rig.bundle.hdr_lit);
    cam.ssr_sky_occlusion = 1.0f;
    rig.render_lit(cam, draws, lights);
    const auto occluded = rig.read(rig.bundle.hdr_lit);
    cam.ssr_sky_occlusion = 0.0f;
    rig.render_lit(cam, draws, lights);
    CHECK(rig.read(rig.bundle.hdr_lit) == base); // 0 = the previous image

    // Floor in front of the wall: its grazing reflection ray meets the dark wall about 1 m away.
    const auto floor_px = ShadingRig::pixel_of(cam, {0.0f, 0.0f, 0.2f});
    // The wall face: its reflection ray heads back past the camera (off-screen), so no change.
    const auto wall_px = ShadingRig::pixel_of(cam, {0.0f, 1.2f, -0.85f});
    REQUIRE(floor_px.has_value());
    REQUIRE(wall_px.has_value());
    const f32 f0 = luminance(read_rgba16f(base, ShadingRig::kWidth, (*floor_px)[0], (*floor_px)[1]));
    const f32 f1 = luminance(read_rgba16f(occluded, ShadingRig::kWidth, (*floor_px)[0], (*floor_px)[1]));
    const f32 w0 = luminance(read_rgba16f(base, ShadingRig::kWidth, (*wall_px)[0], (*wall_px)[1]));
    const f32 w1 = luminance(read_rgba16f(occluded, ShadingRig::kWidth, (*wall_px)[0], (*wall_px)[1]));
    INFO("floor " << f0 << " -> " << f1 << ", wall " << w0 << " -> " << w1);
    CHECK(f1 < 0.9f * f0);
    CHECK(std::abs(w1 - w0) <= 0.01f * w0 + 1e-4f);
    CHECK(compare(occluded, base, 0.97f).non_finite == 0u);
    CHECK(rig.device->validation_error_count() == 0u);
}
