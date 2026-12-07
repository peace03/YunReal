// Near-field shadow density: DirectionalLight.shadow_max_distance caps the CSM split range.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/render/pbr_passes.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <cmath>
#include <cstring>

namespace {

constexpr yr::u32 kShadowRes = 2048u;

std::array<yr::f32, 16> to_array16(const yr::Mat4& m) {
    std::array<yr::f32, 16> out{};
    std::memcpy(out.data(), glm::value_ptr(m), sizeof(out));
    return out;
}

// Camera at the origin looking down -Z, 60 deg vertical FOV, 16:9, Reversed-Z like the runtime.
yr::render::PbrCameraData camera_with_far(yr::f32 far_plane) {
    const yr::Mat4 view = glm::lookAtRH(yr::Vec3(0.0f), yr::Vec3(0.0f, 0.0f, -1.0f), yr::Vec3(0.0f, 1.0f, 0.0f));
    const yr::Mat4 proj = yr::ecs::perspective_reversed_z(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, far_plane);
    yr::render::PbrCameraData c{};
    c.view_proj = to_array16(proj * view);
    c.inv_view_proj = to_array16(glm::inverse(proj * view));
    c.view = to_array16(view);
    c.proj = to_array16(proj);
    c.near_plane = 0.1f;
    c.far_plane = far_plane;
    c.width = 1920;
    c.height = 1080;
    return c;
}

yr::render::CsmCascadeData cascades(yr::f32 far_plane, yr::f32 shadow_max_distance) {
    yr::render::PbrLightData lights{};
    lights.sun.shadow_max_distance = shadow_max_distance;
    lights.sun_direction = {0.4f, -0.8f, 0.3f};
    yr::render::CsmCascadeData csm{};
    yr::render::PbrPipeline::compute_csm_cascades(camera_with_far(far_plane), lights, kShadowRes, csm);
    return csm;
}

// World-space size of one shadow texel: the ortho X scale of light_view_proj is 1 / radius.
yr::f32 texel_size_m(const yr::render::CsmCascadeData& csm, yr::u32 c) {
    yr::Mat4 m(1.0f);
    std::memcpy(&m, csm.light_view_proj[c].data(), sizeof(m));
    const yr::f32 inv_radius = glm::length(yr::Vec3(m[0][0], m[1][0], m[2][0]));
    return 2.0f / (inv_radius * static_cast<yr::f32>(kShadowRes));
}

} // namespace

TEST_CASE("DirectionalLight.shadow_max_distance defaults to a 120 m cap", "[pbr][csm][shadow_distance]") {
    CHECK(yr::ecs::DirectionalLight{}.shadow_max_distance == 120.0f);
}

TEST_CASE("CSM splits are distributed up to min(far_plane, shadow_max_distance)", "[pbr][csm][shadow_distance]") {
    const auto capped = cascades(1000.0f, 120.0f);
    CHECK(capped.split_depths[3] == Catch::Approx(120.0f));
    CHECK(capped.split_depths[0] < 5.0f);
    for (yr::u32 c = 1; c < 4; ++c) {
        CHECK(capped.split_depths[c] > capped.split_depths[c - 1]);
    }

    // Camera far below the cap wins.
    CHECK(cascades(60.0f, 120.0f).split_depths[3] == Catch::Approx(60.0f));

    // <= 0 (or NaN) falls back to the camera far plane: the previous fixed splits.
    for (const yr::f32 off : {0.0f, -1.0f, std::nanf("")}) {
        const auto legacy = cascades(1000.0f, off);
        CHECK(legacy.split_depths[0] == 10.0f);
        CHECK(legacy.split_depths[3] == 250.0f);
    }
}

TEST_CASE("Capped CSM cascades still cover their camera frustum slice", "[pbr][csm][shadow_distance]") {
    const auto csm = cascades(1000.0f, 120.0f);
    yr::f32 near_d = 0.1f;
    for (yr::u32 c = 0; c < 4; ++c) {
        yr::Mat4 lvp(1.0f);
        std::memcpy(&lvp, csm.light_view_proj[c].data(), sizeof(lvp));
        for (const yr::f32 d : {near_d + 0.01f, 0.5f * (near_d + csm.split_depths[c]), csm.split_depths[c]}) {
            const yr::f32 half_h = d * std::tan(glm::radians(30.0f));
            const yr::f32 half_w = half_h * 16.0f / 9.0f;
            for (const yr::f32 sx : {-1.0f, 1.0f}) {
                const yr::Vec4 p = lvp * yr::Vec4(sx * half_w, sx * half_h, -d, 1.0f);
                CHECK(std::abs(p.x) <= 1.001f);
                CHECK(std::abs(p.y) <= 1.001f);
                CHECK(p.z >= 0.0f);
                CHECK(p.z <= 1.0f);
            }
        }
        near_d = csm.split_depths[c];
    }
}

TEST_CASE("Capped CSM raises cascade 0 texel density", "[pbr][csm][shadow_distance][metrics]") {
    const auto legacy = cascades(1000.0f, 0.0f);
    const auto capped = cascades(1000.0f, 120.0f);

    // The "practical split" formula the engine synthesizes when the fixed splits do not fit
    // (88.15 m at far 1000 m), reproduced by invalidating them.
    yr::render::CsmCascadeData synthesized{};
    synthesized.split_depths = {0.0f, 0.0f, 0.0f, 0.0f};
    yr::render::PbrLightData lights{};
    lights.sun.shadow_max_distance = 0.0f;
    yr::render::PbrPipeline::compute_csm_cascades(camera_with_far(1000.0f), lights, kShadowRes, synthesized);

    const yr::f32 vs_legacy = texel_size_m(legacy, 0) / texel_size_m(capped, 0);
    const yr::f32 vs_synth = texel_size_m(synthesized, 0) / texel_size_m(capped, 0);
    WARN("cascade0 split_m legacy=" << legacy.split_depths[0] << " synthesized=" << synthesized.split_depths[0]
                                    << " capped=" << capped.split_depths[0]);
    WARN("cascade0 cm/texel legacy=" << 100.0f * texel_size_m(legacy, 0)
                                     << " synthesized=" << 100.0f * texel_size_m(synthesized, 0)
                                     << " capped=" << 100.0f * texel_size_m(capped, 0));
    WARN("cascade0 density gain vs_legacy=" << vs_legacy << "x vs_synthesized=" << vs_synth << "x");
    CHECK(vs_legacy > 1.8f);
    CHECK(vs_synth > 15.0f);
}
