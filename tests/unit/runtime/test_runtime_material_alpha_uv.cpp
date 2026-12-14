// `.yun.mat.json` alpha_mode / alpha_cutoff / uv_transform: material parsing, then the same mask and
// UV region in the mesh G-Buffer, the foliage G-Buffer (TAA alpha-to-coverage) and BLEND foliage.
#include <catch2/catch_test_macros.hpp>

#include "runtime_internal.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
constexpr yr::u32 kSize = 64;

struct TempDir {
    fs::path dir;
    TempDir() {
        dir = fs::temp_directory_path() /
              ("yr_mat_alpha_uv_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void write(const std::string& name, std::string_view text) const {
        std::ofstream(dir / name, std::ios::binary | std::ios::trunc) << text;
    }
    /// Writes a material; each write gets a newer mtime so the runtime cache re-reads it.
    void material(const std::string& body, const char* name = "m.yun.mat.json") {
        write(name, R"({"version":"1.0","shader":"pbr_deferred","scalars":{"metallic":0,"roughness":0.9},)"
                    R"("textures":{"albedo":{"path":"split.png"}})" + (body.empty() ? std::string() : "," + body) + "}");
        fs::last_write_time(dir / name, fs::last_write_time(dir / name) + std::chrono::seconds(5 * ++writes));
    }
    int writes = 0;
};

/// 64 x 64: left half (u < 0.5) opaque red, right half green with alpha 0.
void write_split_png(const fs::path& path) {
    yr::asset::ImageRgba8 img{.width = 64, .height = 64, .pixels = {}};
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            const bool left = x < 32;
            img.pixels.insert(img.pixels.end(), {yr::u8(left ? 255 : 0), yr::u8(left ? 0 : 255), 0, yr::u8(left ? 255 : 0)});
        }
    }
    REQUIRE(yr::asset::write_png_rgba8(path.string(), img).has_value());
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

/// A 1 m camera-facing (+Z) quad spanning x [-0.5, 0.5], y [y0, y0 + 1]; u = x + 0.5 (red on the
/// left), material "leaf" (OPAQUE, white).
std::string quad_gltf(float y0) {
    const std::vector<float> pos{-0.5f, y0, 0, 0.5f, y0, 0, 0.5f, y0 + 1, 0, -0.5f, y0 + 1, 0};
    const std::vector<float> nrm{0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    const std::vector<float> uv{0, 1, 1, 1, 1, 0, 0, 0};
    const std::vector<unsigned> idx{0, 1, 2, 0, 2, 3};
    std::vector<unsigned char> buf;
    const auto append = [&](const auto& v) {
        const auto* p = reinterpret_cast<const unsigned char*>(v.data());
        buf.insert(buf.end(), p, p + v.size() * sizeof(v[0]));
    };
    append(pos);
    append(nrm);
    append(uv);
    append(idx);
    const std::string lo = std::to_string(y0), hi = std::to_string(y0 + 1);
    return R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
"materials":[{"name":"leaf","pbrMetallicRoughness":{"baseColorFactor":[1,1,1,1],"metallicFactor":0},"doubleSided":true}],
"meshes":[{"name":"quad","primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}],
"buffers":[{"byteLength":)" + std::to_string(buf.size()) + R"(,"uri":"data:application/octet-stream;base64,)" + base64(buf) +
           R"("}],"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":48},
{"buffer":0,"byteOffset":96,"byteLength":32},{"buffer":0,"byteOffset":128,"byteLength":24}],
"accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3","min":[-0.5,)" + lo + R"(,0],"max":[0.5,)" + hi + R"(,0]},
{"bufferView":1,"componentType":5126,"count":4,"type":"VEC3"},{"bufferView":2,"componentType":5126,"count":4,"type":"VEC2"},
{"bufferView":3,"componentType":5125,"count":6,"type":"SCALAR"}]})";
}

