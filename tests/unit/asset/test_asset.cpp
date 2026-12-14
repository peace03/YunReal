#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/types.hpp"
#include "test_temp.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace yr;

namespace {

std::string find_repo_file(const std::string& rel_path) {
    std::filesystem::path current = std::filesystem::current_path();
    for (int i = 0; i < 6; ++i) {
        if (std::filesystem::exists(current / rel_path)) {
            return (current / rel_path).lexically_normal().string();
        }
        if (current.has_parent_path() && current.parent_path() != current) {
            current = current.parent_path();
        } else {
            break;
        }
    }
    return rel_path;
}

} // namespace

TEST_CASE("Slang runtime shader compiler", "[asset][slang]") {
    auto compiler_res = yr::asset::create_slang_compiler();
    REQUIRE(compiler_res.has_value());
    auto compiler = std::move(compiler_res.value());
    REQUIRE(compiler != nullptr);

    const std::string shader_path = find_repo_file("shaders/passes/pbr_forward.slang");
    REQUIRE(std::filesystem::exists(shader_path));

    SECTION("Compile vs_main to SPIR-V") {
        yr::asset::ShaderCompileDesc desc{
            .source_path = shader_path,
            .entry_point = "vs_main",
            .target = yr::asset::ShaderTarget::SpirV,
            .debug_info = true,
        };

        auto res = compiler->compile(desc);
        REQUIRE(res.has_value());

        const auto& compiled = res.value();
        REQUIRE(compiled.bytecode.size() >= 4);

        // Verify SPIR-V magic number 0x07230203 (little-endian bytes: 0x03, 0x02, 0x23, 0x07)
        REQUIRE(compiled.bytecode[0] == 0x03);
        REQUIRE(compiled.bytecode[1] == 0x02);
        REQUIRE(compiled.bytecode[2] == 0x23);
        REQUIRE(compiled.bytecode[3] == 0x07);

        const u32 magic = *reinterpret_cast<const u32*>(compiled.bytecode.data());
        REQUIRE(magic == 0x07230203u);

        REQUIRE(!compiled.bindings.empty());
    }

    SECTION("Compile fs_main to SPIR-V") {
        yr::asset::ShaderCompileDesc desc{
            .source_path = shader_path,
            .entry_point = "fs_main",
            .target = yr::asset::ShaderTarget::SpirV,
            .debug_info = true,
        };

        auto res = compiler->compile(desc);
        REQUIRE(res.has_value());

        const auto& compiled = res.value();
        REQUIRE(compiled.bytecode.size() >= 4);

        const u32 magic = *reinterpret_cast<const u32*>(compiled.bytecode.data());
        REQUIRE(magic == 0x07230203u);

        REQUIRE(!compiled.bindings.empty());
    }

    SECTION("Shader compilation failure returns CompilationError with diagnostic detail") {
        const auto temp_bad_shader = yr::test::unique_temp_path("yr_bad_shader_test.slang");
        {
            std::ofstream out(temp_bad_shader);
            out << "invalid slang syntax $$$ %%% ;;\n";
        }

        yr::asset::ShaderCompileDesc desc{
            .source_path = temp_bad_shader.string(),
            .entry_point = "main",
            .target = yr::asset::ShaderTarget::SpirV,
        };

        auto res = compiler->compile(desc);
        REQUIRE(!res.has_value());
        CHECK(res.error().code == yr::ErrorCode::CompilationError);
        CHECK(!res.error().detail.empty());

        std::filesystem::remove(temp_bad_shader);
    }

    SECTION("Missing shader source returns NotFound") {
        yr::asset::ShaderCompileDesc desc{
            .source_path = "non_existent_path_to_shader_file.slang",
            .entry_point = "main",
        };

        auto res = compiler->compile(desc);
        REQUIRE(!res.has_value());
        CHECK(res.error().code == yr::ErrorCode::NotFound);
    }
}

TEST_CASE("Procedural mesh generation and meshoptimizer pipeline", "[asset][mesh]") {
    SECTION("Procedural cube") {
        const auto cube = yr::asset::create_procedural_cube(1.0f);
        REQUIRE(cube.name == "procedural_cube");
        REQUIRE(cube.vertices.size() > 0);
        REQUIRE(cube.indices.size() > 0);
        REQUIRE(!cube.meshlets.empty());

        for (const auto& meshlet : cube.meshlets) {
            REQUIRE(meshlet.vertex_count > 0);
            REQUIRE(meshlet.triangle_count > 0);
            REQUIRE(meshlet.bounding_sphere[3] > 0.0f);
        }
    }

    SECTION("Procedural UV sphere") {
        const auto sphere = yr::asset::create_procedural_uv_sphere(0.5f, 16, 16);
        REQUIRE(sphere.name == "procedural_uv_sphere");
        REQUIRE(sphere.vertices.size() > 0);
        REQUIRE(sphere.indices.size() > 0);
        REQUIRE(!sphere.meshlets.empty());

        for (const auto& meshlet : sphere.meshlets) {
            REQUIRE(meshlet.vertex_count > 0);
            REQUIRE(meshlet.triangle_count > 0);
            REQUIRE(meshlet.bounding_sphere[3] > 0.0f);
        }
    }
}

