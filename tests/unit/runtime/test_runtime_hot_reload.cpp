// Phase G2-b: asset hot reload end to end on the GPU, on a copy of the shader tree. Set
// YR_G2B_CAPTURE_DIR to keep the before / after captures.
#include <catch2/catch_test_macros.hpp>

#include "runtime_internal.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/source_path.hpp"
#include "yunreal/hot_reload/hot_reloader.hpp"
#include "yunreal/runtime/engine_runtime.hpp"
#include "yunreal/script/luau_system.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <thread>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

/// Temp project with its own shaders/ as the working directory (the renderers search from there).
struct Project {
    fs::path dir = fs::temp_directory_path() /
                   ("yr_g2b_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path previous = fs::current_path();
    Project() {
        const fs::path repo = yr::source_path(__FILE__).parent_path().parent_path().parent_path().parent_path();
        fs::create_directories(dir);
        fs::copy(repo / "shaders", dir / "shaders", fs::copy_options::recursive);
        fs::current_path(dir);
    }
    ~Project() {
        std::error_code ec;
        fs::current_path(previous, ec);
        fs::remove_all(dir, ec);
    }
    [[nodiscard]] std::string read(const fs::path& rel) const {
        std::ifstream in(dir / rel, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    }
    void write(const fs::path& rel, const std::string& text) const {
        std::ofstream(dir / rel, std::ios::binary | std::ios::trunc) << text;
    }
    void png(const char* name, yr::u8 r, yr::u8 g, yr::u8 b) const {
        yr::asset::ImageRgba8 img{.width = 8, .height = 8, .pixels = {}};
        for (int i = 0; i < 64; ++i) img.pixels.insert(img.pixels.end(), {r, g, b, yr::u8{255}});
        REQUIRE(yr::asset::write_png_rgba8((dir / name).string(), img).has_value());
    }
};

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    const auto at = text.find(from);
    REQUIRE(at != std::string::npos);
    return text.replace(at, from.size(), to);
}

bool pump_until(yr::runtime::EngineRuntime& rt, const std::function<bool()>& done) {
    const auto end = std::chrono::steady_clock::now() + 120s;
    while (std::chrono::steady_clock::now() < end) {
        REQUIRE(rt.render_frame().has_value());
        if (done()) return true;
        std::this_thread::sleep_for(5ms);
    }
    return false;
}

struct Mean {
    double r = 0, g = 0, b = 0;
};

Mean capture(yr::runtime::EngineRuntime& rt, const fs::path& dir, const std::string& name) {
    const fs::path out = dir / name;
    auto files = rt.capture_aov({.width = 640, .height = 360, .aovs = {"lit"}, .output_dir = out.string(), .frames = 8});
    REQUIRE(files.has_value());
    REQUIRE(!files->empty());
    const auto img = yr::asset::load_image_rgba8(files->front());
    REQUIRE(img.has_value());
    if (const char* keep = std::getenv("YR_G2B_CAPTURE_DIR")) {
        fs::create_directories(keep);
        fs::copy_file(files->front(), fs::path(keep) / ("g2b_" + name + ".png"), fs::copy_options::overwrite_existing);
    }
    Mean m;
    for (std::size_t i = 0; i + 3 < img->pixels.size(); i += 4) {
        m.r += img->pixels[i];
        m.g += img->pixels[i + 1];
        m.b += img->pixels[i + 2];
    }
    const double n = static_cast<double>(img->pixels.size() / 4);
    return {m.r / n, m.g / n, m.b / n};
}

double distance(const Mean& a, const Mean& b) {
    return std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b);
}

} // namespace