yr::runtime::RuntimeConfig headless() {
    return {.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
            .enable_audio = false, .enable_animation = false, .enable_scripts = false, .enable_rt_gi = false,
            .enable_particles = false, .enable_hot_reload = false, .width = kSize, .height = kSize};
}

/// Linear RGB of every hdr_lit pixel (row-major).
std::vector<std::array<float, 3>> read_hdr(yr::runtime::EngineRuntime& rt) {
    rt.rhi_device()->wait_idle();
    auto rb = rt.rhi_device()->readback_texture(rt.aov_texture("hdr_lit"));
    REQUIRE(rb.has_value());
    REQUIRE(rb->size() >= std::size_t{kSize} * kSize * 8u);
    std::vector<std::array<float, 3>> out(std::size_t{kSize} * kSize);
    for (std::size_t i = 0; i < out.size(); ++i) {
        for (std::size_t k = 0; k < 3; ++k) {
            yr::u16 h = 0;
            std::memcpy(&h, rb->data() + i * 8u + k * 2u, 2u);
            out[i][k] = glm::unpackHalf1x16(h);
        }
    }
    return out;
}

bool diagnosed(const std::string& needle) {
    const auto all = yr::runtime::detail::material_diagnostics();
    return std::ranges::any_of(all, [&](const std::string& s) { return s.find(needle) != std::string::npos; });
}

} // namespace

TEST_CASE("Material alpha_mode / alpha_cutoff override the mesh's glTF alpha mode", "[runtime][material][alpha]") {
    TempDir tmp;
    write_split_png(tmp.dir / "split.png");
    const auto apply = [&](const std::string& body, yr::render::PbrMaterialData m) {
        tmp.material(body);
        yr::runtime::detail::advance_material_cache_frame();
        yr::runtime::detail::apply_material_file(tmp.dir, "m.yun.mat.json", m);
        return m;
    };
    yr::render::PbrMaterialData opaque{};
    yr::render::PbrMaterialData mask{};
    mask.alpha_cutoff = 0.3f;

    const auto m1 = apply(R"("alpha_mode":"MASK")", opaque);
    CHECK(m1.alpha_cutoff == 0.5f); // default glTF cutoff
    CHECK_FALSE(m1.is_transparent());
    CHECK(apply(R"("alpha_mode":"MASK")", mask).alpha_cutoff == 0.3f); // the mesh's own cutoff stays
    CHECK(apply(R"("alpha_mode":"MASK","alpha_cutoff":0.7)", opaque).alpha_cutoff == 0.7f);
    CHECK(apply(R"("alpha_cutoff":0.2)", mask).alpha_cutoff == 0.2f);   // retunes an existing MASK
    CHECK(apply(R"("alpha_cutoff":0.2)", opaque).alpha_cutoff == 0.0f); // never turns OPAQUE into MASK

    const auto blend = apply(R"("alpha_mode":"BLEND")", mask);
    CHECK(blend.transparent);
    CHECK(blend.alpha_cutoff == 0.0f);
    CHECK(blend.is_transparent());

    // OPAQUE wins over scalars.transparent and ignores base color alpha.
    const auto solid = apply(R"("alpha_mode":"OPAQUE","vectors":{"base_color":[1,1,1,0.25]})", mask);
    CHECK(solid.alpha_cutoff == 0.0f);
    CHECK(solid.base_color_factor[3] == 1.0f);
    CHECK_FALSE(solid.is_transparent());

    // MASK with a translucent base color factor is still alpha-tested in the G-Buffer (glTF).
    const auto faded = apply(R"("alpha_mode":"MASK","vectors":{"base_color":[1,1,1,0.6]})", opaque);
    CHECK(faded.base_color_factor[3] == 0.6f);
    CHECK_FALSE(faded.is_transparent());

    const auto bad = apply(R"("alpha_mode":"CUTOUT","alpha_cutoff":1.5)", mask);
    CHECK(bad.alpha_cutoff == 0.3f);
    CHECK(diagnosed("alpha_mode 'CUTOUT' ignored"));
    CHECK(diagnosed("alpha_cutoff must be in (0, 1]"));
}

