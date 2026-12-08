// Offline E2E of the TRELLIS bridge on the GPU: a high-poly PBR .glb is converted over MCP, bound
// with asset.apply and rendered. It must look like the source, use far fewer triangles and a
// fraction of its texture memory, with no Vulkan validation errors.
#include <catch2/catch_test_macros.hpp>

#include "synthetic_pbr_glb.hpp"
#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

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

constexpr yr::u32 kView = 192;

struct Project {
    fs::path root, scene;
    Project() {
        root = fs::temp_directory_path() /
               ("yr_genrt_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        scene = root / "scenes" / "main.yun.scene.json";
        fs::create_directories(scene.parent_path());
        std::ofstream(scene) << R"({ "version": "1.0", "entities": [
  { "id": "Cam", "components": { "Transform": { "position": [0, 0, 1.8] },
      "Camera": { "fov_deg": 40.0, "primary": true },
      "PostProcessVolume": { "taa_enabled": false, "auto_exposure_enabled": false } } },
  { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-30, 20, 0] },
      "DirectionalLight": { "intensity_lux": 3000.0 } } },
  { "id": "Prop", "components": { "Transform": {},
      "MeshRenderer": { "mesh": "procedural://cube", "lod_enabled": false } } } ] })";
    }
    ~Project() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

struct Frame {
    std::vector<yr::u8> albedo, normal;
    yr::u64 texture_bytes = 0;
    yr::u64 triangles = 0;
    std::string converted;
};

/// `convert`: run asset.convert_generated and bind its mesh + material; else bind the raw .glb.
Frame render(const Project& p, bool convert) {
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_rt_gi = false, .enable_particles = false, .width = kView, .height = kView,
                        .writable_roots = {p.root}})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(p.scene).has_value());
    const auto call = [&](const char* tool, const std::string& args) {
        const auto result = rt.mcp_registry().invoke(tool, args);
        if (!result) FAIL(tool << ": " << result.error().message);
        return *result;
    };
    Frame frame;
    std::string apply = R"({"entity_id":"Prop","mesh":"../raw/orb.glb"})";
    if (convert) {
        frame.converted = call("asset.convert_generated",
                               R"({"source_path":"../raw/orb.glb","dest_dir":"../assets","max_triangles":15000})");
        apply = R"({"entity_id":"Prop","mesh":"../assets/orb.glb","material":"../assets/orb.yun.mat.json"})";
    }
    const std::string applied = call("asset.apply", apply);
    CHECK(applied.find(R"("warnings":[])") != std::string::npos);
    const auto stats = rt.render_frame();
    REQUIRE(stats.has_value());
    rt.rhi_device()->wait_idle();
    const auto albedo = rt.rhi_device()->readback_texture(rt.aov_texture("albedo"));
    const auto normal = rt.rhi_device()->readback_texture(rt.aov_texture("normal"));
    REQUIRE(albedo.has_value());
    REQUIRE(normal.has_value());
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    frame.albedo = *albedo;
    frame.normal = *normal;
    frame.texture_bytes = stats->material_texture_bytes;
    const auto report = rt.profile_frame(1);
    REQUIRE(report.has_value());
    for (const auto& pass : report->passes) {
        if (pass.pass_name.find("gbuffer") != std::string::npos) frame.triangles += pass.triangles;
    }
    rt.shutdown();
    return frame;
}

double mean_abs_diff(const std::vector<yr::u8>& a, const std::vector<yr::u8>& b) {
    REQUIRE(a.size() == b.size());
    double sum = 0.0;
    for (std::size_t i = 0; i < a.size(); ++i) sum += std::abs(a[i] - b[i]);
    return sum / static_cast<double>(a.size());
}

/// Centre pixel of the RGBA16F normal AOV.
std::array<float, 3> centre_normal(const std::vector<yr::u8>& bytes) {
    std::array<float, 3> n{};
    const std::size_t at = (kView / 2 * kView + kView / 2) * 8u;
    for (std::size_t c = 0; c < 3; ++c) {
        const unsigned h = bytes[at + c * 2] | (bytes[at + c * 2 + 1] << 8u);
        const unsigned exp = (h >> 10u) & 0x1Fu;
        const float mant = static_cast<float>(h & 0x3FFu) / 1024.0f;
        const float v = exp == 0 ? std::ldexp(mant, -14) : std::ldexp(1.0f + mant, static_cast<int>(exp) - 15);
        n[c] = (h & 0x8000u) ? -v : v;
    }
    const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    REQUIRE(length > 0.9f);
    for (float& v : n) v /= length;
    return n;
}

} // namespace

TEST_CASE("TRELLIS bridge E2E: converted asset renders like its source with less memory and geometry",
          "[runtime][mcp][generated][gpu][e2e]") {
    Project p;
    // 2 * 300 * 199 = 119,400 triangles with 512 px albedo / normal / metallic-roughness.
    yr::test::synthetic_pbr_glb(p.root, 200, 300, 512).write(p.root / "raw" / "orb.glb");
    const Frame source = render(p, false);
    const Frame converted = render(p, true);

    INFO(converted.converted);
    CHECK(converted.converted.find(R"("budget_met":true)") != std::string::npos);
    CHECK(converted.converted.find("BC7_SRGB") != std::string::npos);
    CHECK(converted.converted.find("BC5_UNORM") != std::string::npos);

    const double albedo_diff = mean_abs_diff(source.albedo, converted.albedo);
    // The camera looks at u = 0.75, v = 0.5 where T = +X, B = +Y, N = +Z, so the world normal must be
    // the tangent-space texel (170, 150, 240) itself. The source .glb has no TANGENT (the runtime
    // then guesses one that ignores the UVs), so the expectation is analytic, not the source frame.
    const std::array<float, 3> texel{170 / 127.5f - 1, 150 / 127.5f - 1, 240 / 127.5f - 1};
    const float length = std::sqrt(texel[0] * texel[0] + texel[1] * texel[1] + texel[2] * texel[2]);
    const auto n = centre_normal(converted.normal);
    const float alignment = (n[0] * texel[0] + n[1] * texel[1] + n[2] * texel[2]) / length;
    WARN("texture bytes RGBA8 " << source.texture_bytes << " -> BC " << converted.texture_bytes << "; triangles "
                                << source.triangles << " -> " << converted.triangles << "; albedo mean abs diff "
                                << albedo_diff << "; centre normal vs expected dot " << alignment);
    REQUIRE(converted.texture_bytes > 0u);
    CHECK(source.texture_bytes >= converted.texture_bytes * 7 / 2);
    CHECK(converted.triangles < source.triangles / 3);
    CHECK(albedo_diff < 2.0);
    CHECK(alignment > 0.999f);
}