TEST_CASE("Asset hot reload: shared shader header, textures, materials; errors keep the last good version",
          "[runtime][hot_reload][gpu]") {
    Project project;
    project.png("albedo.png", 200, 200, 200);
    const std::string material =
        R"({"version":"1.0","shader":"pbr_deferred","scalars":{"roughness":0.6,"metallic":0},)"
        R"("textures":{"albedo":{"path":"albedo.png"}}})";
    project.write("m.yun.mat.json", material);
    const fs::path slice = yr::source_path(__FILE__).parent_path().parent_path().parent_path().parent_path() /
                           "samples/skyline42/narrative/skyline42_hostage.yun.narrative.json";
    fs::copy_file(slice, project.dir / "n.yun.narrative.json");
    project.write("s.yun.scene.json", R"({ "version": "1.0", "entities": [
  { "id": "Camera", "components": { "Transform": { "position": [1.6, 1.4, 2.6], "rotation_euler_deg": [-22, 32, 0] },
      "Camera": { "fov_deg": 50, "primary": true } } },
  { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-45, 35, 0] },
      "DirectionalLight": { "intensity_lux": 60000 } } },
  { "id": "Director", "components": { "NarrativeDirector": { "graph": "n.yun.narrative.json" } } },
  { "id": "Floor", "components": { "Transform": { "position": [0, -0.6, 0], "scale": [6, 0.1, 6] },
      "MeshRenderer": { "mesh": "procedural://cube" } } },
  { "id": "Box", "components": { "Transform": {},
      "MeshRenderer": { "mesh": "procedural://cube", "material": "m.yun.mat.json" } } } ] })");

    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_particles = false, .width = 640, .height = 360,
                        .asset_hot_reload_debounce_ms = 60})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(project.dir / "s.yun.scene.json").has_value());
    auto* reloader = rt.hot_reloader();
    REQUIRE(reloader != nullptr);
    REQUIRE(rt.step_simulation(1, 1.0f / 60.0f, 42).has_value()); // loads the narrative graph
    for (int i = 0; i < 40; ++i) REQUIRE(rt.render_frame().has_value()); // registers every asset

    const fs::path out = project.dir / "captures";
    const Mean before = capture(rt, out, "1_before");
    const auto report = [&](const char* what) {
        const auto s = reloader->stats();
        std::cout << std::format("[g2b] {}: {} node(s), build {:.1f} ms, swap {:.1f} ms, latency {:.0f} ms\n", what,
                                 s.last_nodes, s.last_build_ms, s.last_commit_ms, s.last_latency_ms);
    };
    const auto next_reload = [&](const std::function<void()>& edit) {
        const auto n = reloader->stats().reloads;
        edit();
        return pump_until(rt, [&] { return reloader->stats().reloads > n; });
    };
    const auto next_failure = [&](const std::function<void()>& edit) {
        const auto n = reloader->stats().failures;
        edit();
        return pump_until(rt, [&] { return reloader->stats().failures > n; });
    };

    // A header shared by several passes: tint the direct light.
    const fs::path header = "shaders/common/pbr.slang";
    const std::string original = project.read(header);
    const std::string line = "return (kD * albedo / PI + specular) * radiance * NdotL;";
    const std::string tinted =
        replaced(original, line, "return (kD * albedo / PI + specular) * radiance * NdotL * float3(1.0f, 0.25f, 0.25f);");
    REQUIRE(next_reload([&] { project.write(header, tinted); }));
    report("shared shader header");
    const Mean red = capture(rt, out, "2_header_edited");
    CHECK(before.g - red.g > 5.0);
    CHECK(reloader->diagnostics().empty());

    // Syntax error: diagnostic, same pipelines, same picture.
    REQUIRE(next_failure([&] { project.write(header, replaced(tinted, "float distribution_ggx", "float3 oops = ;\nfloat distribution_ggx")); }));
    REQUIRE(reloader->diagnostics().size() == 1);
    std::cout << "[g2b] diagnostic: " << reloader->diagnostics().front().message.substr(0, 300) << '\n';
    CHECK(distance(capture(rt, out, "3_syntax_error"), red) < 1.0);

    // Fixed again: back to the first picture.
    REQUIRE(next_reload([&] { project.write(header, original); }));
    CHECK(reloader->diagnostics().empty());
    CHECK(distance(capture(rt, out, "4_restored"), before) < 1.0);

    // A binding the running pipelines do not declare is refused, not handed to the driver.
    REQUIRE(next_failure([&] {
        project.write(header, "[[vk::binding(29, 3)]] Texture2D<float4> yr_g2b_new;\n" + original);
    }));
    CHECK(reloader->diagnostics().front().message.find("new binding") != std::string::npos);
    REQUIRE(next_reload([&] { project.write(header, original); }));

    // Texture content.
    REQUIRE(next_reload([&] { project.png("albedo.png", 30, 200, 40); }));
    report("texture");
    const Mean green = capture(rt, out, "5_texture");
    CHECK(distance(green, before) > 2.0);

    // Broken material JSON keeps the last good material and reports it.
    REQUIRE(next_failure([&] { project.write("m.yun.mat.json", "{ \"version\": "); }));
    CHECK(distance(capture(rt, out, "6_broken_material"), green) < 1.0);
    REQUIRE(next_reload([&] { project.write("m.yun.mat.json", material + " "); }));
    CHECK(reloader->diagnostics().empty());

    // Dialogue / clue graph.
    const std::string graph = project.read("n.yun.narrative.json");
    REQUIRE(next_failure([&] { project.write("n.yun.narrative.json", "{ broken"); }));
    REQUIRE(next_reload([&] { project.write("n.yun.narrative.json", graph + " "); }));
    REQUIRE(rt.step_simulation(1, 1.0f / 60.0f, 42).has_value());
    CHECK(reloader->diagnostics().empty());

    CHECK(rt.rhi_device()->validation_error_count() == 0);
}

TEST_CASE("Luau syntax check rejects what load would reject", "[runtime][hot_reload]") {
    CHECK(yr::script::LuauSystem::check_syntax("return { update = function() end }", "ok").has_value());
    const auto bad = yr::script::LuauSystem::check_syntax("return { update = function( end }", "bad");
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error().message.find("bad") != std::string::npos);
}