TEST_CASE("Material alpha_mode and uv_transform reach the mesh G-Buffer", "[runtime][material][alpha][uv][gpu]") {
    TempDir tmp;
    write_split_png(tmp.dir / "split.png");
    tmp.write("quad.gltf", quad_gltf(-0.5f));
    tmp.material("");
    tmp.write("s.yun.scene.json", R"({ "version": "1.0", "entities": [
  { "id": "Cam", "components": { "Transform": { "position": [0, 0, 1.2] },
      "Camera": { "fov_deg": 50.0, "primary": true },
      "PostProcessVolume": { "taa_enabled": false, "auto_exposure_enabled": false, "bloom_enabled": false,
                             "volumetric_fog_enabled": false } } },
  { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-10, 0, 0] },
      "DirectionalLight": { "intensity_lux": 20000.0, "cast_shadows": false } } },
  { "id": "Quad", "components": { "Transform": {},
      "MeshRenderer": { "mesh": "quad.gltf", "material": "m.yun.mat.json" } } } ] })");
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize(headless())) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(tmp.dir / "s.yun.scene.json").has_value());

    struct Px {
        int r, g, a;
    };
    // G-Buffer albedo of the quad's left (u ~ 0.22) and right (u ~ 0.78) side; a = 0 is background.
    const auto sides = [&](const std::string& body) {
        tmp.material(body);
        REQUIRE(rt.render_frame().has_value());
        rt.rhi_device()->wait_idle();
        const auto bytes = rt.rhi_device()->readback_texture(rt.aov_texture("albedo"));
        REQUIRE(bytes.has_value());
        const auto at = [&](yr::u32 x) {
            const std::size_t i = (32u * kSize + x) * 4u;
            return Px{(*bytes)[i], (*bytes)[i + 1], (*bytes)[i + 3]};
        };
        return std::array<Px, 2>{at(16), at(48)};
    };
    const auto red = [](Px p) { return p.a > 0 && p.r > 150 && p.g < 60; };
    const auto green = [](Px p) { return p.a > 0 && p.g > 150 && p.r < 60; };
    const auto empty = [](Px p) { return p.a == 0; };

    const auto base = sides("");
    CHECK(red(base[0]));
    CHECK(green(base[1])); // OPAQUE mesh: the alpha-0 half still draws
    const auto masked = sides(R"("alpha_mode":"MASK")");
    CHECK(red(masked[0]));
    CHECK(empty(masked[1]));
    const auto left_half = sides(R"("uv_transform":{"scale":[0.5,1]})");
    CHECK(red(left_half[0]));
    CHECK(red(left_half[1]));
    const auto turned = sides(R"("uv_transform":{"rotation":3.14159265})"); // u -> -u wraps to 1 - u
    CHECK(green(turned[0]));
    CHECK(red(turned[1]));
    const auto gone = sides(R"("alpha_mode":"MASK","uv_transform":{"offset":[0.5,0],"scale":[0.5,1]})");
    CHECK(empty(gone[0]));
    CHECK(empty(gone[1]));
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
}

