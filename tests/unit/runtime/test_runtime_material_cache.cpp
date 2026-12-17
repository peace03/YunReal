// ECR-G09 F3: `.yun.mat.json` parse cache keyed by path + last_write_time. A second frame reads no
// files; an edited file (new mtime) is picked up on the next frame; layering fields parse.
#include <catch2/catch_test_macros.hpp>

#include "runtime_internal.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

struct TempDir {
    std::filesystem::path dir;
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_runtime_matcache_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_mat(const std::filesystem::path& p, float roughness) {
    std::ofstream(p, std::ios::binary | std::ios::trunc)
        << R"({ "shader": "pbr_deferred", "scalars": { "roughness": )" << roughness
        << R"(, "metallic": 0.0, "moss_amount": 0.6, "wetness": 0.25, "use_occlusion": 1 },
               "vectors": { "base_color": [0.5, 0.5, 0.5, 1.0], "moss_color": [0.1, 0.3, 0.05] } })";
}

} // namespace

TEST_CASE("ECR-G09 F3: material file cache reads once per mtime", "[runtime][material]") {
    using namespace yr::runtime::detail;
    TempDir tmp;
    const auto mat = tmp.dir / "rock.yun.mat.json";
    write_mat(mat, 0.4f);

    advance_material_cache_frame();
    const yr::u64 reads0 = material_file_read_count();
    yr::render::PbrMaterialData m{};
    apply_material_file(tmp.dir, "rock.yun.mat.json", m);
    CHECK(material_file_read_count() == reads0 + 1);
    CHECK(m.roughness_factor == 0.4f);
    CHECK(m.layering.moss_amount == 0.6f);
    CHECK(m.layering.wetness == 0.25f);
    CHECK(m.layering.use_occlusion);
    CHECK(m.layering.moss_color[1] == 0.3f);
    CHECK(m.layering.dust_amount == 0.0f);

    // Same frame (many draws) and following frames: no file reads.
    for (int frame = 0; frame < 3; ++frame) {
        for (int draw = 0; draw < 4; ++draw) {
            yr::render::PbrMaterialData again{};
            apply_material_file(tmp.dir, "rock.yun.mat.json", again);
            CHECK(again.roughness_factor == 0.4f);
        }
        advance_material_cache_frame();
    }
    CHECK(material_file_read_count() == reads0 + 1);

    // Edit with a new mtime: picked up on the next frame.
    write_mat(mat, 0.9f);
    std::filesystem::last_write_time(mat, std::filesystem::last_write_time(mat) + std::chrono::seconds(5));
    advance_material_cache_frame();
    yr::render::PbrMaterialData edited{};
    apply_material_file(tmp.dir, "rock.yun.mat.json", edited);
    CHECK(edited.roughness_factor == 0.9f);
    CHECK(material_file_read_count() == reads0 + 2);

    // Deleted file: no-op, no crash; recreated: read again.
    std::filesystem::remove(mat);
    advance_material_cache_frame();
    yr::render::PbrMaterialData gone{};
    apply_material_file(tmp.dir, "rock.yun.mat.json", gone);
    CHECK(gone.roughness_factor == yr::render::PbrMaterialData{}.roughness_factor);
    write_mat(mat, 0.3f);
    advance_material_cache_frame();
    yr::render::PbrMaterialData back{};
    apply_material_file(tmp.dir, "rock.yun.mat.json", back);
    CHECK(back.roughness_factor == 0.3f);
}

TEST_CASE("2.5-B2: terrain blend and parallax scalars parse from a .yun.mat.json", "[runtime][material]") {
    using namespace yr::runtime::detail;
    TempDir tmp;
    std::ofstream(tmp.dir / "rock_blend.yun.mat.json", std::ios::binary | std::ios::trunc)
        << R"({ "scalars": { "terrain_blend_height_m": 0.35, "terrain_blend_depth": 0.1, "terrain_blend_normal": 0.5,
                             "terrain_blend_up_bias": 0.25, "parallax_depth_m": 0.03, "parallax_steps": 24,
                             "pixel_depth_offset": 1, "height_puddles": 1 } })";
    advance_material_cache_frame();
    yr::render::PbrMaterialData m{};
    m.roughness_factor = 0.7f; // the mesh's own factors stay (scalars only)
    apply_material_file(tmp.dir, "rock_blend.yun.mat.json", m);
    CHECK(m.terrain_blend_height_m == 0.35f);
    CHECK(m.terrain_blend_depth == 0.1f);
    CHECK(m.terrain_blend_normal == 0.5f);
    CHECK(m.terrain_blend_up_bias == 0.25f);
    CHECK(m.parallax_depth_m == 0.03f);
    CHECK(m.parallax_steps == 24.0f);
    CHECK(m.pixel_depth_offset);
    CHECK(m.height_puddles);
    CHECK(m.roughness_factor == 0.7f);
    // Terrain blend alone needs the extended shaders; parallax / puddles only with a height texture.
    CHECK(m.needs_surface_ext());
    m.terrain_blend_height_m = 0.0f;
    CHECK_FALSE(m.needs_surface_ext());
}

TEST_CASE("ECR-G09 F3: rendering a second frame reads no material files", "[runtime][material][gpu]") {
    TempDir tmp;
    write_mat(tmp.dir / "rock.yun.mat.json", 0.5f);
    const auto scene = tmp.dir / "mat.yun.scene.json";
    std::ofstream(scene, std::ios::binary | std::ios::trunc) << R"({ "version": "1.0",
  "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 2, 6] },
        "Camera": { "fov_deg": 60.0, "primary": true } } },
    { "id": "A", "components": { "Transform": { "position": [-1, 0, 0] },
        "MeshRenderer": { "mesh": "procedural://cube", "material": "rock.yun.mat.json", "visible": true } } },
    { "id": "B", "components": { "Transform": { "position": [1, 0, 0] },
        "MeshRenderer": { "mesh": "procedural://cube", "material": "rock.yun.mat.json", "visible": true } } }
  ]
})";
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_rt_gi = false, .enable_particles = false, .width = 64, .height = 64})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    REQUIRE(rt.render_frame().has_value());
    const yr::u64 after_first = yr::runtime::detail::material_file_read_count();
    REQUIRE(rt.render_frame().has_value());
    REQUIRE(rt.render_frame().has_value());
    CHECK(yr::runtime::detail::material_file_read_count() == after_first);
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown();
}