TEST_CASE("Image I/O stb pipeline", "[asset][image]") {
    const auto temp_png = yr::test::unique_temp_path("yr_test_image_io.png");
    const auto temp_hdr = yr::test::unique_temp_path("yr_test_image_io.hdr");

    SECTION("PNG write and load round-trip") {
        yr::asset::ImageRgba8 original{
            .width = 4,
            .height = 4,
            .pixels = std::vector<u8>(4 * 4 * 4),
        };
        for (size_t i = 0; i < original.pixels.size(); ++i) {
            original.pixels[i] = static_cast<u8>((i * 17) % 256);
        }

        auto write_res = yr::asset::write_png_rgba8(temp_png.string(), original);
        REQUIRE(write_res.has_value());

        auto load_res = yr::asset::load_image_rgba8(temp_png.string());
        REQUIRE(load_res.has_value());
        REQUIRE(load_res->width == original.width);
        REQUIRE(load_res->height == original.height);
        REQUIRE(load_res->pixels == original.pixels);

        std::filesystem::remove(temp_png);
    }

    SECTION("HDR write") {
        std::vector<f32> hdr_pixels(2 * 2 * 4, 1.5f);
        auto write_res = yr::asset::write_hdr_rgba32f(temp_hdr.string(), 2, 2, hdr_pixels);
        REQUIRE(write_res.has_value());
        REQUIRE(std::filesystem::exists(temp_hdr));

        std::filesystem::remove(temp_hdr);
    }

    SECTION("Load missing image returns NotFound") {
        auto load_res = yr::asset::load_image_rgba8("non_existent_image_12345.png");
        REQUIRE(!load_res.has_value());
        CHECK(load_res.error().code == yr::ErrorCode::NotFound);
    }
}

TEST_CASE("glTF 2.0 scene loading with fastgltf", "[asset][gltf]") {
    SECTION("Load minimal valid glTF with base64 buffer") {
        const std::string minimal_gltf = R"({
  "asset": { "version": "2.0" },
  "buffers": [
    {
      "byteLength": 44,
      "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIAAAA="
    }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 6 }
  ],
  "accessors": [
    {
      "bufferView": 0,
      "byteOffset": 0,
      "componentType": 5126,
      "count": 3,
      "type": "VEC3",
      "min": [0.0, 0.0, 0.0],
      "max": [1.0, 1.0, 0.0]
    },
    {
      "bufferView": 1,
      "byteOffset": 0,
      "componentType": 5123,
      "count": 3,
      "type": "SCALAR"
    }
  ],
  "materials": [
    {
      "name": "test_material",
      "pbrMetallicRoughness": {
        "baseColorFactor": [1.0, 0.5, 0.25, 1.0],
        "metallicFactor": 0.8,
        "roughnessFactor": 0.2
      }
    }
  ],
  "meshes": [
    {
      "name": "triangle_mesh",
      "primitives": [
        {
          "attributes": { "POSITION": 0 },
          "indices": 1,
          "material": 0
        }
      ]
    }
  ]
})";

        const auto temp_gltf = yr::test::unique_temp_path("yr_minimal_test.gltf");
        {
            std::ofstream out(temp_gltf);
            out << minimal_gltf;
        }

        auto scene_res = yr::asset::load_gltf_scene(temp_gltf.string());
        REQUIRE(scene_res.has_value());

        const auto& scene = scene_res.value();
        REQUIRE(scene.materials.size() == 1);
        CHECK(scene.materials[0].name == "test_material");
        CHECK(scene.materials[0].metallic_factor == 0.8f);
        CHECK(scene.materials[0].roughness_factor == 0.2f);
        CHECK(scene.materials[0].base_color_factor[0] == 1.0f);
        CHECK(scene.materials[0].base_color_factor[1] == 0.5f);

        REQUIRE(scene.meshes.size() == 1);
        CHECK(scene.meshes[0].name == "triangle_mesh");
        CHECK(scene.meshes[0].vertices.size() == 3);
        CHECK(scene.meshes[0].indices.size() == 3);
        CHECK(!scene.meshes[0].meshlets.empty());

        std::filesystem::remove(temp_gltf);
    }

    SECTION("Missing glTF file returns NotFound") {
        auto res = yr::asset::load_gltf_scene("non_existent_file_for_gltf_test.gltf");
        REQUIRE(!res.has_value());
        CHECK(res.error().code == yr::ErrorCode::NotFound);
    }
}

