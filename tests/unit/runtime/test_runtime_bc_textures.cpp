// BC5 / BC7 DDS materials on the GPU (colour and normal parity with PNG, memory footprint) and the
// MCP "warnings" of broken materials.
#include <catch2/catch_test_macros.hpp>

#include "runtime_internal.hpp"
#include "yunreal/asset/dds.hpp"
#include "yunreal/ecs/scene_codec.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using yr::asset::BcFormat;

constexpr yr::u32 kTex = 256;
constexpr yr::u32 kView = 64;

struct Dir {
    fs::path dir;
    Dir() {
        dir = fs::temp_directory_path() /
              ("yr_bc_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
    }
    ~Dir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void png(const std::string& name, std::array<yr::u8, 4> rgba) const {
        REQUIRE(yr::asset::write_png_rgba8((dir / name).string(), solid(rgba)).has_value());
    }
    void dds(const std::string& name, std::array<yr::u8, 4> rgba, BcFormat format) const {
        const auto bytes = yr::asset::write_dds(yr::asset::compress_bc(solid(rgba), format));
        std::ofstream(dir / name, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    void text(const std::string& name, const std::string& content) const {
        std::ofstream(dir / name, std::ios::binary | std::ios::trunc) << content;
    }
    static yr::asset::ImageRgba8 solid(std::array<yr::u8, 4> rgba) {
        yr::asset::ImageRgba8 img{.width = kTex, .height = kTex, .pixels = {}};
        for (yr::u32 i = 0; i < kTex * kTex; ++i) img.pixels.insert(img.pixels.end(), rgba.begin(), rgba.end());
        return img;
    }
};

std::string material(const std::string& albedo, const std::string& normal) {
    return R"({"version":"1.0","shader":"pbr_deferred","textures":{"albedo":{"path":")" + albedo +
           R"("},"normal":{"path":")" + normal + R"("}}})";
}

constexpr const char* kScene = R"({ "version": "1.0", "entities": [
  { "id": "Cam", "components": { "Transform": { "position": [0, 0, 2.2] },
      "Camera": { "fov_deg": 50.0, "primary": true },
      "PostProcessVolume": { "taa_enabled": false, "auto_exposure_enabled": false } } },
  { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-30, 20, 0] },
      "DirectionalLight": { "intensity_lux": 2000.0 } } },
  { "id": "Box", "components": { "Transform": {},
      "MeshRenderer": { "mesh": "procedural://cube", "material": "png.yun.mat.json" } } } ] })";

yr::runtime::RuntimeConfig gpu_config() {
    return {.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
            .enable_audio = false, .enable_animation = false, .enable_scripts = false, .enable_rt_gi = false,
            .enable_particles = false, .width = kView, .height = kView};
}

std::string call(yr::runtime::EngineRuntime& rt, const char* tool, const std::string& args) {
    const auto result = rt.mcp_registry().invoke(tool, args);
    if (!result) FAIL(tool << ": " << result.error().message);
    return *result;
}

bool has(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

} // namespace

