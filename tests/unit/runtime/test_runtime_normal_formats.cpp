// Normal map decoding follows the texture's real format, not its texel values: an RGB map with
// blue = 0 stays three-channel, and BC5 rebuilds Z in every pass that samples a normal map.
#include <catch2/catch_test_macros.hpp>

#include "runtime_internal.hpp"
#include "yunreal/asset/dds.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using Rgba = std::array<yr::u8, 4>;
using Vec = std::array<float, 3>;

constexpr yr::u32 kView = 64;

struct Dir {
    fs::path dir;
    Dir() {
        dir = fs::temp_directory_path() /
              ("yr_nrm_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
    }
    ~Dir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    static yr::asset::ImageRgba8 solid(Rgba rgba) {
        yr::asset::ImageRgba8 img{.width = 16, .height = 16, .pixels = {}};
        for (int i = 0; i < 16 * 16; ++i) img.pixels.insert(img.pixels.end(), rgba.begin(), rgba.end());
        return img;
    }
    void png(const std::string& name, Rgba rgba) const {
        REQUIRE(yr::asset::write_png_rgba8((dir / name).string(), solid(rgba)).has_value());
    }
    void bc5(const std::string& name, Rgba rgba) const {
        const auto bytes =
            yr::asset::write_dds(yr::asset::compress_bc(solid(rgba), yr::asset::BcFormat::BC5Unorm));
        std::ofstream(dir / name, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    void text(const std::string& name, const std::string& content) const {
        std::ofstream(dir / name, std::ios::binary | std::ios::trunc) << content;
    }
};

std::string scene(const std::string& entities) {
    return R"({ "version": "1.0", "entities": [
  { "id": "Cam", "components": { "Transform": { "position": [0, 0, 2.2] },
      "Camera": { "fov_deg": 50.0, "primary": true },
      "PostProcessVolume": { "taa_enabled": false, "auto_exposure_enabled": false } } },
  { "id": "Sun", "components": { "Transform": { "rotation_euler_deg": [-30, 20, 0] },
      "DirectionalLight": { "intensity_lux": 20000.0 } } },)" +
           entities + "] }";
}

std::string box(const std::string& material) {
    return R"({ "id": "Box", "components": { "Transform": {},
      "MeshRenderer": { "mesh": "procedural://cube", "material": ")" + material + R"(" } } })";
}

/// Renders `scene_file` and returns the raw texels of one AOV (empty when Vulkan is unavailable).
std::vector<yr::u8> render(const Dir& tmp, const std::string& scene_file, const char* aov) {
    yr::runtime::EngineRuntime rt;
    if (!rt.initialize({.headless = true, .enable_validation = true, .enable_rhi = true, .enable_physics = false,
                        .enable_audio = false, .enable_animation = false, .enable_scripts = false,
                        .enable_rt_gi = false, .enable_particles = false, .width = kView, .height = kView})) {
        SKIP("Headless Vulkan runtime unavailable");
    }
    REQUIRE(rt.load_scene_file(tmp.dir / scene_file).has_value());
    REQUIRE(rt.render_frame().has_value());
    REQUIRE(rt.render_frame().has_value());
    rt.rhi_device()->wait_idle();
    const auto texels = rt.rhi_device()->readback_texture(rt.aov_texture(aov));
    REQUIRE(texels.has_value());
    CHECK(rt.rhi_device()->validation_error_count() == 0u);
    rt.shutdown();
    return *texels;
}

/// Centre pixel of an RGBA16F AOV.
Vec center(const std::vector<yr::u8>& bytes) {
    Vec out{};
    const std::size_t at = (kView / 2 * kView + kView / 2) * 8u;
    for (std::size_t c = 0; c < 3; ++c) {
        const unsigned h = bytes[at + c * 2] | (bytes[at + c * 2 + 1] << 8u);
        const unsigned exp = (h >> 10u) & 0x1Fu;
        const float mant = static_cast<float>(h & 0x3FFu) / 1024.0f;
        const float v = exp == 0 ? std::ldexp(mant, -14) : std::ldexp(1.0f + mant, static_cast<int>(exp) - 15);
        out[c] = (h & 0x8000u) ? -v : v;
    }
    return out;
}