TEST_CASE("Asset hardening: Slang multi-define, non-triangle glTF, and meshoptimizer validation",
          "[asset][regression]") {
    SECTION("Slang compiles cleanly with many preprocessor defines") {
        const std::string shader_path = find_repo_file("shaders/passes/pbr_forward.slang");
        REQUIRE(std::filesystem::exists(shader_path));

        auto compiler_res = yr::asset::create_slang_compiler();
        REQUIRE(compiler_res.has_value());

        std::vector<std::string> many_defines;
        for (int i = 0; i < 12; ++i) {
            many_defines.push_back("YR_TEST_DEF_" + std::to_string(i) + "=" + std::to_string(i + 1));
        }

        auto comp_res = (*compiler_res)->compile({
            .source_path = shader_path,
            .entry_point = "vs_main",
            .target = yr::asset::ShaderTarget::SpirV,
            .defines = std::move(many_defines),
        });
        REQUIRE(comp_res.has_value());
        REQUIRE(!comp_res->bytecode.empty());
        REQUIRE(!comp_res->bindings.empty());
    }

    SECTION("Non-triangle glTF primitive mode is rejected") {
        const std::string lines_gltf = R"({
  "asset": { "version": "2.0" },
  "buffers": [
    {
      "byteLength": 32,
      "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8="
    }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 24 },
    { "buffer": 0, "byteOffset": 24, "byteLength": 4 }
  ],
  "accessors": [
    {
      "bufferView": 0,
      "byteOffset": 0,
      "componentType": 5126,
      "count": 2,
      "type": "VEC3",
      "min": [0.0, 0.0, 0.0],
      "max": [1.0, 1.0, 0.0]
    },
    {
      "bufferView": 1,
      "byteOffset": 0,
      "componentType": 5123,
      "count": 2,
      "type": "SCALAR"
    }
  ],
  "meshes": [
    {
      "name": "line_mesh",
      "primitives": [
        {
          "attributes": { "POSITION": 0 },
          "indices": 1,
          "mode": 1
        }
      ]
    }
  ]
})";
        const auto temp_gltf = yr::test::unique_temp_path("yr_lines_reject_test.gltf");
        {
            std::ofstream out(temp_gltf);
            out << lines_gltf;
        }
        auto res = yr::asset::load_gltf_scene(temp_gltf.string());
        std::filesystem::remove(temp_gltf);
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error().code == yr::ErrorCode::InvalidArgument);
    }

    SECTION("optimize_and_build_meshlets rejects invalid index counts and OOB indices") {
        yr::asset::MeshAsset non_tri;
        non_tri.vertices.resize(3);
        non_tri.indices = {0, 1};
        auto r1 = yr::asset::optimize_and_build_meshlets(non_tri);
        REQUIRE_FALSE(r1.has_value());
        CHECK(r1.error().code == yr::ErrorCode::InvalidArgument);

        yr::asset::MeshAsset oob_mesh;
        oob_mesh.vertices.resize(3);
        oob_mesh.indices = {0, 1, 99};
        auto r2 = yr::asset::optimize_and_build_meshlets(oob_mesh);
        REQUIRE_FALSE(r2.has_value());
        CHECK(r2.error().code == yr::ErrorCode::InvalidArgument);
    }
}

TEST_CASE("glTF primitives keep per-material index ranges, alpha mask and texture URIs",
          "[asset][gltf][submesh]") {
    // Two primitives (same triangle data) with different materials; the second is alpha-masked
    // and textured. Mesh optimization must not move triangles across the primitive boundary.
    const std::string gltf = R"({
  "asset": { "version": "2.0" },
  "buffers": [{ "byteLength": 44,
    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIAAAA=" }],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 6 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [0.0, 0.0, 0.0], "max": [1.0, 1.0, 0.0] },
    { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" }
  ],
  "images": [{ "uri": "leaf.png" }],
  "textures": [{ "source": 0 }],
  "materials": [
    { "name": "stone" },
    { "name": "leaf", "alphaMode": "MASK", "alphaCutoff": 0.3,
      "pbrMetallicRoughness": { "baseColorTexture": { "index": 0 } } }
  ],
  "meshes": [{ "primitives": [
    { "attributes": { "POSITION": 0 }, "indices": 1, "material": 0 },
    { "attributes": { "POSITION": 0 }, "indices": 1, "material": 1 }
  ] }]
})";
    const auto path = yr::test::unique_temp_path("yr_submesh_test.gltf");
    {
        std::ofstream out(path);
        out << gltf;
    }
    auto scene = yr::asset::load_gltf_scene(path.string());
    std::filesystem::remove(path);
    REQUIRE(scene.has_value());
    REQUIRE(scene->meshes.size() == 1);
    const auto& mesh = scene->meshes[0];
    REQUIRE(mesh.submeshes.size() == 2);
    CHECK(mesh.submeshes[0].first_index == 0u);
    CHECK(mesh.submeshes[0].index_count == 3u);
    CHECK(mesh.submeshes[0].material_index == 0);
    CHECK(mesh.submeshes[1].first_index == 3u);
    CHECK(mesh.submeshes[1].index_count == 3u);
    CHECK(mesh.submeshes[1].material_index == 1);
    REQUIRE(mesh.indices.size() == 6u);

    REQUIRE(scene->materials.size() == 2);
    CHECK(scene->materials[0].alpha_cutoff == 0.0f);
    CHECK(scene->materials[1].alpha_cutoff == Catch::Approx(0.3f));
    CHECK(scene->materials[1].base_color_texture == "leaf.png");
}