TEST_CASE("BC5 / BC7 DDS materials render like their PNG sources in a quarter of the memory",
          "[runtime][material][bc][gpu]") {
    Dir tmp;
    const std::array<yr::u8, 4> color{200, 90, 40, 255};
    const std::array<yr::u8, 4> normal{200, 100, 229, 255}; // tilted unit normal (BC5 rebuilds Z)
    tmp.png("albedo.png", color);
    tmp.png("normal.png", normal);
    tmp.dds("albedo.dds", color, BcFormat::BC7Srgb);
    tmp.dds("normal.dds", normal, BcFormat::BC5Unorm);
    tmp.dds("normal7.dds", normal, BcFormat::BC7Unorm);
    tmp.text("png.yun.mat.json", material("albedo.png", "normal.png"));
    tmp.text("bc.yun.mat.json", material("albedo.dds", "normal.dds"));
    tmp.text("bc7n.yun.mat.json", material("albedo.dds", "normal7.dds"));
    tmp.text("s.yun.scene.json", kScene);

    struct Frame {
        std::vector<yr::u8> albedo, normal;
        yr::u64 bytes = 0;
    };
    const auto render = [&](const std::string& mat) {
        yr::runtime::EngineRuntime rt;
        if (!rt.initialize(gpu_config())) SKIP("Headless Vulkan runtime unavailable");
        REQUIRE(rt.load_scene_file(tmp.dir / "s.yun.scene.json").has_value());
        (void)call(rt, "asset.apply", R"({"entity_id":"Box","material":")" + mat + "\"}");
        const auto stats = rt.render_frame();
        REQUIRE(stats.has_value());
        rt.rhi_device()->wait_idle();
        const auto albedo = rt.rhi_device()->readback_texture(rt.aov_texture("albedo"));
        const auto nrm = rt.rhi_device()->readback_texture(rt.aov_texture("normal"));
        REQUIRE(albedo.has_value());
        REQUIRE(nrm.has_value());
        CHECK(rt.rhi_device()->validation_error_count() == 0u);
        Frame frame{.albedo = *albedo, .normal = *nrm, .bytes = stats->material_texture_bytes};
        rt.shutdown();
        return frame;
    };
    const Frame png = render("png.yun.mat.json");
    const Frame bc = render("bc.yun.mat.json");
    const Frame bc7n = render("bc7n.yun.mat.json");

    const auto max_diff = [](const std::vector<yr::u8>& a, const std::vector<yr::u8>& b) {
        REQUIRE(a.size() == b.size());
        int worst = 0;
        for (std::size_t i = 0; i < a.size(); ++i) worst = (std::max)(worst, std::abs(a[i] - b[i]));
        return worst;
    };
    CHECK(max_diff(png.albedo, bc.albedo) <= 3);
    CHECK(max_diff(png.albedo, bc7n.albedo) <= 3);
    // The normal AOV is RGBA16F: compare the centre pixel as unit vectors.
    const auto center = [](const std::vector<yr::u8>& bytes) {
        std::array<float, 3> n{};
        const std::size_t at = (kView / 2 * kView + kView / 2) * 8u;
        for (std::size_t c = 0; c < 3; ++c) {
            const unsigned h = bytes[at + c * 2] | (bytes[at + c * 2 + 1] << 8u);
            const unsigned exp = (h >> 10u) & 0x1Fu;
            const float mant = static_cast<float>(h & 0x3FFu) / 1024.0f;
            const float v = exp == 0 ? std::ldexp(mant, -14) : std::ldexp(1.0f + mant, static_cast<int>(exp) - 15);
            n[c] = (h & 0x8000u) ? -v : v;
        }
        const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]); // half-float rounding
        REQUIRE(length > 0.9f);
        for (float& v : n) v /= length;
        return n;
    };
    const auto dot = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };
    const auto n_png = center(png.normal);
    const auto n_bc5 = center(bc.normal);
    const auto n_bc7 = center(bc7n.normal);
    WARN("normals png " << n_png[0] << ' ' << n_png[1] << ' ' << n_png[2] << " | bc5 " << n_bc5[0] << ' '
                        << n_bc5[1] << ' ' << n_bc5[2] << " | bc7 " << n_bc7[0] << ' ' << n_bc7[1] << ' ' << n_bc7[2]);
    CHECK(std::abs(n_png[2] - 1.0f) > 0.1f); // the map really tilts the face normal (+Z)
    CHECK(dot(n_png, n_bc5) > 0.9999f);      // < 0.8 degrees
    CHECK(dot(n_png, n_bc7) > 0.9999f);

    WARN("material texture bytes: RGBA8 " << png.bytes << ", BC " << bc.bytes);
    REQUIRE(bc.bytes > 0);
    CHECK(png.bytes >= bc.bytes * 7 / 2); // 4x per mip; driver alignment of the tail eats a little
}

