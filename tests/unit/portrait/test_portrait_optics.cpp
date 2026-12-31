// Skin colour and light rig against values read back from the original demo's GPU buffers.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "portrait_optics.hpp"

#include <glm/gtc/packing.hpp>

using namespace yr;
using namespace yr::render::portrait;

namespace {

void check_near(Vec3 a, Vec3 b, f32 tolerance) {
    INFO(a.x << " " << a.y << " " << a.z << " vs " << b.x << " " << b.y << " " << b.z);
    CHECK(glm::length(a - b) < tolerance);
}

/// Three-quarter view of the demo (the far end of its turntable).
render::PortraitView side_view() {
    return {.eye = {1.1726229f, -0.018f, 0.96035403f}, .forward = {-0.78441525f, 0.0f, -0.62023604f}, .focus_distance = 1.4658842f};
}

} // namespace

TEST_CASE("Portrait skin colour table matches the original texture", "[portrait]") {
    const auto table = build_skin_colour_table();
    REQUIRE(table.size() == usize{kSkinTableSize} * kSkinTableSize * kSkinTableDepth * 4);
    struct Texel {
        u32 x, y, z;
        Vec3 rgb;
    };
    for (const Texel& t : {Texel{0, 0, 0, {0.505859375f, 0.44091796875f, 0.35107421875f}},
                           Texel{10, 20, 1, {0.463623046875f, 0.36181640625f, 0.271484375f}},
                           Texel{30, 40, 2, {0.3662109375f, 0.201416015625f, 0.141845703125f}},
                           Texel{63, 63, 3, {0.1351318359375f, 0.038787841796875f, 0.024688720703125f}}}) {
        const usize i = ((usize{t.z} * kSkinTableSize + t.y) * kSkinTableSize + t.x) * 4;
        check_near({glm::unpackHalf1x16(table[i]), glm::unpackHalf1x16(table[i + 1]), glm::unpackHalf1x16(table[i + 2])}, t.rgb, 1e-3f);
    }
}

TEST_CASE("Portrait skin reacts to its chromophores", "[portrait]") {
    const D3 base = skin_reflectance(0.03, 0.03, 0.75);
    const D3 tanned = skin_reflectance(0.08, 0.03, 0.75);
    const D3 flushed = skin_reflectance(0.03, 0.09, 0.75);
    const D3 blue = skin_reflectance(0.03, 0.09, 0.30);
    CHECK((tanned.r < base.r && tanned.g < base.g && tanned.b < base.b));
    CHECK(flushed.r / flushed.g > base.r / base.g);
    CHECK(blue.r < flushed.r); // deoxygenated blood absorbs more red
}

TEST_CASE("Portrait lights and scene constants match the original frame", "[portrait]") {
    SceneConstants s{};
    update_scene_constants(s, {}, {.frame = 351, .uv_age = 351, .light_age = 351, .camera_age = 60}, 1920, 1080);
    check_near(s.lights[0].centre, {-0.660453f, 0.876598f, 0.733919f}, 1e-4f);
    check_near(s.lights[0].half_u, {0.449587f, 0.0f, 0.434161f}, 1e-4f);
    check_near(s.lights[0].radiance, {3.855444f, 4.006789f, 4.262968f}, 2e-3f);
    check_near(s.lights[1].centre, {1.639824f, 0.429992f, 0.13594f}, 1e-4f);
    check_near(s.lights[1].radiance, {0.328274f, 0.34116f, 0.362973f}, 2e-3f);
    check_near(s.lights[2].centre, {0.969419f, 0.625587f, -0.73502f}, 1e-4f);
    check_near(s.lights[2].radiance, {3.063561f, 3.124835f, 3.226136f}, 2e-3f);
    CHECK(s.lights[0].area == Catch::Approx(2.625f));
    CHECK(s.lights[1].first_tile == 16.0f);
    CHECK(s.lights[2].first_tile == 24.0f);
    // Shadow view 0 of frame 351: position, size and atlas place.
    check_near(s.tiles[0].origin, {-1.514434f, 0.24351f, 0.729942f}, 1e-3f);
    CHECK(s.tiles[0].near_plane == Catch::Approx(1.465898f).margin(1e-3));
    CHECK(s.tiles[0].weight == 0.65f);
    CHECK(s.tiles[31].atlas_rect == Vec4(0.875f, 0.9f, 0.125f, 0.1f));
    CHECK(s.view_projection[0][0] == Catch::Approx(4.383117f).margin(1e-4));
    CHECK(s.view_projection[1][1] == Catch::Approx(7.792208f).margin(1e-4));
    CHECK(s.view_projection[3][2] == Catch::Approx(0.05f));
    CHECK(s.history_weight == Catch::Approx(0.025f));

    update_scene_constants(s, side_view(), {.frame = 1051, .uv_age = 7}, 1920, 1080);
    check_near(s.lights[0].centre, {-0.044235f, 0.876598f, 0.99973f}, 1e-4f);
    check_near(s.lights[1].centre, {1.240855f, 0.429992f, -1.025493f}, 1e-4f);
    check_near(s.lights[2].centre, {0.412972f, 0.625587f, -1.127066f}, 1e-4f);
    CHECK(s.history_weight == Catch::Approx(0.125f));

    const Vec3 rim = s.lights[2].radiance;
    render::PortraitView soft = side_view();
    soft.rim_level = 0.5f;
    soft.key_pitch = 0.0f;
    update_scene_constants(s, soft, {.frame = 1051, .uv_age = 7}, 1920, 1080);
    check_near(s.lights[2].radiance, rim * 0.5f, 1e-4f);
    CHECK(std::abs(s.lights[0].centre.y) < 0.1f); // the key box went down to the height of the head
}

TEST_CASE("Portrait shadow atlas tiles do not overlap", "[portrait]") {
    for (u32 i = 0; i < 32; ++i) {
        const AtlasTile a = shadow_atlas_tile(i);
        CHECK((a.x + a.size <= 4 * kShadowTile && a.y + a.size <= 5 * kShadowTile));
        for (u32 j = 0; j < i; ++j) {
            const AtlasTile b = shadow_atlas_tile(j);
            CHECK((a.x + a.size <= b.x || b.x + b.size <= a.x || a.y + a.size <= b.y || b.y + b.size <= a.y));
        }
    }
}

TEST_CASE("Portrait eyelid patch is used only close to an eye", "[portrait]") {
    const std::array<Vec3, 2> eyes{Vec3(0.0314f, 0.02f, 0.06f), Vec3(-0.0314f, 0.02f, 0.06f)};
    CHECK(eyelid_patch_weight({}, eyes, 1920, 1080) == 0.0f);
    render::PortraitView near_eye{.eye = {0.0213f, 0.0168f, 0.829f}, .tan_half_fov = 0.0309f, .focus_distance = 0.737f, .aperture = 0.002f};
    CHECK(eyelid_patch_weight(near_eye, eyes, 1920, 1080) > 0.0f);
    near_eye.eye.x = 0.5f; // the eyes are out of the frame
    CHECK(eyelid_patch_weight(near_eye, eyes, 1920, 1080) == 0.0f);
}