TEST_CASE("Mip chain generation halves to 1x1 and averages sRGB in linear space",
          "[asset][image][mips]") {
    // 2x2 checker of black and white: the linear average is 0.5, i.e. sRGB ~188, not 128.
    yr::asset::ImageRgba8 base{.width = 2, .height = 2, .pixels = {
        0, 0, 0, 255,   255, 255, 255, 255,
        255, 255, 255, 255,   0, 0, 0, 255}};
    const auto srgb = yr::asset::generate_mip_chain(base, true);
    REQUIRE(srgb.size() == 2u);
    CHECK(srgb[1].width == 1u);
    CHECK(srgb[1].height == 1u);
    CHECK(static_cast<int>(srgb[1].pixels[0]) == Catch::Approx(188).margin(1));
    CHECK(srgb[1].pixels[3] == 255);
    const auto linear = yr::asset::generate_mip_chain(base, false);
    CHECK(static_cast<int>(linear[1].pixels[0]) == Catch::Approx(128).margin(1));

    yr::asset::ImageRgba8 wide{.width = 5, .height = 3, .pixels = std::vector<yr::u8>(5 * 3 * 4, 200)};
    const auto chain = yr::asset::generate_mip_chain(wide, true);
    REQUIRE(chain.size() == 3u); // 5x3 -> 2x1 -> 1x1
    CHECK(chain[1].width == 2u);
    CHECK(chain[1].height == 1u);
    CHECK(chain[2].pixels[0] == 200);
}

TEST_CASE("glTF node placements become per-mesh instances sharing vertex data",
          "[asset][gltf][nodes]") {
    const std::string gltf = R"({
  "asset": { "version": "2.0" },
  "buffers": [{ "byteLength": 44,
    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIAAAA=" }],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 6 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [0.0, 0.0, 0.0], "max": [1.0, 1.0, 0.0] },
    { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" }
  ],
  "meshes": [
    { "primitives": [{ "attributes": { "POSITION": 0 }, "indices": 1 }] },
    { "primitives": [{ "attributes": { "POSITION": 0 }, "indices": 1 }] }
  ],
  "nodes": [
    { "mesh": 0, "scale": [2.0, 2.0, 2.0], "translation": [10.0, 0.0, 0.0] },
    { "mesh": 1, "translation": [5.0, 0.0, 0.0], "children": [2] },
    { "mesh": 1, "translation": [0.0, 7.0, 0.0] }
  ],
  "scenes": [{ "nodes": [0, 1] }]
})";
    const auto path = yr::test::unique_temp_path("yr_nodes_test.gltf");
    {
        std::ofstream out(path);
        out << gltf;
    }
    auto scene = yr::asset::load_gltf_scene(path.string());
    std::filesystem::remove(path);
    REQUIRE(scene.has_value());
    REQUIRE(scene->meshes.size() == 2);

    // Vertices stay in local space (unit triangle); placement lives in the instances.
    for (const auto& m : scene->meshes) {
        float max_x = -1e9f;
        for (const auto& v : m.vertices) max_x = std::max(max_x, v.position[0]);
        CHECK(max_x == Catch::Approx(1.0f));
    }

    // node 0 -> mesh 0; node 1 and its child node 2 -> mesh 1 (two instances of one mesh).
    REQUIRE(scene->instances.size() == 3);
    const auto& i0 = scene->instances[0];
    CHECK(i0.mesh_index == 0u);
    CHECK(i0.world[0] == Catch::Approx(2.0f));   // scale x
    CHECK(i0.world[12] == Catch::Approx(10.0f)); // translation x
    const auto& i1 = scene->instances[1];
    CHECK(i1.mesh_index == 1u);
    CHECK(i1.world[12] == Catch::Approx(5.0f));
    const auto& i2 = scene->instances[2];
    CHECK(i2.mesh_index == 1u);
    CHECK(i2.world[12] == Catch::Approx(5.0f));  // parent translation composes
    CHECK(i2.world[13] == Catch::Approx(7.0f));
}

TEST_CASE("glTF without a scene graph gets one identity instance per mesh", "[asset][gltf][nodes]") {
    // The minimal triangle file used elsewhere has meshes but no nodes/scenes.
    const std::string gltf = R"({
  "asset": { "version": "2.0" },
  "buffers": [{ "byteLength": 44,
    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAABAAIAAAA=" }],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 6 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [0.0, 0.0, 0.0], "max": [1.0, 1.0, 0.0] },
    { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" }
  ],
  "meshes": [{ "primitives": [{ "attributes": { "POSITION": 0 }, "indices": 1 }] }]
})";
    const auto path = yr::test::unique_temp_path("yr_no_nodes_test.gltf");
    {
        std::ofstream out(path);
        out << gltf;
    }
    auto scene = yr::asset::load_gltf_scene(path.string());
    std::filesystem::remove(path);
    REQUIRE(scene.has_value());
    REQUIRE(scene->instances.size() == 1);
    CHECK(scene->instances[0].mesh_index == 0u);
    CHECK(scene->instances[0].world[0] == 1.0f);
    CHECK(scene->instances[0].world[12] == 0.0f);
}