TEST_CASE("Foliage part materials honor alpha_mode and uv_transform", "[runtime][foliage][alpha][uv][gpu]") {
    TempDir tmp;
    write_split_png(tmp.dir / "split.png");
    tmp.write("plant.gltf", quad_gltf(0.0f));
    tmp.write("height.r16", std::string(33u * 33u * 2u, '\0'));
    const auto scene = [&](const std::string& species, const std::string& placements) {
        tmp.write("s.yun.scene.json", R"({ "version": "1.0", "entities": [
    { "id": "Cam", "components": { "Transform": { "position": [0, 0.5, 2.0] }, "Camera": { "fov_deg": 50.0, "primary": true },
      "PostProcessVolume": { "bloom_enabled": false, "volumetric_fog_enabled": false } } },
    { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-40, 20, 0] },
        "DirectionalLight": { "intensity_lux": 60000.0, "cast_shadows": false } } },
    { "id": "Ground", "components": { "Transform": { "position": [-16, 0, -16] },
      "Terrain": { "heightmap": "height.r16", "heightmap_width": 33, "heightmap_height": 33,
                   "sample_spacing_m": 1.0, "height_scale": 1.0, "layers": [ {} ] },
      "FoliageField": { "species": [ { "mesh": "plant.gltf", "density_per_m2": 0.0, "impostor_distance_m": 0.0,
                        "trunk_sway": 0.0, "branch_flutter": 0.0, "leaf_jitter": 0.0)" + species + R"(,
                        "placements": )" + placements + R"( } ] } } }
] })");
        return tmp.dir / "s.yun.scene.json";
    };
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize(headless())) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    // Sum of red and green over the plant's screen rectangle after TAA settled (alpha-to-coverage).
    // Each case uses its own material file: the foliage field (and its materials) rebuilds when it changes.
    int cases = 0;
    const auto colors = [&](const std::string& body, const std::string& placements = R"([ { "position": [16, 0, 16] } ])") {
        const std::string file = "leaf" + std::to_string(++cases) + ".yun.mat.json";
        if (!body.empty()) tmp.material(body, file.c_str());
        const std::string species =
            body.empty() ? std::string() : R"(, "part_materials": [ { "part": "leaf", "material": ")" + file + R"(" } ])";
        REQUIRE(rt.load_scene_file(scene(species, placements)).has_value());
        auto report = rt.profile_frame(8);
        REQUIRE(report.has_value());
        CHECK(report->validation_errors == 0u);
        const auto px = read_hdr(rt);
        std::array<double, 2> sum{};
        for (yr::u32 y = 24; y < 52; ++y) {
            for (yr::u32 x = 16; x < 48; ++x) {
                sum[0] += px[y * kSize + x][0];
                sum[1] += px[y * kSize + x][1];
            }
        }
        return sum;
    };
    const auto none = colors("", "[]");
    const auto base = colors(R"("double_sided":true)");
    const auto left = colors(R"("uv_transform":{"scale":[0.5,1]})");
    const auto masked_right = colors(R"("alpha_mode":"MASK","uv_transform":{"offset":[0.5,0],"scale":[0.5,1]})");
    const auto mask = colors(R"("alpha_mode":"MASK")");
    const auto blend = colors(R"("alpha_mode":"BLEND")");
    INFO("none r " << none[0] << " g " << none[1] << " | base " << base[0] << " " << base[1] << " | left " << left[0]
                   << " " << left[1] << " | masked " << masked_right[0] << " " << masked_right[1] << " | mask "
                   << mask[0] << " " << mask[1] << " | blend " << blend[0] << " " << blend[1]);
    const auto near = [](double a, double b, double rel) { return std::abs(a - b) <= rel * std::abs(b) + 1e-3; };
    // The plant shows (OPAQUE leaf: red and green halves).
    CHECK_FALSE(near(base[1], none[1], 0.1));
    // uv_transform picks the red half for the whole card.
    CHECK(left[0] > base[0] * 1.3);
    CHECK(left[1] < base[1] * 0.5);
    // MASK on the transparent half: the card disappears (as without a plant).
    CHECK(near(masked_right[0], none[0], 0.03));
    CHECK(near(masked_right[1], none[1], 0.03));
    // MASK drops the alpha-0 green half; BLEND foliage is alpha-tested for coverage the same way.
    CHECK_FALSE(near(mask[1], base[1], 0.05));
    CHECK(near(blend[0], mask[0], 0.03));
    CHECK(near(blend[1], mask[1], 0.03));
}