/// What a three-channel texel means on the cube's +Z face (up to the tangent signs).
Vec rgb_normal(Rgba t) {
    Vec n{};
    for (std::size_t c = 0; c < 3; ++c) n[c] = static_cast<float>(t[c]) / 255.0f * 2.0f - 1.0f;
    const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    return {n[0] / len, n[1] / len, n[2] / len};
}

/// What the same R, G mean in a two-channel map.
Vec bc5_normal(Rgba t) {
    const float x = static_cast<float>(t[0]) / 255.0f * 2.0f - 1.0f;
    const float y = static_cast<float>(t[1]) / 255.0f * 2.0f - 1.0f;
    const float z = std::sqrt((std::max)(0.0f, 1.0f - x * x - y * y));
    const float len = std::sqrt(x * x + y * y + z * z);
    return {x / len, y / len, z / len};
}

void check_face_normal(const Vec& got, const Vec& want) {
    INFO("got " << got[0] << ' ' << got[1] << ' ' << got[2] << " want |x| " << std::abs(want[0]) << " |y| "
                << std::abs(want[1]) << " z " << want[2]);
    CHECK(std::abs(std::abs(got[0]) - std::abs(want[0])) < 0.01f);
    CHECK(std::abs(std::abs(got[1]) - std::abs(want[1])) < 0.01f);
    CHECK(std::abs(got[2] - want[2]) < 0.01f);
}

std::string textures(const std::string& slots, const std::string& scalars = "{}") {
    return R"({"version":"1.0","shader":"pbr_deferred","textures":{)" + slots + R"(},"scalars":)" + scalars + "}";
}

std::string slot(const char* name, const std::string& path) {
    return "\"" + std::string(name) + R"(":{"path":")" + path + "\"}";
}

} // namespace

TEST_CASE("RGB normal maps with little or no blue are not mistaken for BC5", "[runtime][material][normal][gpu]") {
    Dir tmp;
    const Rgba steep{254, 128, 130, 255};    // tangent normal (0.99, 0.0, 0.02)
    const Rgba no_blue{230, 128, 0, 255};    // blue = 0: z = -1 as authored
    tmp.png("steep.png", steep);
    tmp.png("zero.png", no_blue);
    for (const char* name : {"steep", "zero"}) {
        tmp.text(std::string(name) + ".yun.mat.json", textures(slot("normal", std::string(name) + ".png")));
        tmp.text(std::string(name) + ".yun.scene.json", scene(box(std::string(name) + ".yun.mat.json")));
    }
    const Vec got_steep = center(render(tmp, "steep.yun.scene.json", "normal"));
    const Vec got_zero = center(render(tmp, "zero.yun.scene.json", "normal"));
    WARN("rgb steep " << got_steep[0] << ' ' << got_steep[1] << ' ' << got_steep[2] << " | rgb blue=0 "
                      << got_zero[0] << ' ' << got_zero[1] << ' ' << got_zero[2]);
    check_face_normal(got_steep, rgb_normal(steep));
    check_face_normal(got_zero, rgb_normal(no_blue));
}

TEST_CASE("BC5 normal maps rebuild Z from the format flag", "[runtime][material][normal][gpu]") {
    Dir tmp;
    const Rgba texel{230, 128, 203, 255}; // unit normal; BC5 stores only R, G
    tmp.bc5("n.dds", texel);
    tmp.text("m.yun.mat.json", textures(slot("normal", "n.dds")));
    tmp.text("s.yun.scene.json", scene(box("m.yun.mat.json")));
    const Vec got = center(render(tmp, "s.yun.scene.json", "normal"));
    WARN("bc5 " << got[0] << ' ' << got[1] << ' ' << got[2]);
    check_face_normal(got, bc5_normal(texel));
}