TEST_CASE("glTF HDR emissive strength, BLEND, transmission, IOR and volume reach MaterialAsset",
          "[asset][gltf][material]") {
    const std::string gltf = R"({
  "asset": { "version": "2.0" },
  "extensionsUsed": ["KHR_materials_emissive_strength", "KHR_materials_transmission",
                     "KHR_materials_ior", "KHR_materials_volume"],
  "materials": [
    { "name": "neon", "emissiveFactor": [0.0, 0.5, 1.0],
      "extensions": { "KHR_materials_emissive_strength": { "emissiveStrength": 10.0 } } },
    { "name": "glass",
      "extensions": { "KHR_materials_transmission": { "transmissionFactor": 0.95 },
                      "KHR_materials_ior": { "ior": 1.33 },
                      "KHR_materials_volume": { "thicknessFactor": 0.1, "attenuationDistance": 2.5 } } },
    { "name": "smoke", "alphaMode": "BLEND", "pbrMetallicRoughness": { "baseColorFactor": [0.2, 0.2, 0.2, 0.4] } },
    { "name": "stone", "pbrMetallicRoughness": { "baseColorFactor": [0.5, 0.5, 0.5, 0.3] } }
  ]
})";
    const auto path = yr::test::unique_temp_path("yr_material_ext_test.gltf");
    {
        std::ofstream out(path);
        out << gltf;
    }
    auto scene = yr::asset::load_gltf_scene(path.string());
    std::filesystem::remove(path);
    REQUIRE(scene.has_value());
    REQUIRE(scene->materials.size() == 4);

    const auto& neon = scene->materials[0];
    CHECK(neon.emissive_factor[0] == Catch::Approx(0.0f));
    CHECK(neon.emissive_factor[1] == Catch::Approx(5.0f));
    CHECK(neon.emissive_factor[2] == Catch::Approx(10.0f));
    CHECK_FALSE(neon.transparent);

    const auto& glass = scene->materials[1];
    CHECK(glass.transparent);
    CHECK(glass.transmission == Catch::Approx(0.95f));
    CHECK(glass.ior == Catch::Approx(1.33f));
    CHECK(glass.absorption_distance == Catch::Approx(2.5f));

    const auto& smoke = scene->materials[2];
    CHECK(smoke.transparent);
    CHECK(smoke.transmission == 0.0f);
    CHECK(smoke.base_color_factor[3] == Catch::Approx(0.4f));
    CHECK(smoke.ior == Catch::Approx(1.5f));

    // OPAQUE ignores alpha, so it must not turn into a transparent surface downstream.
    const auto& stone = scene->materials[3];
    CHECK_FALSE(stone.transparent);
    CHECK(stone.base_color_factor[3] == 1.0f);
    CHECK(stone.absorption_distance == Catch::Approx(4.0f));
}

namespace {

void append_u32(std::vector<u8>& out, u32 v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<u8>((v >> (8 * i)) & 0xFFu));
}

/// Minimal GLB: one triangle + a PNG stored in the BIN chunk through a bufferView.
std::vector<u8> make_glb_with_embedded_png(const std::vector<u8>& png) {
    std::vector<u8> bin(36, 0); // 3 x VEC3 float positions
    const float positions[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    std::memcpy(bin.data(), positions, sizeof(positions));
    bin.insert(bin.end(), png.begin(), png.end());
    const std::size_t bin_len = bin.size();
    while (bin.size() % 4u != 0u) bin.push_back(0);

    std::string json = R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":)" +
                       std::to_string(bin_len) +
                       R"(}],"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36},)"
                       R"({"buffer":0,"byteOffset":36,"byteLength":)" +
                       std::to_string(png.size()) +
                       R"(}],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",)"
                       R"("min":[0,0,0],"max":[1,1,0]}],)"
                       R"("images":[{"bufferView":1,"mimeType":"image/png"}],"textures":[{"source":0}],)"
                       R"("materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}},)"
                       R"("emissiveTexture":{"index":0},"doubleSided":true},{"name":"single"}],)"
                       R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0}]}],)"
                       R"("nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}],"scene":0})";
    while (json.size() % 4u != 0u) json.push_back(' ');

    std::vector<u8> glb;
    append_u32(glb, 0x46546C67u); // "glTF"
    append_u32(glb, 2u);
    append_u32(glb, static_cast<u32>(12u + 8u + json.size() + 8u + bin.size()));
    append_u32(glb, static_cast<u32>(json.size()));
    append_u32(glb, 0x4E4F534Au); // JSON
    glb.insert(glb.end(), json.begin(), json.end());
    append_u32(glb, static_cast<u32>(bin.size()));
    append_u32(glb, 0x004E4942u); // BIN
    glb.insert(glb.end(), bin.begin(), bin.end());
    return glb;
}

