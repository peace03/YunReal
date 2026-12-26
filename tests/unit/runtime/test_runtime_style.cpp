// Art style presets and the orthographic camera end to end, headless: photoreal is 0 pixels and no
// pipeline, every preset restyles the image, wireframe shows edges, parallel projection, MCP tools.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/render_style.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glaze/glaze.hpp>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace style_test {

struct Style {
    yr::ecs::RenderStyle style{};
    bool active = false;
    unsigned pixel_size = 1;
};
struct Projection {
    std::string camera_entity;
    yr::ecs::Camera camera{};
    std::array<float, 3> position{};
};

} // namespace style_test

namespace {

using style_test::Projection;
using style_test::Style;
using Image = std::vector<yr::u8>;
constexpr yr::u32 kW = 320;
constexpr yr::u32 kH = 180;

struct TempDir {
    std::filesystem::path dir;
    TempDir() {
        dir = std::filesystem::temp_directory_path() /
              ("yr_style_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

/// Two equal boxes, 6 m apart along the view direction, on a floor. `extra` = more entities.
std::filesystem::path write_scene(const std::filesystem::path& dir, const std::string& name, const std::string& extra = "",
                                  bool taa = false) {
    const auto path = dir / (name + ".yun.scene.json");
    std::ofstream out(path, std::ios::binary);
    out << R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1.5, 6] }, "Camera": { "fov_deg": 50.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-45, 30, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": true } } },
    { "id": "Post", "components": { "PostProcessVolume": { "taa_enabled": )"
        << (taa ? "true" : "false") << R"( } } },
    { "id": "Floor", "components": { "Transform": { "position": [0, -0.1, 0], "scale": [14, 0.2, 14] },
        "MeshRenderer": { "mesh": "procedural://cube" } } },
    { "id": "Near", "components": { "Transform": { "position": [-1.5, 1, 2] }, "MeshRenderer": { "mesh": "procedural://cube" } } },
    { "id": "Far", "components": { "Transform": { "position": [1.5, 1, -4] }, "MeshRenderer": { "mesh": "procedural://cube" } } })"
        << extra << "\n] }";
    return path;
}

struct Session {
    yr::runtime::EngineRuntime rt;
    bool ok = false;
    explicit Session(const std::filesystem::path& scene) {
        ok = rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                            .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                            .enable_rt_gi = false, .enable_particles = false, .width = kW, .height = kH})
                 .has_value();
        if (ok) REQUIRE(rt.load_scene_file(scene).has_value());
    }
    Image shot(int n = 3, std::string_view aov = "lit") {
        for (int i = 0; i < n; ++i) REQUIRE(rt.render_frame().has_value());
        rt.rhi_device()->wait_idle();
        auto rb = rt.rhi_device()->readback_texture(rt.aov_texture(aov));
        REQUIRE(rb.has_value());
        return *rb;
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
    void style(const std::string& params) { (void)call<Style>("render.set_style_preset", params); }
};

double changed(const Image& a, const Image& b) {
    REQUIRE(a.size() == b.size());
    std::size_t n = 0;
    for (std::size_t i = 0; i < a.size(); i += 4u) {
        n += std::abs(int(a[i]) - int(b[i])) + std::abs(int(a[i + 1u]) - int(b[i + 1u])) + std::abs(int(a[i + 2u]) - int(b[i + 2u])) > 12 ? 1u : 0u;
    }
    return static_cast<double>(n) / static_cast<double>(a.size() / 4u);
}

std::set<yr::u32> colours(const Image& a) {
    std::set<yr::u32> out;
    for (std::size_t i = 0; i < a.size(); i += 4u) out.insert(yr::u32{a[i]} | yr::u32{a[i + 1u]} << 8u | yr::u32{a[i + 2u]} << 16u);
    return out;
}

} // namespace

TEST_CASE("Runtime style: photoreal costs nothing and changes no pixel", "[runtime][style][gpu]") {
    TempDir tmp;
    Session plain(write_scene(tmp.dir, "plain", "", true));
    if (!plain.ok) SKIP("Headless Vulkan runtime unavailable");
    Session off(write_scene(tmp.dir, "off", R"(, { "id": "Style", "components": { "RenderStyle": { "preset": "photoreal" } } })", true));
    REQUIRE(off.ok);
    CHECK((plain.shot(4) == off.shot(4)));
    CHECK(off.rt.rhi_device()->pipeline_create_counters().created == plain.rt.rhi_device()->pipeline_create_counters().created);
    // On and off again returns to the same image (TAA history never saw the style).
    off.style(R"({"preset":"watercolor"})");
    (void)off.shot(2);
    off.style(R"({"preset":"photoreal"})");
    (void)plain.shot(2);
    CHECK((plain.shot(2) == off.shot(2)));
    // photoreal on a scene without the component adds nothing to it.
    CHECK_FALSE(plain.call<Style>("render.set_style_preset", R"({"preset":"photoreal"})").active);
    CHECK_FALSE(plain.rt.world().raw().lookup("RenderStyle").is_valid());
}

TEST_CASE("Runtime style: every preset restyles the image without validation errors", "[runtime][style][gpu]") {
    TempDir tmp;
    Session s(write_scene(tmp.dir, "presets"));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    Session plain(write_scene(tmp.dir, "plain")); // same frames, no style: exposure adapts over time
    REQUIRE(plain.ok);
    const Image base = s.shot();
    (void)plain.shot();
    std::vector<Image> seen{base};
    for (const std::string preset : {"cel_shading", "retro_3d", "pixel_art", "sketch", "watercolor", "1bit", "wireframe"}) {
        INFO(preset);
        s.style(R"({"preset":")" + preset + R"("})");
        CHECK(s.call<Style>("render.get_style_preset", "{}").active);
        const Image img = s.shot();
        (void)plain.shot();
        for (const Image& other : seen) CHECK(changed(img, other) > 0.03);
        if (preset == "1bit") CHECK(colours(img).size() == 2u);
        if (preset == "pixel_art") CHECK(colours(img).size() < 200u);
        seen.push_back(img);
        s.style(R"({"strength":0})"); // no strength = no pass
        CHECK((s.shot() == plain.shot()));
    }
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime style: big pixels are whole blocks and follow pixel_height", "[runtime][style][gpu]") {
    TempDir tmp;
    Session s(write_scene(tmp.dir, "cells"));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    const Style set = s.call<Style>("render.set_style_preset", R"({"preset":"retro_3d","pixel_height":60})");
    REQUIRE(set.pixel_size == 3u);
    const Image img = s.shot();
    std::size_t broken = 0;
    for (yr::u32 y = 0; y < kH; ++y) {
        for (yr::u32 x = 0; x < kW; ++x) {
            const std::size_t a = (std::size_t{y} * kW + x) * 4u;
            const std::size_t b = (std::size_t{y / 3u * 3u} * kW + x / 3u * 3u) * 4u;
            broken += img[a] != img[b] || img[a + 1u] != img[b + 1u] || img[a + 2u] != img[b + 2u] ? 1u : 0u;
        }
    }
    CHECK(broken == 0u);
}

TEST_CASE("Runtime camera: orthographic keeps sizes, isometric keeps the Transform", "[runtime][style][gpu]") {
    TempDir tmp;
    Session s(write_scene(tmp.dir, "ortho"));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    const Image before = s.shot();
    // Rows a box's front face (normal +z) covers in the column through its centre.
    const auto box_rows = [&](float world_x) {
        const Image normal = s.shot(2, "normal"); // RGBA16F
        const auto x = static_cast<std::size_t>((world_x / (8.0f * 16.0f / 9.0f) + 0.5f) * kW);
        int rows = 0;
        for (std::size_t y = 0; y < kH; ++y) {
            yr::u16 z = 0;
            std::memcpy(&z, normal.data() + (y * kW + x) * 8u + 4u, 2u);
            rows += z > 0x3B00u && z < 0x8000u ? 1 : 0; // half float > 0.875
        }
        return rows;
    };
    s.style(R"({"preset":"photoreal"})");
    (void)s.call<Projection>("camera.set_projection", R"({"mode":"orthographic","ortho_height_m":8})");
    const int near_rows = box_rows(-1.5f);
    const int far_rows = box_rows(1.5f);
    CHECK(near_rows > 15);
    CHECK(std::abs(near_rows - far_rows) <= 1);

    const Projection iso = s.call<Projection>("camera.set_projection", R"({"mode":"isometric","target":"Near","ortho_height_m":10})");
    CHECK(iso.position[1] > 5.0f);
    const Image iso_image = s.shot();
    CHECK(changed(iso_image, before) > 0.2);
    CHECK(s.rt.world().raw().lookup("Cam").get<yr::ecs::Transform>().position == std::array<float, 3>{0.0f, 1.5f, 6.0f});
    for (const char* preset : {"pixel_art", "sketch", "wireframe"}) {
        s.style(std::string(R"({"preset":")") + preset + R"("})");
        CHECK(changed(s.shot(), iso_image) > 0.03);
    }
    s.style(R"({"preset":"photoreal"})");
    (void)s.call<Projection>("camera.set_projection", R"({"mode":"perspective"})");
    CHECK(changed(s.shot(), before) < 0.01);
    // The orthographic shader variants are built once; switching again reuses them.
    const auto built = s.rt.rhi_device()->pipeline_create_counters().created;
    (void)s.call<Projection>("camera.set_projection", R"({"mode":"isometric"})");
    CHECK(changed(s.shot(), before) > 0.2);
    CHECK(s.rt.rhi_device()->pipeline_create_counters().created == built);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Runtime style: tools reject bad input and leave the scene alone", "[runtime][style][gpu]") {
    TempDir tmp;
    Session s(write_scene(tmp.dir, "bad"));
    if (!s.ok) SKIP("Headless Vulkan runtime unavailable");
    CHECK(s.fails("render.set_style_preset", R"({"preset":"oil"})"));
    CHECK(s.fails("render.set_style_preset", R"({"preset":"sketch","outlines":1})"));
    CHECK(s.fails("render.set_style_preset", R"({"preset":"sketch","strength":2})"));
    CHECK_FALSE(s.call<Style>("render.get_style_preset", "{}").active);
    CHECK(s.fails("camera.set_projection", R"({"mode":"fisheye"})"));
    CHECK(s.fails("camera.set_projection", R"({"mode":"isometric","target":"Nobody"})"));
    CHECK(s.fails("camera.set_projection", R"({"camera_entity":"Floor","mode":"isometric"})"));
    CHECK(s.fails("camera.set_projection", R"({"mode":"isometric","pitch_deg":0})"));
    CHECK(s.rt.world().raw().lookup("Cam").get<yr::ecs::Camera>().projection == "perspective");
    // A preset keeps its tuning; another preset starts fresh.
    s.style(R"({"preset":"sketch","outline":0.5})");
    CHECK(s.call<Style>("render.set_style_preset", R"({"strength":0.7})").style.outline == 0.5f);
    CHECK(s.call<Style>("render.set_style_preset", R"({"preset":"cel_shading"})").style.outline == 1.0f);
}

TEST_CASE("Runtime debug view: clay and wireframe leave the final image alone", "[runtime][style][split_view][gpu]") {
    TempDir tmp;
    Session plain(write_scene(tmp.dir, "plain", "", true));
    if (!plain.ok) SKIP("Headless Vulkan runtime unavailable");
    Session s(write_scene(tmp.dir, "view", "", true));
    REQUIRE(s.ok);
    CHECK((s.shot(3) == plain.shot(3)));
    CHECK_FALSE(s.rt.aov_texture("clay").is_valid());
    CHECK(s.rt.rhi_device()->pipeline_create_counters().created == plain.rt.rhi_device()->pipeline_create_counters().created);

    std::vector<Image> views;
    for (const auto& [view, name] : {std::pair{yr::runtime::DebugView::Clay, "clay"}, std::pair{yr::runtime::DebugView::Wireframe, "wireframe"}}) {
        INFO(name);
        s.rt.set_debug_view(view);
        const Image lit = s.shot(3);
        CHECK((lit == plain.shot(3)));
        auto rb = s.rt.rhi_device()->readback_texture(s.rt.aov_texture(name));
        REQUIRE(rb.has_value());
        CHECK(changed(lit, *rb) > 0.3);
        std::size_t opaque = 0;
        for (std::size_t i = 3; i < rb->size(); i += 4u) opaque += (*rb)[i] == 255u ? 1u : 0u;
        CHECK(opaque == rb->size() / 4u);
        views.push_back(std::move(*rb));
    }
    CHECK(changed(views[0], views[1]) > 0.3);
    s.rt.set_debug_view(yr::runtime::DebugView::Off);
    CHECK((s.shot(2) == plain.shot(2)));
    CHECK_FALSE(s.rt.aov_texture("wireframe").is_valid());

    // A capture asks for the views by name without turning the live view on, even over the wireframe style.
    s.style(R"({"preset":"wireframe"})");
    REQUIRE(s.rt.capture_aov({.width = kW, .height = kH, .aovs = {"lit", "clay", "wireframe"}, .output_dir = tmp.dir.string(), .frames = 1}).has_value());
    CHECK(std::filesystem::exists(tmp.dir / "clay.png"));
    CHECK(s.rt.debug_view() == yr::runtime::DebugView::Off);
    CHECK(s.fails("render.set_debug_view", R"({"view":"x"})"));
    CHECK_FALSE(s.fails("render.set_debug_view", R"({"view":"clay"})"));
    CHECK(s.rt.debug_view() == yr::runtime::DebugView::Clay);
    CHECK(s.rt.rhi_device()->validation_error_count() == 0u);
}
