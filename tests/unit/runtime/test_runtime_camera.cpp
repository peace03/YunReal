// Phase K: camera rig, optics, comfort settings and near fade in the runtime. The rig moves the picture
// and never the camera entity, the defaults are bit-identical, and nothing transient reaches a save.
#include "yunreal/camera/lens.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glaze/glaze.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace camera_rt_test {
struct Rig {
    bool has_rig = false;
    yr::ecs::CameraRig rig;
    yr::f32 trauma = 0.0f;
    std::array<yr::f32, 3> offset_rotation_deg{};
    yr::f32 fov_deg = 0.0f;
    yr::f32 speed_vignette = 0.0f;
    std::string faded_entity;
    yr::f32 fade = 0.0f;
};
struct Optics {
    yr::f32 vertical_fov_deg = 0.0f;
    yr::f32 focus_now_m = 0.0f;
    bool pulling = false;
};
} // namespace camera_rt_test

namespace {

namespace fs = std::filesystem;
using namespace yr;
using namespace camera_rt_test;
using Catch::Approx;

constexpr u32 kW = 160;
constexpr u32 kH = 90;

struct Session {
    fs::path dir;
    runtime::EngineRuntime rt;
    bool ok = false;

    explicit Session(std::string_view camera_extra = "", std::string_view hero_position = "[0, 0, 0]", std::string_view camera_roll = "0") {
        dir = fs::temp_directory_path() / ("yr_runtime_camera_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
        const fs::path scene = dir / "camera.yun.scene.json";
        {
            std::ofstream out(scene, std::ios::binary);
            out << R"({"version":"1.0","entities":[
                {"id":"Cam","components":{"Transform":{"position":[0,1.5,4],"rotation_euler_deg":[-5,10,)" << camera_roll
                << R"(]},"Camera":{"fov_deg":60,"primary":true})" << camera_extra << R"(}},
                {"id":"Sun","components":{"Transform":{"rotation_euler_deg":[-50,30,0]},"DirectionalLight":{"intensity_lux":30000}}},
                {"id":"Floor","components":{"Transform":{"position":[0,-0.1,0],"scale":[20,0.2,20]},"MeshRenderer":{"mesh":"procedural://cube"}}},
                {"id":"Hero","components":{"Transform":{"position":)" << hero_position << R"(},"MeshRenderer":{"mesh":"procedural://cube"}}}]})";
        }
        ok = rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = true, .enable_audio = false,
                            .enable_animation = false, .enable_scripts = false, .enable_rt_gi = false, .enable_particles = false,
                            .width = kW, .height = kH}).has_value();
        if (ok) REQUIRE(rt.load_scene_file(scene).has_value());
    }
    ~Session() {
        rt.shutdown();
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void frames(int n) {
        for (int i = 0; i < n; ++i) {
            REQUIRE(rt.step_simulation(1, 1.0f / 60.0f, 7).has_value());
            REQUIRE(rt.render_frame().has_value());
        }
    }
    std::vector<u8> pixels() {
        rt.rhi_device()->wait_idle();
        auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("lit"));
        REQUIRE(rb.has_value());
        return *rb;
    }
    template <typename T = Rig>
    T call(std::string_view tool, std::string_view params = "{}") {
        auto r = rt.mcp_registry().invoke(tool, params);
        INFO(tool << " " << params);
        if (!r) FAIL(describe(r.error()));
        T v{};
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(v, *r));
        return v;
    }
    ecs::Transform camera() { return rt.world().raw().lookup("Cam").get<ecs::Transform>(); }
};

bool same(const ecs::Transform& a, const ecs::Transform& b) {
    return a.position == b.position && a.rotation_euler_deg == b.rotation_euler_deg;
}

} // namespace

TEST_CASE("Runtime camera: a default rig and default comfort change no pixel", "[runtime][camera][phase_k][gpu]") {
    std::vector<u8> base;
    {
        Session s;
        if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
        s.frames(5);
        base = s.pixels();
    }
    Session s(R"(,"CameraRig":{})");
    s.rt.set_camera_comfort({});
    s.frames(5);
    CHECK(s.pixels() == base);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime camera: shake, kick and dutch move the picture, never the aim", "[runtime][camera][phase_k][gpu]") {
    Session s(R"(,"CameraRig":{"move":"handheld","dutch_deg":5,"vibration_deg":0.2})");
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    s.frames(2);
    const ecs::Transform before = s.camera();
    f32 peak = 0.0f;
    for (int i = 0; i < 12; ++i) {
        (void)s.call("camera.impulse", R"({"trauma":0.8,"rotation_deg":[2,0.5,0],"from":[1,1,0]})");
        s.frames(10);
        peak = std::max(peak, std::abs(s.call("camera.rig").offset_rotation_deg[0]));
        REQUIRE(same(s.camera(), before)); // bit-exact: no drift can add up
    }
    CHECK(peak > 0.5f);
    CHECK(s.rt.camera_view().roll_deg != 0.0f);
    s.frames(90);
    CHECK(s.call("camera.rig").trauma == 0.0f);
    CHECK(same(s.camera(), before));

    // Paused: the picture stands still.
    s.rt.set_camera_frame_time(0.0f, 1.0f / 60.0f);
    (void)s.call("camera.impulse", R"({"trauma":1})");
    REQUIRE(s.rt.render_frame().has_value());
    const auto still = s.call("camera.rig");
    REQUIRE(s.rt.render_frame().has_value());
    CHECK(s.call("camera.rig").offset_rotation_deg == still.offset_rotation_deg);
    CHECK(s.call("camera.rig").trauma == still.trauma);
    CHECK_FALSE(s.rt.mcp_registry().invoke("camera.rig", R"({"move":"drunk"})").has_value());
    CHECK_FALSE(s.rt.mcp_registry().invoke("camera.rig", R"({"dutch":3})").has_value());
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime camera: comfort settings win over the scene", "[runtime][camera][phase_k][gpu]") {
    Session s(R"(,"CameraRig":{"move":"handheld","dutch_deg":8})", "[0, 0, 0]", "12");
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    s.frames(3);
    CHECK(s.rt.camera_view().roll_deg == Approx(20.0f).margin(1.5f));
    s.rt.set_camera_comfort({.shake = 0.0f, .horizon_lock = true, .fov_deg = 90.0f});
    (void)s.call("camera.impulse", R"({"trauma":1,"rotation_deg":[10,0,10]})");
    s.frames(3);
    CHECK(s.rt.camera_view().roll_deg == Approx(0.0f).margin(1.0e-4f));
    const Rig r = s.call("camera.rig");
    CHECK(r.offset_rotation_deg[0] == 0.0f);
    CHECK(r.fov_deg == Approx(90.0f).margin(0.01f));
    CHECK(s.camera().rotation_euler_deg[2] == 12.0f); // the scene keeps its own tilt
}