std::vector<u8> read_file_bytes(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace

TEST_CASE("GLB bufferView images become embedded images with glb:// texture keys",
          "[asset][gltf][glb]") {
    const yr::asset::ImageRgba8 src{.width = 2, .height = 2, .pixels = {
        255, 0, 0, 255,   0, 255, 0, 255,
        0, 0, 255, 255,   10, 20, 30, 255}};
    const auto png_path = yr::test::unique_temp_path("yr_glb_embedded_src.png");
    REQUIRE(yr::asset::write_png_rgba8(png_path.string(), src).has_value());
    const std::vector<u8> png = read_file_bytes(png_path);
    REQUIRE(png.size() > 8u);

    const auto glb_path = yr::test::unique_temp_path("yr_embedded_image_test.glb");
    {
        const auto glb = make_glb_with_embedded_png(png);
        std::ofstream out(glb_path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(glb.data()), static_cast<std::streamsize>(glb.size()));
    }
    auto scene = yr::asset::load_gltf_scene(glb_path.string());
    REQUIRE(scene.has_value());

    // Two slots reference the same image: one embedded copy, one shared virtual key.
    REQUIRE(scene->embedded_images.size() == 1u);
    const auto& embedded = scene->embedded_images.front();
    CHECK(embedded.name == "glb://" + glb_path.string() + "#image/0");
    CHECK(embedded.bytes == png);
    REQUIRE(scene->materials.size() == 2u);
    CHECK(scene->materials[0].base_color_texture == embedded.name);
    CHECK(scene->materials[0].emissive_texture == embedded.name);
    CHECK(scene->materials[0].double_sided);
    CHECK_FALSE(scene->materials[1].double_sided); // glTF default doubleSided = false

    auto decoded = yr::asset::load_image_rgba8_from_memory(embedded.bytes);
    REQUIRE(decoded.has_value());
    CHECK(decoded->width == 2u);
    CHECK(decoded->height == 2u);
    CHECK(decoded->pixels == src.pixels);

    CHECK_FALSE(yr::asset::load_image_rgba8_from_memory({}).has_value());
}

TEST_CASE("glTF primitives whose normals contradict the winding are flagged", "[asset][gltf]") {
    // One +Z triangle with +Z normals, indexed CCW (consistent), CW (inverted) and without normals.
    std::vector<u8> bin(84, 0);
    const float data[18] = {0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    const u32 ccw_cw[3] = {0x00020100u, 0x00010200u, 0u}; // u8 indices {0,1,2} and {0,2,1}
    std::memcpy(bin.data(), data, sizeof(data));
    std::memcpy(bin.data() + 72, ccw_cw, sizeof(ccw_cw));
    const auto dir = yr::test::unique_temp_dir("yr_winding_test");
    {
        std::ofstream out(dir / "yr_winding_test.bin", std::ios::binary);
        out.write(reinterpret_cast<const char*>(bin.data()), static_cast<std::streamsize>(bin.size()));
        std::ofstream json(dir / "yr_winding_test.gltf", std::ios::binary);
        json << R"({"asset":{"version":"2.0"},"buffers":[{"uri":"yr_winding_test.bin","byteLength":84}],)"
             << R"("bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":36},)"
             << R"({"buffer":0,"byteOffset":72,"byteLength":3},{"buffer":0,"byteOffset":76,"byteLength":3}],)"
             << R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},)"
             << R"({"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},)"
             << R"({"bufferView":2,"componentType":5121,"count":3,"type":"SCALAR"},)"
             << R"({"bufferView":3,"componentType":5121,"count":3,"type":"SCALAR"}],)"
             << R"("meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1},"indices":2},)"
             << R"({"attributes":{"POSITION":0,"NORMAL":1},"indices":3},)"
             << R"({"attributes":{"POSITION":0},"indices":2}]}]})";
    }
    auto scene = yr::asset::load_gltf_scene((dir / "yr_winding_test.gltf").string());
    REQUIRE(scene.has_value());
    const auto& submeshes = scene->meshes.at(0).submeshes;
    REQUIRE(submeshes.size() == 3u);
    CHECK(submeshes[0].normals_match_winding);
    CHECK_FALSE(submeshes[1].normals_match_winding);
    CHECK(submeshes[2].normals_match_winding); // fallback normals say nothing about the winding
}

namespace {

/// One-primitive glTF (float positions + normals, u32 indices) loaded back through the engine;
/// returns that submesh's normals_match_winding.
bool loaded_winding_flag(const std::vector<float>& positions, const std::vector<float>& normals,
                         const std::vector<u32>& indices) {
    const auto dir = yr::test::unique_temp_dir("yr_winding_edge");
    const std::size_t vec_bytes = positions.size() * sizeof(float);
    const std::size_t index_bytes = indices.size() * sizeof(u32);
    {
        std::ofstream bin(dir / "yr_winding_edge.bin", std::ios::binary);
        bin.write(reinterpret_cast<const char*>(positions.data()), static_cast<std::streamsize>(vec_bytes));
        bin.write(reinterpret_cast<const char*>(normals.data()), static_cast<std::streamsize>(vec_bytes));
        bin.write(reinterpret_cast<const char*>(indices.data()), static_cast<std::streamsize>(index_bytes));
        const std::string count = std::to_string(positions.size() / 3u);
        const std::string vec = std::to_string(vec_bytes);
        std::ofstream json(dir / "yr_winding_edge.gltf", std::ios::binary);
        json << R"({"asset":{"version":"2.0"},"buffers":[{"uri":"yr_winding_edge.bin","byteLength":)"
             << 2u * vec_bytes + index_bytes << R"(}],"bufferViews":[{"buffer":0,"byteLength":)" << vec
             << R"(},{"buffer":0,"byteOffset":)" << vec << R"(,"byteLength":)" << vec
             << R"(},{"buffer":0,"byteOffset":)" << 2u * vec_bytes << R"(,"byteLength":)" << index_bytes
             << R"(}],"accessors":[{"bufferView":0,"componentType":5126,"type":"VEC3","min":[0,0,0],"max":[1,1,0],"count":)" << count
             << R"(},{"bufferView":1,"componentType":5126,"type":"VEC3","count":)" << count
             << R"(},{"bufferView":2,"componentType":5125,"type":"SCALAR","count":)" << indices.size()
             << R"(}],"meshes":[{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1},"indices":2}]}]})";
    }
    auto scene = yr::asset::load_gltf_scene((dir / "yr_winding_edge.gltf").string());
    INFO((scene ? std::string() : scene.error().message));
    REQUIRE(scene.has_value());
    return scene->meshes.at(0).submeshes.at(0).normals_match_winding;
}

} // namespace

