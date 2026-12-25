// Phase I-4 effects end to end, headless: 0 pixels and no pipeline while off, dissolve / cloak /
// see-through / fluid on meshes, screen reveal, shockwave, transition and hold, every preset, tools.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glaze/glaze.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace fx_test {

struct Preset {
    std::string name;
    std::string target;
    std::string use_for;
};
struct Presets {
    std::vector<Preset> presets;
};
struct Surface {
    yr::ecs::SurfaceFx surface_fx{};
    bool active = false;
    bool animating = false;
    std::string renderer;
    std::string note;
};
struct Surfaces {
    std::vector<Surface> entities;
    unsigned fluid_textures = 0;
    unsigned long long fluid_bytes = 0;
};
struct Screen {
    yr::ecs::ScreenFx screen_fx{};
    bool scene_pass_active = false;
    bool ui_pass_active = false;
    bool has_snapshot = false;
    bool animating = false;
    unsigned shockwaves = 0;
    bool transition_active = false;
    float transition_progress = 0.0f;
    std::string transition_source;
    float hold = 0.0f;
    std::string note;
};

} // namespace fx_test

namespace {

using fx_test::Screen;
using fx_test::Surface;
using Image = std::vector<yr::u8>;

struct TempDir {
    std::filesystem::path dir;
    TempDir() {
        dir = std::filesystem::temp_directory_path() /
              ("yr_fx_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

/// Box in front of a floor and a back wall; Hidden stands behind the wall. `box` = extra components.
std::filesystem::path write_scene(const std::filesystem::path& dir, const std::string& name, const std::string& box = "",
                                  const std::string& extra = "", bool with_box = true) {
    const auto path = dir / (name + ".yun.scene.json");
    std::ofstream out(path, std::ios::binary);
    out << R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1.2, 5] }, "Camera": { "fov_deg": 50.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-45, 30, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": true } } },
    { "id": "Post", "components": { "PostProcessVolume": { "taa_enabled": false } } },
    { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [12, 0.2, 12] },
        "MeshRenderer": { "mesh": "procedural://cube" } } },
    { "id": "Wall", "components": { "Transform": { "position": [0, 2, -3], "scale": [10, 5, 0.3] },
        "MeshRenderer": { "mesh": "procedural://cube" } } },
    { "id": "Hidden", "components": { "Transform": { "position": [1.8, 1, -5] }, "MeshRenderer": { "mesh": "procedural://cube" } } })";
    if (with_box) {
        out << R"(,
    { "id": "Box", "components": { "Transform": { "position": [0, 1, 0], "rotation_euler_deg": [0, 30, 0] },
        "MeshRenderer": { "mesh": "procedural://cube" })"
            << box << " } }";
    }
    out << extra << "\n] }";
    return path;
}

struct Session {
    yr::runtime::EngineRuntime rt;
    bool ok = false;
    explicit Session(const std::filesystem::path& scene) {
        ok = rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                            .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                            .enable_rt_gi = false, .enable_particles = false, .width = 192, .height = 108})
                 .has_value();
        if (ok) REQUIRE(rt.load_scene_file(scene).has_value());
    }
    void frames(int n) {
        for (int i = 0; i < n; ++i) REQUIRE(rt.render_frame().has_value());
    }
    Image read() {
        rt.rhi_device()->wait_idle();
        auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("lit"));
        REQUIRE(rb.has_value());
        return *rb;
    }
    Image shot(int n = 2) {
        frames(n);
        return read();
    }
    template <class T>
    T call(std::string_view tool, std::string_view params) {
        auto r = rt.mcp_registry().invoke(tool, params);
        INFO(tool << " " << params << (r ? "" : r.error().message));
        REQUIRE(r.has_value());
        T out{};
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(out, *r));
        return out;
    }
    bool fails(std::string_view tool, std::string_view params) { return !rt.mcp_registry().invoke(tool, params).has_value(); }
    void step(int n) { REQUIRE(rt.step_simulation(static_cast<yr::u32>(n), 1.0f / 60.0f, 1).has_value()); }
};