TEST_CASE("Detail normals give the same result as RGB and as BC5", "[runtime][material][normal][gpu]") {
    Dir tmp;
    const Rgba detail{200, 100, 229, 255};
    tmp.png("d.png", detail);
    tmp.bc5("d.dds", detail);
    const std::string params = R"({"detail_strength":1.0})";
    for (const char* ext : {"png", "dds"}) {
        const std::string e = ext;
        tmp.text(e + ".yun.mat.json", textures(slot("detail_normal", "d." + e), params));
        tmp.text(e + ".yun.scene.json", scene(box(e + ".yun.mat.json")));
    }
    const Vec rgb = center(render(tmp, "png.yun.scene.json", "normal"));
    const Vec bc = center(render(tmp, "dds.yun.scene.json", "normal"));
    WARN("detail rgb " << rgb[0] << ' ' << rgb[1] << ' ' << rgb[2] << " | detail bc5 " << bc[0] << ' ' << bc[1]
                       << ' ' << bc[2]);
    CHECK(std::abs(rgb[2] - 1.0f) > 0.1f); // the detail layer really tilts the face
    for (std::size_t c = 0; c < 3; ++c) CHECK(std::abs(rgb[c] - bc[c]) < 0.01f);
}

TEST_CASE("Decal and transparent passes honour the BC5 flag", "[runtime][material][normal][gpu]") {
    Dir tmp;
    const Rgba texel{200, 100, 229, 255}; // unit normal: PNG and BC5 must agree
    tmp.png("n.png", texel);
    tmp.bc5("n.dds", texel);
    tmp.text("plain.yun.mat.json", textures(""));
    const auto decal = [&](const std::string& file) {
        return box("plain.yun.mat.json") + R"(, { "id": "Mark", "components": {
          "Transform": { "position": [0, 0, 0.5], "rotation_euler_deg": [90, 0, 0] },
          "Decal": { "normal": ")" + file + R"(", "albedo_strength": 0.0 } } })";
    };
    // Transmission needs something opaque behind the glass to show at the centre pixel.
    const std::string wall = R"(, { "id": "Wall", "components": {
      "Transform": { "position": [0, 0, -2], "scale": [6, 6, 0.1] },
      "MeshRenderer": { "mesh": "procedural://cube" } } })";
    for (const char* ext : {"png", "dds"}) {
        const std::string e = ext;
        tmp.text("glass_" + e + ".yun.mat.json",
                 textures(slot("normal", "n." + e), R"({"transmission":0.9,"roughness":0.1})"));
        tmp.text("glass_" + e + ".yun.scene.json", scene(box("glass_" + e + ".yun.mat.json") + wall));
        tmp.text("decal_" + e + ".yun.scene.json", scene(decal("n." + e)));
    }
    const Vec decal_png = center(render(tmp, "decal_png.yun.scene.json", "normal"));
    const Vec decal_bc = center(render(tmp, "decal_dds.yun.scene.json", "normal"));
    WARN("decal rgb " << decal_png[0] << ' ' << decal_png[1] << ' ' << decal_png[2] << " | decal bc5 "
                      << decal_bc[0] << ' ' << decal_bc[1] << ' ' << decal_bc[2]);
    CHECK(std::abs(decal_png[2] - 1.0f) > 0.1f); // the decal reached the centre pixel
    for (std::size_t c = 0; c < 3; ++c) CHECK(std::abs(decal_png[c] - decal_bc[c]) < 0.01f);

    const Vec glass_png = center(render(tmp, "glass_png.yun.scene.json", "hdr_lit"));
    const Vec glass_bc = center(render(tmp, "glass_dds.yun.scene.json", "hdr_lit"));
    WARN("glass rgb " << glass_png[0] << ' ' << glass_png[1] << ' ' << glass_png[2] << " | glass bc5 "
                      << glass_bc[0] << ' ' << glass_bc[1] << ' ' << glass_bc[2]);
    for (std::size_t c = 0; c < 3; ++c) {
        CHECK(std::abs(glass_png[c] - glass_bc[c]) <= 0.02f * std::abs(glass_png[c]) + 0.005f);
    }
}