TEST_CASE("Winding check ignores degenerate triangles and zero normals", "[asset][gltf]") {
    const std::vector<float> up = {0, 0, 1, 0, 0, 1, 0, 0, 1};
    const std::vector<float> zero(9, 0.0f);
    const std::vector<float> tri = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    const std::vector<u32> cw = {0, 2, 1};

    // No usable facing at all: keep the default (trusted).
    CHECK(loaded_winding_flag({0, 0, 0, 0, 0, 0, 0, 0, 0}, up, cw));  // collapsed to a point
    CHECK(loaded_winding_flag({0, 0, 0, 1, 0, 0, 2, 0, 0}, up, cw));  // exactly collinear
    CHECK(loaded_winding_flag(tri, zero, cw));
    // A sliver that is collinear within float noise has no meaningful facing either.
    CHECK(loaded_winding_flag({0, 0, 0, 1000, 0, 0, 2000, 1e-4f, 0}, up, cw));
    // Small but well-shaped triangles still count.
    CHECK_FALSE(loaded_winding_flag({0, 0, 0, 1e-4f, 0, 0, 0, 1e-4f, 0}, up, cw));
    CHECK_FALSE(loaded_winding_flag({0, 0, 0, 1e-7f, 0, 0, 0, 1e-7f, 0}, up, cw));
}

TEST_CASE("Winding check tolerates up to 5 percent contradicting triangles", "[asset][gltf]") {
    const std::vector<float> positions = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    const std::vector<float> normals = {0, 0, 1, 0, 0, 1, 0, 0, 1};
    const auto indices = [](u32 good, u32 bad) {
        std::vector<u32> out;
        for (u32 i = 0; i < good + bad; ++i) {
            const bool inverted = i >= good;
            out.insert(out.end(), {0u, inverted ? 2u : 1u, inverted ? 1u : 2u});
        }
        return out;
    };
    CHECK(loaded_winding_flag(positions, normals, indices(19, 1)));       // exactly 5 %
    CHECK_FALSE(loaded_winding_flag(positions, normals, indices(18, 1))); // above 5 %
    // Degenerate triangles do not dilute the share.
    auto padded = indices(18, 1);
    padded.insert(padded.end(), 300u, 0u);
    CHECK_FALSE(loaded_winding_flag(positions, normals, padded));
}

TEST_CASE("Mip chain keeps alpha-test coverage of cutout masks", "[asset][image][mips]") {
    // 4x4 mask (one soft texel): level 0 has 4/16 texels >= 0.5. A plain box filter gives
    // level-1 alphas {64, 114, 64, 0}: nothing passes. Rescaling must bring block (1,0) back.
    yr::asset::ImageRgba8 mask{.width = 4, .height = 4, .pixels = std::vector<u8>(4 * 4 * 4, 0)};
    auto set_alpha = [&](u32 x, u32 y, u8 a) { mask.pixels[(y * 4u + x) * 4u + 3u] = a; };
    set_alpha(0, 0, 255);
    set_alpha(2, 0, 255);
    set_alpha(3, 0, 200);
    set_alpha(0, 2, 255);
    const auto chain = yr::asset::generate_mip_chain(mask, false);
    REQUIRE(chain.size() == 3u);
    CHECK(chain[1].pixels[1 * 4 + 3] >= 128); // block (1,0): the only passing texel, as in level 0
    CHECK(chain[1].pixels[0 * 4 + 3] < 128);
    CHECK(chain[1].pixels[3 * 4 + 3] == 0);
    // The 1x1 level cannot keep 25 % with any threshold (0 or 100 %): it stays box-filtered, so
    // its alpha is the covered share (foliage tests far mips against a noise).
    CHECK(chain[2].pixels[3] == 61);

    // ECR-G13 dense leaflets (palm frond): a 32-column band, 80 % opaque (every fifth diagonal
    // clear), in a clear 64^2 texture. A box filter closes the gaps, so a fixed cutoff would pass the
    // whole band; scaling alpha down to bring that back to 40 % (0.8 -> ~0.5) made the foliage TAA
    // test, which reads far-mip alpha as the covered share, drop half the leaf. Levels are never
    // scaled down: the band keeps its 80 % share.
    yr::asset::ImageRgba8 frond{.width = 64, .height = 64, .pixels = std::vector<u8>(64 * 64 * 4, 0)};
    for (u32 y = 0; y < 64; ++y) {
        for (u32 x = 16; x < 48; ++x) frond.pixels[(y * 64u + x) * 4u + 3u] = (x + y) % 5u != 0u ? 255u : 0u;
    }
    const auto frond_chain = yr::asset::generate_mip_chain(frond, false);
    for (u32 level = 1; level <= 3; ++level) {
        const auto& img = frond_chain[level];
        u32 sum = 0;
        u32 n = 0;
        for (u32 y = 0; y < img.height; ++y) {
            for (u32 x = img.width * 5u / 16u; x < img.width * 11u / 16u; ++x) {
                sum += img.pixels[(y * img.width + x) * 4u + 3u];
                ++n;
            }
        }
        INFO("frond band mean alpha at level " << level);
        CHECK(static_cast<f32>(sum) / static_cast<f32>(n) > 0.75f * 255.0f); // regression: ~0.5
    }

    // Soft (non-binary) alpha keeps the plain box filter.
    yr::asset::ImageRgba8 soft{.width = 2, .height = 2, .pixels = std::vector<u8>(2 * 2 * 4, 100)};
    const auto soft_chain = yr::asset::generate_mip_chain(soft, false);
    CHECK(soft_chain[1].pixels[3] == 100);
}

