// `.yun.mat.json` main PBR textures: parsing, fallback and diagnostics, then GPU binding, material
// occlusion in the lighting pass and hot swap by file edit or scene.patch.
#include <catch2/catch_test_macros.hpp>

#include "runtime_internal.hpp"
#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using yr::rhi::TextureHandle;

struct TempDir {
    fs::path dir;
    TempDir() {
        dir = fs::temp_directory_path() /
              ("yr_mattex_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void png(const char* name, std::array<yr::u8, 4> rgba) const {
        yr::asset::ImageRgba8 img{.width = 4, .height = 4, .pixels = {}};
        for (int i = 0; i < 16; ++i) img.pixels.insert(img.pixels.end(), rgba.begin(), rgba.end());
        REQUIRE(yr::asset::write_png_rgba8((dir / name).string(), img).has_value());
    }
    /// Writes m.yun.mat.json with a "textures" object body; each write gets a newer mtime.
    void material(const std::string& textures, const char* file = "m.yun.mat.json", int metallic = 0) {
        const fs::path path = dir / file;
        std::ofstream(path, std::ios::binary | std::ios::trunc)
            << R"({"version":"1.0","shader":"pbr_deferred","scalars":{"roughness":0.8,"metallic":)" << metallic << "},"
            << R"("textures":{)" << textures << "}}";
        fs::last_write_time(path, fs::last_write_time(path) + std::chrono::seconds(5 * ++writes));
    }
    int writes = 0;
};

std::string slot(const char* name, const char* file) {
    return std::string("\"") + name + "\":{\"path\":\"" + file + "\"}";
}

bool diagnosed(const std::string& needle) {
    const auto all = yr::runtime::detail::material_diagnostics();
    return std::ranges::any_of(all, [&](const std::string& s) { return s.find(needle) != std::string::npos; });
}

} // namespace

TEST_CASE("Material PBR slots load with their colour space, fall back and report failures",
          "[runtime][material][pbr_textures]") {
    using namespace yr::runtime::detail;
    TempDir tmp;
    for (const char* f : {"a.png", "n.png", "mr.png", "e.png", "o.png", "bad.png"}) tmp.png(f, {1, 2, 3, 255});
    tmp.material(slot("albedo", "a.png") + "," + slot("normal", "n.png") + "," +
                 slot("metallic_roughness", "mr.png") + "," + slot("emissive", "e.png") + "," +
                 slot("occlusion", "o.png"));

    std::vector<std::pair<std::string, bool>> loads;
    const MaterialTextureLoaderScope scope([&](const fs::path& p, bool srgb, bool /*cutout*/) {
        loads.emplace_back(p.filename().string(), srgb);
        return p.filename() == "bad.png" ? TextureHandle{}
                                         : TextureHandle{static_cast<yr::u32>(loads.size()), 1u};
    });
    advance_material_cache_frame();
    yr::render::PbrMaterialData mat{};
    apply_material_file(tmp.dir, "m.yun.mat.json", mat);
    CHECK(loads == std::vector<std::pair<std::string, bool>>{
                       {"a.png", true}, {"n.png", false}, {"mr.png", false}, {"e.png", true}, {"o.png", false}});
    CHECK(mat.albedo_tex.is_valid());
    CHECK(mat.normal_tex.is_valid());
    CHECK(mat.metallic_roughness_tex.is_valid());
    CHECK(mat.emissive_tex.is_valid());
    CHECK(mat.occlusion_tex.is_valid());
    CHECK(mat.emissive_factor == std::array<yr::f32, 3>{1.0f, 1.0f, 1.0f});

    // Unspecified slots keep what the mesh (glTF) provided.
    const TextureHandle gltf{99u, 1u};
    tmp.material("");
    advance_material_cache_frame();
    yr::render::PbrMaterialData kept{};
    kept.albedo_tex = kept.normal_tex = kept.occlusion_tex = gltf;
    apply_material_file(tmp.dir, "m.yun.mat.json", kept);
    CHECK(kept.albedo_tex == gltf);
    CHECK(kept.normal_tex == gltf);
    CHECK(kept.occlusion_tex == gltf);
    CHECK(kept.emissive_factor == std::array<yr::f32, 3>{0.0f, 0.0f, 0.0f});

    // Missing file, undecodable file and unknown slot: fallback plus a diagnostic.
    tmp.material(slot("albedo", "nowhere.png") + "," + slot("normal", "bad.png") + "," +
                 slot("albdo", "a.png"));
    advance_material_cache_frame();
    yr::render::PbrMaterialData broken{};
    broken.albedo_tex = broken.normal_tex = gltf;
    apply_material_file(tmp.dir, "m.yun.mat.json", broken);
    CHECK(broken.albedo_tex == gltf);
    CHECK(broken.normal_tex == gltf);
    CHECK(diagnosed("nowhere.png"));
    CHECK(diagnosed("bad.png"));
    CHECK(diagnosed("albdo"));
    const auto count = material_diagnostics().size();
    apply_material_file(tmp.dir, "m.yun.mat.json", broken);
    advance_material_cache_frame();
    apply_material_file(tmp.dir, "m.yun.mat.json", broken);
    CHECK(material_diagnostics().size() == count); // once per file version, not per draw
}