TEST_CASE("MCP asset tools accept DDS and report broken materials as warnings",
          "[runtime][material][mcp][warnings][gpu]") {
    Dir tmp;
    tmp.png("ok.png", {255, 0, 0, 255});
    tmp.dds("n.dds", {128, 128, 255, 255}, BcFormat::BC5Unorm);
    tmp.dds("c.dds", {255, 128, 0, 255}, BcFormat::BC7Srgb);
    tmp.text("short.dds", "DDS not really");
    tmp.text("png.yun.mat.json", R"({"textures":{"albedo":{"path":"ok.png"}}})");
    tmp.text("s.yun.scene.json", kScene);
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize(gpu_config())) SKIP("Headless Vulkan runtime unavailable");
    REQUIRE(rt.load_scene_file(tmp.dir / "s.yun.scene.json").has_value());

    // A healthy scene reports nothing and keeps its old response shape.
    CHECK_FALSE(has(call(rt, "scene.inspect", "{}"), "warnings"));
    const std::string good = call(rt, "material.write",
                                  R"({"material_path":"new.yun.mat.json","textures":{"albedo":"c.dds","normal":"n.dds"}})");
    CHECK(has(good, R"("warnings":[])"));
    CHECK_FALSE(rt.mcp_registry()
                    .invoke("material.write",
                            R"({"material_path":"new.yun.mat.json","textures":{"albedo":"n.dds"}})")
                    .has_value()); // BC5 has no colour
    CHECK_FALSE(rt.mcp_registry()
                    .invoke("material.write",
                            R"({"material_path":"new.yun.mat.json","textures":{"albedo":"short.dds"}})")
                    .has_value());
    CHECK_FALSE(rt.mcp_registry().invoke("asset.import", R"({"source_path":"short.dds","dest_dir":"in"})").has_value());
    CHECK(has(call(rt, "asset.import", R"({"source_path":"c.dds","dest_dir":"in"})"), R"("kind":"texture")"));

    // Hand-edited (or stale) files: every fallback is named.
    tmp.text("broken.yun.mat.json",
             R"({"textures":{"albedo":{"path":"gone.png"},"normal":{"path":"short.dds"},"emissive":{"path":"n.dds"},"albdo":{"path":"ok.png"}}})");
    const std::string applied = call(rt, "asset.apply", R"({"entity_id":"Box","material":"broken.yun.mat.json"})");
    for (const char* code : {"texture_not_found", "texture_invalid", "texture_format_mismatch", "unknown_texture_slot"}) {
        CHECK(has(applied, code));
    }
    CHECK(has(applied, "gone.png"));
    CHECK(has(applied, R"("entities":["Box"])"));
    const std::string inspected = call(rt, "scene.inspect", "{}");
    CHECK(has(inspected, "texture_not_found"));
    CHECK(has(inspected, "\"entities\""));

    // merge keeps the broken slots, and material.write says so.
    CHECK(has(call(rt, "material.write", R"({"material_path":"broken.yun.mat.json","roughness_factor":0.5})"),
              "texture_not_found"));

    const std::string patched = call(
        rt, "scene.patch",
        R"({"patch":[{"op":"replace","path":"/entities/2/components/MeshRenderer/material","value":"nowhere.yun.mat.json"}]})");
    CHECK(has(patched, "material_not_found"));
    CHECK(yr::ecs::parse_scene_document(patched).has_value()); // still a loadable scene document

    tmp.text("bad.yun.mat.json", "{ not json");
    CHECK(has(call(rt, "asset.apply", R"({"entity_id":"Box","material":"bad.yun.mat.json"})"), "material_parse_error"));

    // A file that only fails when decoded shows up once a frame has tried it.
    tmp.text("corrupt.png", "not a png");
    tmp.text("corrupt.yun.mat.json", R"({"textures":{"albedo":{"path":"corrupt.png"}}})");
    (void)call(rt, "asset.apply", R"({"entity_id":"Box","material":"corrupt.yun.mat.json"})");
    REQUIRE(rt.render_frame().has_value());
    CHECK(has(call(rt, "scene.inspect", "{}"), "texture_load_failed"));

    const std::string mesh = call(
        rt, "scene.patch",
        R"({"patch":[{"op":"replace","path":"/entities/2/components/MeshRenderer/mesh","value":"missing.glb"},{"op":"replace","path":"/entities/2/components/MeshRenderer/material","value":""}]})");
    CHECK(has(mesh, "mesh_load_failed"));
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown();
}
