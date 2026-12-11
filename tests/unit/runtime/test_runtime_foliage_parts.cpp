// FoliageSpecies.part_materials: per-part (trunk / leaves) material overrides matched by glTF
// material name, glTF mesh name or "#<index>", applied after the whole-mesh FoliageSpecies.material.
#include <catch2/catch_test_macros.hpp>

#include "runtime_internal.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glm/gtc/packing.hpp>

#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct TempDir {
    std::filesystem::path dir;
    TempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() / ("yr_foliage_parts_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void write_file(const std::filesystem::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

std::string base64(const std::vector<unsigned char>& in) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < in.size(); i += 3) {
        const unsigned v = (in[i] << 16u) | ((i + 1 < in.size() ? in[i + 1] : 0u) << 8u) | (i + 2 < in.size() ? in[i + 2] : 0u);
        out += kTable[(v >> 18u) & 63u];
        out += kTable[(v >> 12u) & 63u];
        out += i + 1 < in.size() ? kTable[(v >> 6u) & 63u] : '=';
        out += i + 2 < in.size() ? kTable[v & 63u] : '=';
    }
    return out;
}

template <typename T>
void append(std::vector<unsigned char>& buf, const std::vector<T>& values) {
    const auto* p = reinterpret_cast<const unsigned char*>(values.data());
    buf.insert(buf.end(), p, p + values.size() * sizeof(T));
}

/// A 1 m wide, 1 m tall camera-facing quad at height y0 (positions, normals, uvs, indices).
struct Quad {
    std::vector<float> pos, nrm, uv;
    std::vector<unsigned> idx{0, 1, 2, 0, 2, 3};
};
Quad quad(float y0) {
    Quad q;
    for (const auto& [s, y] : {std::array{-0.5f, 0.0f}, {0.5f, 0.0f}, {0.5f, 1.0f}, {-0.5f, 1.0f}}) {
        q.pos.insert(q.pos.end(), {s, y0 + y, 0.0f});
        q.nrm.insert(q.nrm.end(), {0.0f, 0.0f, 1.0f});
        q.uv.insert(q.uv.end(), {s + 0.5f, 1.0f - y});
    }
    return q;
}

/// glTF plant: one mesh "plant" with two primitives, a grey "bark" quad (y 0-1) and a grey "leaf"
/// quad (y 1-2).
void write_two_material_plant(const std::filesystem::path& path) {
    const Quad a = quad(0.0f), b = quad(1.0f);
    std::vector<unsigned char> buf;
    for (const Quad* q : {&a, &b}) {
        append(buf, q->pos); // 48
        append(buf, q->nrm); // 48
        append(buf, q->uv);  // 32
        append(buf, q->idx); // 24
    }
    std::string views, accessors;
    for (int m = 0; m < 2; ++m) {
        const int o = m * 152;
        const int v = m * 4;
        views += (m ? "," : "") + std::string(R"({"buffer":0,"byteOffset":)") + std::to_string(o) + R"(,"byteLength":48},)" +
                 R"({"buffer":0,"byteOffset":)" + std::to_string(o + 48) + R"(,"byteLength":48},)" +
                 R"({"buffer":0,"byteOffset":)" + std::to_string(o + 96) + R"(,"byteLength":32},)" +
                 R"({"buffer":0,"byteOffset":)" + std::to_string(o + 128) + R"(,"byteLength":24})";
        const std::string y0 = m ? "1" : "0", y1 = m ? "2" : "1";
        accessors += (m ? "," : "") + std::string(R"({"bufferView":)") + std::to_string(v) +
                     R"(,"componentType":5126,"count":4,"type":"VEC3","min":[-0.5,)" + y0 + R"(,0],"max":[0.5,)" + y1 + R"(,0]},)" +
                     R"({"bufferView":)" + std::to_string(v + 1) + R"(,"componentType":5126,"count":4,"type":"VEC3"},)" +
                     R"({"bufferView":)" + std::to_string(v + 2) + R"(,"componentType":5126,"count":4,"type":"VEC2"},)" +
                     R"({"bufferView":)" + std::to_string(v + 3) + R"(,"componentType":5125,"count":6,"type":"SCALAR"})";
    }
    const std::string json =
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
"materials":[{"name":"bark","pbrMetallicRoughness":{"baseColorFactor":[0.5,0.5,0.5,1],"metallicFactor":0},"doubleSided":true},
             {"name":"leaf","pbrMetallicRoughness":{"baseColorFactor":[0.5,0.5,0.5,1],"metallicFactor":0},"doubleSided":true}],
"meshes":[{"name":"plant","primitives":[
  {"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0},
  {"attributes":{"POSITION":4,"NORMAL":5,"TEXCOORD_0":6},"indices":7,"material":1}]}],
"buffers":[{"byteLength":)" + std::to_string(buf.size()) + R"(,"uri":"data:application/octet-stream;base64,)" + base64(buf) +
        R"("}],"bufferViews":[)" + views + R"(],"accessors":[)" + accessors + "]}";
    write_file(path, json);
}