/// Share of pixels that changed visibly.
double changed(const Image& a, const Image& b) {
    REQUIRE(a.size() == b.size());
    std::size_t n = 0;
    for (std::size_t i = 0; i < a.size(); i += 4u) {
        n += std::abs(int(a[i]) - int(b[i])) + std::abs(int(a[i + 1u]) - int(b[i + 1u])) + std::abs(int(a[i + 2u]) - int(b[i + 2u])) > 12 ? 1u : 0u;
    }
    return static_cast<double>(n) / static_cast<double>(a.size() / 4u);
}

} // namespace

TEST_CASE("Runtime fx: components that are off cost nothing and change no pixel", "[runtime][fx][gpu]") {
    TempDir tmp;
    Session plain(write_scene(tmp.dir, "plain"));
    if (!plain.ok) SKIP("Headless Vulkan runtime unavailable");
    Session off(write_scene(tmp.dir, "off", R"(, "SurfaceFx": { "dissolve": { "enabled": true, "progress": 0 },
        "fluid": { "source": "fire" } })",
                            R"(, { "id": "Fx", "components": { "ScreenFx": { "reveal": { "enabled": true, "progress": 1 },
        "transition": { "enabled": true } } } })"));
    REQUIRE(off.ok);
    const Image a = plain.shot(4);
    const Image b = off.shot(4);
    CHECK((a == b));
    CHECK(off.rt.rhi_device()->pipeline_create_counters().created == plain.rt.rhi_device()->pipeline_create_counters().created);

    // On and off again returns to the same image.
    off.call<Surface>("surface_fx.set", R"({"entity":"Box","dissolve":{"progress":0.5}})");
    CHECK(changed(off.shot(), a) > 0.005);
    off.call<Surface>("surface_fx.set", R"({"entity":"Box","remove":true})");
    off.call<Screen>("screen_fx.set", R"({"remove":true})");
    plain.frames(4);
    off.frames(2);
    CHECK((off.read() == plain.read()));
    CHECK(off.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime fx: dissolve, cloak and see-through on a mesh", "[runtime][fx][gpu]") {
    TempDir tmp;
    Session s(write_scene(tmp.dir, "mesh"));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    Session empty(write_scene(tmp.dir, "empty", "", "", false));
    REQUIRE(empty.ok);
    const Image intact = s.shot(4);
    const Image gone = empty.shot(4);
    const double box = changed(intact, gone);
    REQUIRE(box > 0.02);

    for (const char* mask : {"noise", "sweep", "radial"}) {
        INFO(mask);
        const std::string head = std::string(R"({"entity":"Box","dissolve":{"enabled":true,"edge_intensity":0,"mask":")") + mask + R"(","progress":)";
        s.call<Surface>("surface_fx.set", head + "0.5}}");
        const Image half = s.shot();
        CHECK(changed(half, intact) > box * 0.1);
        CHECK(changed(half, gone) > box * 0.1);
        s.call<Surface>("surface_fx.set", head + "1}}");
        CHECK(changed(s.shot(), gone) < box * 0.03); // the object and its shadow are gone
        s.call<Surface>("surface_fx.set", head + "0}}");
        CHECK(changed(s.shot(), intact) < box * 0.03);
    }
    // Stealth: fully dissolved, but the cloak still bends the wall behind it.
    // (a sphere: its rim is what shows in front of a plain wall)
    s.rt.world().raw().lookup("Box").get_mut<yr::ecs::MeshRenderer>().mesh = "procedural://uv_sphere";
    s.call<Surface>("surface_fx.set", R"({"entity":"Box","dissolve":{"progress":1,"stealth":1,"stealth_refraction":1}})");
    const Image cloak = s.shot();
    CHECK(changed(cloak, gone) > box * 0.02);
    CHECK(changed(cloak, intact) > box * 0.3);
    s.call<Surface>("surface_fx.set", R"({"entity":"Box","remove":true})");
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);

    // An entity behind the wall appears as a silhouette only with see_through.
    const Image wall = s.shot();
    s.call<Surface>("surface_fx.set", R"({"entity":"Hidden","preset":"xray_silhouette"})");
    CHECK(changed(s.shot(), wall) > 0.003);
    s.call<Surface>("surface_fx.set", R"({"entity":"Hidden","remove":true})");

    // Cutaway: the wall opens in front of Hidden.
    auto r = s.call<Surface>("surface_fx.set", R"({"entity":"Wall","preset":"wall_cutaway"})");
    CHECK_FALSE(r.note.empty()); // no target yet
    CHECK(changed(s.shot(), wall) < 0.002);
    r = s.call<Surface>("surface_fx.set", R"({"entity":"Wall","dissolve":{"target":"Hidden"}})");
    CHECK(r.note.empty());
    CHECK(changed(s.shot(), wall) > 0.01);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime fx: animate_to follows the game clock", "[runtime][fx][gpu]") {
    TempDir tmp;
    Session s(write_scene(tmp.dir, "anim"));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    auto r = s.call<Surface>("surface_fx.set", R"({"entity":"Box","preset":"burn_away","animate_to":1,"duration_s":1})");
    CHECK(r.animating);
    CHECK(r.surface_fx.dissolve.progress == 0.0f);
    s.step(30);
    r = s.call<Surface>("surface_fx.get", R"({"entity":"Box"})");
    CHECK(r.surface_fx.dissolve.progress > 0.4f);
    CHECK(r.surface_fx.dissolve.progress < 0.6f);
    s.step(35);
    r = s.call<Surface>("surface_fx.get", R"({"entity":"Box"})");
    CHECK(r.surface_fx.dissolve.progress == 1.0f);
    CHECK_FALSE(r.animating);
}