TEST_CASE("Material PBR textures reach the G-buffer, occlude and hot swap", "[runtime][material][pbr_textures][gpu]") {
    TempDir tmp;
    tmp.png("red.png", {255, 0, 0, 255});
    tmp.png("green.png", {0, 255, 0, 255});
    tmp.png("tilt.png", {210, 128, 210, 255});
    tmp.png("mr.png", {0, 51, 255, 255}); // roughness 0.2, metallic 1
    tmp.png("glow.png", {0, 0, 255, 255});
    tmp.png("dark.png", {0, 0, 0, 255});
    tmp.material("");
    tmp.material(slot("albedo", "green.png"), "other.yun.mat.json");
    const auto scene = tmp.dir / "s.yun.scene.json";
    std::ofstream(scene, std::ios::binary) << R"({ "version": "1.0", "entities": [
  { "id": "Cam", "components": { "Transform": { "position": [0, 0, 2.2] },
      "Camera": { "fov_deg": 50.0, "primary": true },
      "PostProcessVolume": { "taa_enabled": false, "auto_exposure_enabled": false } } },
  { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-10, 0, 0] },
      "DirectionalLight": { "intensity_lux": 2000.0 } } },
  { "id": "Box", "components": { "Transform": {},
      "MeshRenderer": { "mesh": "procedural://cube", "material": "m.yun.mat.json" } } } ] })";
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_rt_gi = false, .enable_particles = false, .width = 64, .height = 64})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());

    using Px = std::array<int, 4>;
    const auto center = [&](const char* aov) {
        rt.rhi_device()->wait_idle();
        const auto bytes = rt.rhi_device()->readback_texture(rt.aov_texture(aov));
        REQUIRE(bytes.has_value());
        const std::size_t i = (32u * 64u + 32u) * (bytes->size() / (64u * 64u));
        return Px{(*bytes)[i], (*bytes)[i + 1], (*bytes)[i + 2], (*bytes)[i + 3]};
    };
    const auto normal_bytes = [&] {
        rt.rhi_device()->wait_idle();
        return *rt.rhi_device()->readback_texture(rt.aov_texture("normal"));
    };
    const auto render = [&] { REQUIRE(rt.render_frame().has_value()); };

    render();
    const Px base_albedo = center("albedo");
    const Px base_rm = center("roughness_metallic");
    const Px base_lit = center("lit");
    const auto base_normal = normal_bytes();
    CHECK(base_albedo[3] == 255);

    tmp.material(slot("albedo", "red.png"));
    render();
    const Px red = center("albedo");
    CHECK(red[0] > 200);
    CHECK(red[1] < 30);

    tmp.material(slot("normal", "tilt.png"));
    render();
    CHECK(normal_bytes() != base_normal);

    tmp.material(slot("metallic_roughness", "mr.png"), "m.yun.mat.json", 1); // factors multiply the map
    render();
    const Px rm = center("roughness_metallic");
    CHECK(rm[1] < base_rm[1]);
    CHECK(rm[2] > 200);

    tmp.material(slot("emissive", "glow.png"));
    render();
    const Px glow = center("lit");
    CHECK(glow[2] > base_lit[2] + 20);

    tmp.material(slot("occlusion", "dark.png"));
    render();
    const Px occluded = center("lit");
    CHECK(center("albedo")[3] <= 1);
    WARN("occlusion lit rgb " << base_lit[0] << "," << base_lit[1] << "," << base_lit[2] << " -> "
                              << occluded[0] << "," << occluded[1] << "," << occluded[2]);
    CHECK(occluded[0] + occluded[1] + occluded[2] < base_lit[0] + base_lit[1] + base_lit[2]);

    tmp.material("");
    render();
    CHECK(center("albedo") == base_albedo);
    CHECK(center("lit") == base_lit);

    // scene.patch swaps the whole material file without touching the mesh.
    REQUIRE(rt.mcp_registry()
                .invoke("scene.patch",
                        R"({"patch":[{"op":"replace","path":"/entities/2/components/MeshRenderer/material","value":"other.yun.mat.json"}]})")
                .has_value());
    render();
    const Px green = center("albedo");
    CHECK(green[1] > 200);
    CHECK(green[0] < 30);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown();
}

TEST_CASE("Item 191: only the base colour of an alpha-tested material asks for cutout mips",
          "[runtime][material][pbr_textures][hotfix191]") {
    using namespace yr::runtime::detail;
    TempDir tmp;
    for (const char* f : {"a.png", "n.png"}) tmp.png(f, {1, 2, 3, 255});
    tmp.material(slot("albedo", "a.png") + "," + slot("normal", "n.png"));
    std::vector<std::pair<std::string, bool>> loads; // file, cutout
    const MaterialTextureLoaderScope scope([&](const fs::path& p, bool, bool cutout) {
        loads.emplace_back(p.filename().string(), cutout);
        return TextureHandle{static_cast<yr::u32>(loads.size()), 1u};
    });
    advance_material_cache_frame();
    yr::render::PbrMaterialData opaque{};
    apply_material_file(tmp.dir, "m.yun.mat.json", opaque);
    CHECK(loads == std::vector<std::pair<std::string, bool>>{{"a.png", false}, {"n.png", false}});
    loads.clear();
    yr::render::PbrMaterialData masked{};
    masked.alpha_cutoff = 0.5f; // the mesh's own MASK
    apply_material_file(tmp.dir, "m.yun.mat.json", masked);
    CHECK(loads == std::vector<std::pair<std::string, bool>>{{"a.png", true}, {"n.png", false}});
    // Plain and cutout decodes of one image are separate cache entries.
    CHECK(texture_cache_key(tmp.dir / "a.png", true) != texture_cache_key(tmp.dir / "a.png", true, true));
    CHECK(texture_cache_key(tmp.dir / "n.png", false) == texture_cache_key(tmp.dir / "n.png", false, true));
    CHECK(is_cutout_material(0.5f, false));
    CHECK(is_cutout_material(0.0f, true));
    CHECK_FALSE(is_cutout_material(0.0f, false));
}