/// Mean (r, g, b) of hdr_lit after a few frames of `scene`.
std::array<double, 3> render_mean(const std::filesystem::path& scene) {
    yr::runtime::EngineRuntime rt;
    if (auto init = rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true,
                                   .enable_physics = false, .enable_audio = false, .enable_animation = false,
                                   .enable_scripts = false, .enable_particles = false, .enable_hot_reload = false,
                                   .width = 64, .height = 64});
        !init) {
        SKIP("Headless Vulkan runtime unavailable: " << yr::describe(init.error()));
    }
    REQUIRE(rt.load_scene_file(scene).has_value());
    auto report = rt.profile_frame(3);
    REQUIRE(report.has_value());
    CHECK(report->validation_errors == 0u);
    rt.rhi_device()->wait_idle();
    auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("hdr_lit"));
    REQUIRE(rb.has_value());
    std::array<double, 3> sum{};
    const std::size_t n = 64u * 64u;
    REQUIRE(rb->size() >= n * 8u);
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t k = 0; k < 3; ++k) {
            yr::u16 h = 0;
            std::memcpy(&h, rb->data() + i * 8u + k * 2u, 2u);
            sum[k] += glm::unpackHalf1x16(h);
        }
    }
    for (auto& v : sum) v /= static_cast<double>(n);
    rt.shutdown();
    return sum;
}

std::string plant_scene(const std::string& species_extra) {
    return R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 1, 3.2] }, "Camera": { "fov_deg": 50.0, "primary": true } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-40, 20, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": false } } },
    { "id": "Ground", "components": { "Transform": { "position": [-16, 0, -16] },
      "Terrain": { "heightmap": "height.r16", "heightmap_width": 33, "heightmap_height": 33,
                   "sample_spacing_m": 1.0, "height_scale": 1.0, "layers": [ {} ] },
      "FoliageField": { "species": [ { "mesh": "plant.gltf", "density_per_m2": 0.0, "impostor_distance_m": 0.0,
                        "trunk_sway": 0.0, "branch_flutter": 0.0, "leaf_jitter": 0.0,
                        "placements": [ { "position": [16, 0, 16] } ])" + species_extra + R"( } ] } } }
] })";
}

} // namespace

TEST_CASE("Foliage part_materials match by material name, mesh name or #index", "[runtime][foliage][parts]") {
    using yr::ecs::FoliagePartMaterial;
    const std::vector<yr::runtime::detail::FoliagePartNames> parts = {
        {.material = "bark", .mesh = "trunk"}, {.material = "leaf", .mesh = "crown"}, {.material = "leaf", .mesh = "crown"}};
    const std::vector<FoliagePartMaterial> overrides = {
        {.part = "leaf", .material = "a.yun.mat.json"},  // parts 1 and 2
        {.part = "trunk", .material = "b.yun.mat.json"}, // part 0 by mesh name
        {.part = "#2", .material = "c.yun.mat.json"},    // part 2 by index, after "leaf"
        {.part = "petal", .material = "d.yun.mat.json"}, // matches nothing
        {.part = "", .material = "e.yun.mat.json"}};     // ignored
    const auto a = yr::runtime::detail::assign_foliage_part_materials(parts, overrides);
    REQUIRE(a.per_part.size() == 3u);
    CHECK(a.per_part[0] == std::vector<std::size_t>{1u});
    CHECK(a.per_part[1] == std::vector<std::size_t>{0u});
    CHECK(a.per_part[2] == std::vector<std::size_t>{0u, 2u});
    CHECK(a.unmatched == std::vector<std::size_t>{3u});
    // No overrides: every part keeps only the whole-mesh material (the previous behavior).
    const auto none = yr::runtime::detail::assign_foliage_part_materials(parts, {});
    CHECK(none.per_part == std::vector<std::vector<std::size_t>>(3u));
    CHECK(none.unmatched.empty());
}

TEST_CASE("Runtime: part_materials tint only the matching foliage part", "[runtime][foliage][gpu][parts]") {
    TempDir tmp;
    write_two_material_plant(tmp.dir / "plant.gltf");
    write_file(tmp.dir / "height.r16", std::string(33u * 33u * 2u, '\0'));
    write_file(tmp.dir / "red.yun.mat.json",
               R"({ "version": "1.0", "shader": "pbr_forward", "vectors": { "base_color": [1.0, 0.0, 0.0, 1.0] } })");
    const auto run = [&](const std::string& extra) {
        write_file(tmp.dir / "scene.yun.scene.json", plant_scene(extra));
        return render_mean(tmp.dir / "scene.yun.scene.json");
    };
    const auto grey = run("");
    const auto all_red = run(R"(, "material": "red.yun.mat.json")");
    const auto leaf_red = run(R"(, "part_materials": [ { "part": "leaf", "material": "red.yun.mat.json" } ])");
    const auto bark_red = run(R"(, "part_materials": [ { "part": "#0", "material": "red.yun.mat.json" } ])");
    const auto redness = [](const std::array<double, 3>& c) { return c[0] - c[1]; };
    INFO("grey " << redness(grey) << " all " << redness(all_red) << " leaf " << redness(leaf_red) << " bark "
                 << redness(bark_red));
    CHECK(redness(all_red) > redness(leaf_red) + 1e-4);
    CHECK(redness(leaf_red) > redness(grey) + 1e-4);
    CHECK(redness(bark_red) > redness(grey) + 1e-4);
    CHECK(redness(all_red) > redness(bark_red) + 1e-4);
}