TEST_CASE("Runtime fx: fluid texture on a material and as a backdrop", "[runtime][fx][fluid][gpu]") {
    TempDir tmp;
    Session s(write_scene(tmp.dir, "fluid"));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    const Image base = s.shot(4);
    s.call<Surface>("surface_fx.set", R"({"entity":"Box","fluid":{"enabled":true,"resolution":32,"speed":0}})");
    Image img = base;
    for (int i = 0; i < 600 && changed(img, base) < 0.01; ++i) { // the bake runs on a worker thread
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        img = s.shot(1);
    }
    REQUIRE(changed(img, base) > 0.01);
    const auto all = s.call<fx_test::Surfaces>("surface_fx.get", "{}");
    CHECK(all.entities.size() == 1u);
    CHECK(all.fluid_textures == 1u);
    CHECK(all.fluid_bytes > 32u * 32u * 4u * 64u);

    // Colour and playback are live parameters of the same texture.
    s.call<Surface>("surface_fx.set", R"({"entity":"Box","fluid":{"color_a":[1,0.1,0.1],"color_b":[0.3,0,0]}})");
    const Image red = s.shot();
    CHECK(changed(red, img) > 0.01);
    s.call<Surface>("surface_fx.set", R"({"entity":"Box","fluid":{"speed":2}})");
    s.step(20);
    CHECK(changed(s.shot(), red) > 0.003);
    CHECK(s.call<fx_test::Surfaces>("surface_fx.get", "{}").fluid_textures == 1u);
    s.call<Surface>("surface_fx.set", R"({"entity":"Box","remove":true})");

    // The same bake serves the lobby backdrop at once.
    s.call<Screen>("screen_fx.set", R"({"backdrop":{"enabled":true,"resolution":32,"viscosity":0.1,"rect":[0,0,0.5,1]}})");
    const Image lobby = s.shot();
    CHECK(changed(lobby, base) > 0.4);
    CHECK(changed(lobby, base) < 0.51);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime fx: reveal, shockwave, transition and hold on the screen", "[runtime][fx][gpu]") {
    TempDir tmp;
    Session s(write_scene(tmp.dir, "screen"));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    const Image base = s.shot(4);
    s.call<Screen>("screen_fx.set", R"({"reveal":{"enabled":true,"progress":0,"cover_color":[0,1,0]}})");
    Image img = s.shot();
    CHECK((img[0] == 0u && img[1] == 255u && img[2] == 0u));
    s.call<Screen>("screen_fx.set", R"({"reveal":{"cover":"scan"}})");
    CHECK(changed(s.shot(), img) > 0.05);
    CHECK(s.call<Screen>("screen_fx.set", R"({"animate_to":1,"duration_s":0.5})").animating);
    s.step(35);
    auto st = s.call<Screen>("screen_fx.get", "{}");
    CHECK(st.screen_fx.reveal.progress == 1.0f);
    CHECK(changed(s.shot(), base) < 0.01);

    s.call<Screen>("screen_fx.shockwave", R"({"progress":0.4,"strength":1,"radius":0.6})");
    CHECK(changed(s.shot(), base) > 0.01);
    CHECK(s.call<Screen>("screen_fx.shockwave", R"({"clear":true,"position":[0,1,0],"radius":2,"duration_s":0.5})").shockwaves == 1u);
    s.step(10);
    CHECK(changed(s.shot(), base) > 0.002);
    s.step(25);
    CHECK(s.call<Screen>("screen_fx.get", "{}").shockwaves == 0u);

    // Mode change: the old picture stays, then the new one appears.
    s.frames(1); // the image shown last is what gets frozen
    st = s.call<Screen>("screen_fx.transition", R"({"duration_s":0.5})");
    CHECK(st.transition_active);
    CHECK(st.has_snapshot);
    s.rt.world().raw().lookup("Box").get_mut<yr::ecs::Transform>().position[1] = -9.0f;
    const Image frozen = s.shot();
    CHECK(changed(frozen, base) < 0.01);
    s.step(35);
    CHECK_FALSE(s.call<Screen>("screen_fx.get", "{}").transition_active);
    CHECK(changed(s.shot(), base) > 0.02);

    // Hold: charge, then one shockwave at the end.
    const Image calm = s.shot();
    s.call<Screen>("screen_fx.hold", R"({"progress":0.8})");
    s.step(30);
    CHECK(changed(s.shot(), calm) > 0.02);
    CHECK(s.call<Screen>("screen_fx.hold", R"({"progress":1})").shockwaves == 1u);
    CHECK(s.call<Screen>("screen_fx.hold", R"({"progress":1})").shockwaves == 1u); // once per hold
    s.call<Screen>("screen_fx.hold", R"({"progress":0})");
    s.step(120);
    CHECK(changed(s.shot(), calm) < 0.002); // per-frame noise only

    CHECK(s.rt.fx_hold_action().empty());
    s.call<Screen>("screen_fx.set", R"({"transition":{"enabled":true,"hold_action":"warp"}})");
    CHECK(s.rt.fx_hold_action() == "warp");
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime fx: a scene transition is shown with ScreenFx.transition", "[runtime][fx][gpu]") {
    TempDir tmp;
    const std::string look = R"(, { "id": "Fx", "components": { "ScreenFx": { "transition": { "enabled": true, "duration_s": 0.5 } } } })";
    Session s(write_scene(tmp.dir, "from", "", look));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    const auto to = write_scene(tmp.dir, "to", "", "", false); // the new level has no ScreenFx of its own
    const Image before = s.shot(4);
    REQUIRE(s.rt.begin_scene_transition({.scene_path = to.string(), .cover = yr::world_stream::CoverMode::None}).has_value());
    bool shown = false;
    for (int i = 0; i < 400 && s.rt.scene_transition().active; ++i) {
        s.frames(1);
        const auto st = s.call<Screen>("screen_fx.get", "{}");
        if (st.transition_active && !shown) {
            shown = true;
            CHECK(st.transition_source == "scene");
            CHECK(changed(s.read(), before) < 0.02); // first frame of the new level still shows the old picture
        }
    }
    CHECK(shown);
    s.step(40);
    CHECK_FALSE(s.call<Screen>("screen_fx.get", "{}").transition_active);
    CHECK(changed(s.shot(), before) > 0.02);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime fx: the UI layer dissolves without touching the image", "[runtime][fx][gpu]") {
    TempDir tmp;
    Session s(write_scene(tmp.dir, "ui"));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    const Image base = s.shot(4);
    CHECK_FALSE(s.rt.ui_fx_active());
    const auto lit = [&] { return s.rt.aov_texture("lit"); };
    const Image panel(base.size(), 200);
    const auto draw_ui = [&]() -> yr::Result<void> { return s.rt.rhi_device()->upload_texture(lit(), panel); };
    REQUIRE(s.rt.draw_ui_layer(lit(), true, draw_ui).has_value());
    CHECK((s.read() == panel)); // off: exactly what the UI drew

    s.call<Screen>("screen_fx.set", R"({"preset":"ui_dissolve","reveal":{"progress":0}})");
    const Image image = s.shot(); // the 3D image itself has no pass
    CHECK(changed(image, base) < 0.002);
    CHECK_FALSE(s.call<Screen>("screen_fx.get", "{}").scene_pass_active);
    CHECK(s.rt.ui_fx_active());
    REQUIRE(s.rt.draw_ui_layer(lit(), true, draw_ui).has_value());
    CHECK((s.read() == image)); // nothing of the UI is left
    s.call<Screen>("screen_fx.set", R"({"reveal":{"progress":0.5}})");
    s.frames(1);
    REQUIRE(s.rt.draw_ui_layer(lit(), true, draw_ui).has_value());
    const double half = changed(s.read(), base);
    CHECK(half > 0.1);
    CHECK(half < 0.95);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime fx: every preset applies, bad input is refused and changes nothing", "[runtime][fx][mcp]") {
    TempDir tmp;
    Session s(write_scene(tmp.dir, "tools"));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    const auto list = s.call<fx_test::Presets>("fx.presets", "{}");
    CHECK(list.presets.size() >= 15u);
    for (const auto& p : list.presets) {
        INFO(p.name);
        CHECK_FALSE(p.use_for.empty());
        if (p.target == "surface") {
            s.call<Surface>("surface_fx.set", R"({"entity":"Box","preset":")" + p.name + R"(","dissolve":{"progress":0.5}})");
            CHECK(s.fails("screen_fx.set", R"({"preset":")" + p.name + "\"}"));
        } else {
            s.call<Screen>("screen_fx.set", R"({"preset":")" + p.name + "\"}");
        }
        s.frames(1);
    }
    s.call<Surface>("surface_fx.set", R"({"entity":"Box","remove":true})");
    s.call<Surface>("surface_fx.set", R"({"entity":"Box","dissolve":{"progress":0.25}})");
    CHECK(s.fails("surface_fx.set", R"({"entity":"Nobody"})"));
    CHECK(s.fails("surface_fx.set", R"({"entity":"Box","dissolve":{"progres":0.5}})"));
    CHECK(s.fails("surface_fx.set", R"({"entity":"Box","dissolve":{"progress":2}})"));
    CHECK(s.fails("surface_fx.set", R"({"entity":"Box","preset":"nope"})"));
    CHECK(s.fails("surface_fx.set", R"({"entity":"Box","animate_to":7})"));
    CHECK(s.fails("screen_fx.set", R"({"reveal":{"mask":"stripes"}})"));
    CHECK(s.fails("screen_fx.shockwave", R"({"strength":5})"));
    CHECK(s.fails("screen_fx.transition", R"({"duration_s":0})"));
    CHECK(s.fails("screen_fx.hold", R"({"progress":-1})"));
    CHECK(s.call<Surface>("surface_fx.get", R"({"entity":"Box"})").surface_fx.dissolve.progress == 0.25f);
    CHECK(s.call<Surface>("surface_fx.set", R"({"entity":"Cam"})").renderer == "none");
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}