TEST_CASE("Images resample bilinearly and block-compress to BC1 / BC3", "[asset][image][bc]") {
    // 2x1 black | white -> 4x1: clamped ends, interpolated middle (texel centers aligned).
    yr::asset::ImageRgba8 src{.width = 2, .height = 1, .pixels = {0, 0, 0, 0, 255, 255, 255, 255}};
    const auto up = yr::asset::resize_rgba8(src, 4, 1);
    REQUIRE(up.pixels.size() == 16u);
    CHECK(up.pixels[0] == 0);
    CHECK(up.pixels[4] == 64);
    CHECK(up.pixels[8] == 191);
    CHECK(up.pixels[12] == 255);
    const auto same = yr::asset::resize_rgba8(src, 2, 1);
    CHECK(same.pixels == src.pixels);

    // 6x5 -> 2x2 blocks; a solid color survives BC1 / BC3 (565 endpoints) closely.
    yr::asset::ImageRgba8 solid{.width = 6, .height = 5, .pixels = {}};
    for (int i = 0; i < 30; ++i) solid.pixels.insert(solid.pixels.end(), {255, 0, 0, 77});
    const auto bc1 = yr::asset::encode_bc(solid, false);
    const auto bc3 = yr::asset::encode_bc(solid, true);
    CHECK(bc1.size() == 4u * 8u);
    CHECK(bc3.size() == 4u * 16u);
    CHECK(bc1[0] == 0x00); // color0 = 565 pure red (0xF800, little endian)
    CHECK(bc1[1] == 0xF8);
    CHECK(bc3[0] == 77);   // BC3 alpha endpoint 0
}

TEST_CASE("Mip strips round-trip a precomputed chain and name their level count", "[asset][image][mips]") {
    std::vector<yr::asset::ImageRgba8> chain;
    for (u32 l = 0; l < 3; ++l) {
        yr::asset::ImageRgba8 img{.width = 12u >> l, .height = 8u >> l};
        for (u32 i = 0; i < img.width * img.height; ++i) {
            img.pixels.insert(img.pixels.end(), {static_cast<u8>(l), static_cast<u8>(i), 7, 255});
        }
        chain.push_back(std::move(img));
    }
    const auto packed = yr::asset::pack_mip_strip(chain);
    CHECK(packed.width == 12u);
    CHECK(packed.height == 12u);
    const auto back = yr::asset::unpack_mip_strip(packed, 3);
    REQUIRE(back.size() == 3u);
    for (u32 l = 0; l < 3; ++l) {
        CHECK(back[l].width == chain[l].width);
        CHECK(back[l].height == chain[l].height);
        CHECK(back[l].pixels == chain[l].pixels);
    }
    CHECK(yr::asset::unpack_mip_strip(packed, 4).empty()); // 12 x 8 does not halve 3 times
    CHECK(yr::asset::unpack_mip_strip(chain[0], 2).empty()); // no strip below level 0
    auto truncated = packed;
    truncated.pixels.resize(truncated.pixels.size() - 4);
    CHECK(yr::asset::unpack_mip_strip(truncated, 3).empty()); // pixel buffer shorter than the size
    CHECK(yr::asset::mip_strip_levels("hlod_0_0.mips7.png") == 7u);
    CHECK(yr::asset::mip_strip_levels("hlod_-3_2.mips12.png") == 12u);
    CHECK(yr::asset::mip_strip_levels("leaf.png") == 0u);
    CHECK(yr::asset::mip_strip_levels("a.mips.png") == 0u);
    CHECK(yr::asset::mip_strip_levels("a.mips3x.png") == 0u);
    CHECK(yr::asset::mip_strip_levels("a.mips3.jpg") == 0u);
}