TEST_CASE("Runtime camera: optics mounts a full-frame lens and pulls focus", "[runtime][camera][phase_k][gpu]") {
    Session s;
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    s.frames(1);
    const f32 aspect = static_cast<f32>(kW) / static_cast<f32>(kH);
    for (const f32 mm : {24.0f, 50.0f, 135.0f}) {
        const auto o = s.call<Optics>("camera.optics", R"({"focal_mm":)" + std::to_string(mm) + "}");
        s.frames(1);
        CHECK(o.vertical_fov_deg == Approx(camera::vertical_fov_deg(mm, aspect)));
        CHECK(s.call("camera.rig").fov_deg == Approx(o.vertical_fov_deg));
        CHECK(s.rt.world().raw().lookup("Cam").get<ecs::Camera>().fov_deg == 60.0f);
    }
    (void)s.call("camera.optics", R"({"focus_m":2,"focus_pull_s":0.5})");
    s.frames(40);
    CHECK(s.call<Optics>("camera.optics").focus_now_m == Approx(2.0f));
    (void)s.call("camera.optics", R"({"focus_m":8})");
    s.frames(10);
    const auto mid = s.call<Optics>("camera.optics");
    CHECK(mid.pulling);
    CHECK((mid.focus_now_m > 2.0f && mid.focus_now_m < 8.0f));
    s.frames(40);
    CHECK(s.call<Optics>("camera.optics").focus_now_m == Approx(8.0f));
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime camera: a target close to the camera dithers out and is saved whole", "[runtime][camera][phase_k][gpu]") {
    Session s(R"(,"CameraDirector":{"target":"Hero","arm_length":1.2,"collide":false,"fade_start_m":3,"fade_end_m":0.3})");
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    s.frames(20);
    const Rig near = s.call("camera.rig");
    CHECK(near.faded_entity == "Hero");
    CHECK((near.fade > 0.1f && near.fade <= 1.0f));
    const std::vector<u8> faded = s.pixels();
    auto json = ecs::save_scene_json(s.rt.world(), s.rt.active_scene_settings());
    REQUIRE(json.has_value());
    CHECK(json->find("CameraFade") == std::string::npos);

    auto cam = s.rt.world().raw().lookup("Cam");
    auto cd = cam.get<ecs::CameraDirector>();
    cd.fade_start_m = 0.0f;
    cam.set<ecs::CameraDirector>(cd);
    s.frames(3);
    CHECK(s.call("camera.rig").faded_entity.empty());
    CHECK(s.pixels() != faded);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Phase K camera components round-trip through the scene codec", "[runtime][camera][phase_k]") {
    ecs::World world;
    ecs::CameraRig rig{.clock = "real", .move = "steadicam", .dutch_deg = -4.0f, .head_bob = 0.5f, .walker = "Hero"};
    rig.lens = {.enabled = true, .focal_mm = 85.0f, .f_stop = 1.8f, .focus_entity = "Hero"};
    ecs::CameraDirector cd{.target = "Hero", .transition = "inertialize", .framing = "dolly", .dolly_points = {{0, 1, 0}, {5, 1, 0}, {9, 2, 3}},
                           .dead_zone = {0.1f, 0.2f}, .soft_zone = {0.4f, 0.5f}, .lookahead_s = 0.4f, .ignore_thin_m = 0.15f, .fade_start_m = 0.8f};
    world.create_entity("Cam").set<ecs::Transform>({}).set<ecs::Camera>({}).set<ecs::CameraRig>(rig).set<ecs::CameraDirector>(cd);
    const auto json = ecs::save_scene_json(world, {});
    REQUIRE(json.has_value());
    ecs::World again;
    REQUIRE(ecs::load_scene_json(again, *json).has_value());
    const auto cam = again.raw().lookup("Cam");
    CHECK(cam.get<ecs::CameraRig>().lens.focal_mm == 85.0f);
    CHECK(cam.get<ecs::CameraRig>().move == "steadicam");
    CHECK(cam.get<ecs::CameraDirector>().dolly_points == cd.dolly_points);
    CHECK(cam.get<ecs::CameraDirector>().soft_zone == cd.soft_zone);
    const auto second = ecs::save_scene_json(again, {}); // (the first save has no names: the entity was made in code)
    REQUIRE(second.has_value());
    ecs::World third;
    REQUIRE(ecs::load_scene_json(third, *second).has_value());
    CHECK(ecs::save_scene_json(third, {}).value() == *second);
    CHECK(cam.get<ecs::CameraRig>().lens.focus_entity == "Hero");
    CHECK(cam.get<ecs::CameraDirector>().transition == "inertialize");
}
