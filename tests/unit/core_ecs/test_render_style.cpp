// RenderStyle and the orthographic / isometric camera: defaults, range checks, scene round trip, rig.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/render_style.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"

#include <limits>
#include <string>

using namespace yr;
using namespace yr::ecs;
using Catch::Approx;

namespace {

Vec3 project(const Mat4& m, const Vec3& p) {
    const Vec4 c = m * Vec4(p, 1.0f);
    return Vec3(c) / c.w;
}

Mat4 view_of(const Transform& t) {
    const Mat4 rot = euler_yxz_deg_to_mat4(t.rotation_euler_deg);
    const Vec3 at(t.position[0], t.position[1], t.position[2]);
    return glm::lookAtRH(at, at - Vec3(rot[2]), Vec3(rot[1]));
}

} // namespace

TEST_CASE("RenderStyle: photoreal by default, every preset is valid, bad values name their field", "[ecs][style]") {
    CHECK(RenderStyle{}.preset == "photoreal");
    CHECK(Camera{}.projection == "perspective");
    for (const auto name : kStylePresets) CHECK(validate_render_style({.preset = std::string(name)}).has_value());
    const auto bad = [](RenderStyle s, const char* field) {
        const auto r = validate_render_style(s);
        INFO(field);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find(field) != std::string::npos);
    };
    bad({.preset = "oil"}, "watercolor"); // the message lists the names
    bad({.strength = 1.5f}, "strength");
    bad({.outline = std::numeric_limits<f32>::quiet_NaN()}, "outline");
    bad({.pattern_scale = 0.0f}, "pattern_scale");
    bad({.pixel_height = 7}, "pixel_height");
    bad({.levels = 1}, "levels");
    bad({.ink = std::array<f32, 3>{0.0f, 2.0f, 0.0f}}, "ink");
    CHECK_FALSE(validate_camera_projection({.projection = "fisheye"}).has_value());
    CHECK_FALSE(validate_camera_projection({.ortho_height_m = 0.0f}).has_value());
    CHECK_FALSE(validate_camera_projection({.iso_pitch_deg = 0.0f}).has_value());
    CHECK(validate_camera_projection({.projection = "isometric"}).has_value());
}

TEST_CASE("RenderStyle and the camera projection survive the scene codec", "[ecs][scene][style]") {
    World world;
    REQUIRE(load_scene_json(world, R"({"version":"1.0","entities":[
        {"id":"cam","components":{"Transform":{},"Camera":{"projection":"isometric","ortho_height_m":9,"iso_target":"hero"}}},
        {"id":"style","components":{"RenderStyle":{"preset":"1bit","paper":[1,0.5,0.25]}}}]})")
                .has_value());
    auto saved = save_scene_json(world, SceneSettings{});
    REQUIRE(saved.has_value());
    World again;
    REQUIRE(load_scene_json(again, *saved).has_value());
    const auto style = again.raw().lookup("style").get<RenderStyle>();
    CHECK(style.preset == "1bit");
    REQUIRE(style.paper.has_value());
    CHECK((*style.paper)[1] == 0.5f);
    const auto cam = again.raw().lookup("cam").get<Camera>();
    CHECK(cam.projection == "isometric");
    CHECK(cam.ortho_height_m == 9.0f);
    CHECK(cam.iso_target == "hero");
}

TEST_CASE("Camera projection: perspective is the old matrix, orthographic keeps sizes and Reversed-Z", "[ecs][style]") {
    const Camera persp{.fov_deg = 50.0f, .near_plane = 0.2f, .far_plane = 300.0f};
    CHECK(camera_projection(persp, 1.5f) == perspective_reversed_z(glm::radians(50.0f), 1.5f, 0.2f, 300.0f));
    CHECK(equivalent_fov_deg(persp) == 50.0f);

    const Camera ortho{.near_plane = 0.5f, .far_plane = 100.0f, .projection = "orthographic", .ortho_height_m = 8.0f};
    const Mat4 p = camera_projection(ortho, 2.0f);
    CHECK(project(p, {0.0f, 0.0f, -0.5f}).z == Approx(1.0f));
    CHECK(project(p, {0.0f, 0.0f, -100.0f}).z == Approx(0.0f).margin(1e-6));
    for (const f32 z : {-1.0f, -50.0f}) { // the same size at any distance
        CHECK(project(p, {8.0f, 4.0f, z}).x == Approx(1.0f));
        CHECK(project(p, {8.0f, 4.0f, z}).y == Approx(1.0f));
    }
}

TEST_CASE("Isometric rig: axes spread by 120 degrees, target centred, Transform untouched", "[ecs][style]") {
    World world;
    REQUIRE(load_scene_json(world, R"({"version":"1.0","entities":[
        {"id":"group","components":{"Transform":{"position":[1,0,0]}}},
        {"id":"hero","parent":"group","components":{"Transform":{"position":[2,1,-2]}}}]})")
                .has_value());
    Camera cam{.projection = "isometric", .iso_target = "hero"};
    cam.iso_focus = {0.0f, 1.0f, 0.0f};
    const Transform authored{.position = {1.0f, 2.0f, 3.0f}, .rotation_euler_deg = {4.0f, 5.0f, 6.0f}};
    const auto at = isometric_target_position(world, cam);
    CHECK(at == std::array<f32, 3>{3.0f, 1.0f, -2.0f});
    const Transform pose = camera_pose(cam, authored, at);
    const Mat4 vp = camera_projection(cam, 1.0f) * view_of(pose);
    const Vec3 centre = project(vp, {3.0f, 2.0f, -2.0f});
    CHECK(centre.x == Approx(0.0f).margin(1e-4));
    CHECK(centre.y == Approx(0.0f).margin(1e-4));

    // True isometric: the three world axes have the same length on screen.
    const auto length_of = [&](const Vec3& d) { return glm::length(glm::vec2(project(vp, Vec3(3.0f, 2.0f, -2.0f) + d) - centre)); };
    const f32 x = length_of({1.0f, 0.0f, 0.0f});
    CHECK(length_of({0.0f, 1.0f, 0.0f}) == Approx(x).epsilon(1e-3));
    CHECK(length_of({0.0f, 0.0f, 1.0f}) == Approx(x).epsilon(1e-3));

    cam.iso_target = "gone";
    CHECK(isometric_target_position(world, cam) == std::array<f32, 3>{0.0f, 0.0f, 0.0f});
    cam.projection = "perspective";
    CHECK(camera_pose(cam, authored).position == authored.position);
}
