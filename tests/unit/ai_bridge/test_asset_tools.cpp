// asset.import / material.write / asset.apply guards, render.profile_frame parameters and the
// frame-time statistics (no GPU).
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/image_io.hpp"

#include <glaze/glaze.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

std::string read_text(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

/// project/scenes is the scene folder, project/ is writable; project/link points outside it.
struct Project {
    fs::path base, root, scene, outside;
    yr::ecs::World world;
    std::unique_ptr<yr::ai_bridge::IMcpToolRegistry> registry = yr::ai_bridge::create_mcp_registry();

    Project() {
        base = fs::temp_directory_path() /
               ("yr_assettools_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        root = base / "project";
        scene = root / "scenes";
        outside = base / "outside";
        fs::create_directories(scene);
        fs::create_directories(outside);
#ifdef _WIN32
        const std::string cmd =
            "cmd /c mklink /J \"" + (root / "link").string() + "\" \"" + outside.string() + "\" >nul";
        REQUIRE(std::system(cmd.c_str()) == 0);
#else
        fs::create_directory_symlink(outside, root / "link");
#endif
        yr::ai_bridge::McpEngineHooks hooks;
        hooks.active_scene_dir = [this] { return scene; };
        hooks.writable_roots = {root};
        yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));
    }
    ~Project() {
        std::error_code ec;
        fs::remove(root / "link", ec);
        fs::remove_all(base, ec);
    }

    yr::Result<std::string> call(const char* tool, const std::string& args) {
        return registry->invoke(tool, args);
    }
    bool fails(const char* tool, const std::string& args, yr::ErrorCode code) {
        const auto r = call(tool, args);
        return !r && r.error().code == code;
    }
    void png(const fs::path& path, yr::u8 red) const {
        fs::create_directories(path.parent_path());
        yr::asset::ImageRgba8 img{.width = 2, .height = 2, .pixels = {}};
        for (int i = 0; i < 4; ++i) img.pixels.insert(img.pixels.end(), {red, 0, 0, 255});
        REQUIRE(yr::asset::write_png_rgba8(path.string(), img).has_value());
    }
    [[nodiscard]] bool nothing_escaped() const { return fs::is_empty(outside); }
};

} // namespace

TEST_CASE("material.write creates, merges and stays inside the project", "[ai_bridge][material][security]") {
    Project p;
    p.png(p.root / "assets" / "red.png", 255);

    const auto created = p.call("material.write",
                                R"({"material_path":"../materials/m.yun.mat.json",
                                    "textures":{"albedo":"../assets/red.png"},
                                    "base_color_factor":[1,0.5,0.25],"metallic_factor":0.25})");
    REQUIRE(created.has_value());
    CHECK(created->find(R"("created":true)") != std::string::npos);
    const fs::path file = p.root / "materials" / "m.yun.mat.json";
    std::string text = read_text(file);
    CHECK(text.find("../assets/red.png") != std::string::npos);
    CHECK(text.find("srgb") != std::string::npos);

    // Merge keeps the albedo slot and metallic; null removes a slot.
    REQUIRE(p.call("material.write", R"({"material_path":"../materials/m.yun.mat.json","roughness_factor":0.5})"));
    text = read_text(file);
    CHECK(text.find("red.png") != std::string::npos);
    CHECK(text.find("metallic") != std::string::npos);
    CHECK(text.find("roughness") != std::string::npos);
    REQUIRE(p.call("material.write", R"({"material_path":"../materials/m.yun.mat.json","textures":{"albedo":null}})"));
    CHECK(read_text(file).find("red.png") == std::string::npos);

    using yr::ErrorCode;
    CHECK(p.fails("material.write", R"({"material_path":"../materials/m.json"})", ErrorCode::InvalidArgument));
    CHECK(p.fails("material.write", R"({"material_path":"../../outside/x.yun.mat.json"})", ErrorCode::InvalidArgument));
    CHECK(p.fails("material.write", R"({"material_path":"../link/x.yun.mat.json"})", ErrorCode::InvalidArgument));
    CHECK(p.fails("material.write", R"({"material_path":"a.yun.mat.json","textures":{"albdo":"../assets/red.png"}})",
                  ErrorCode::InvalidArgument));
    CHECK(p.fails("material.write", R"({"material_path":"a.yun.mat.json","textures":{"albedo":"../assets/no.png"}})",
                  ErrorCode::NotFound));
    p.png(p.outside / "secret.png", 1);
    CHECK(p.fails("material.write", R"({"material_path":"a.yun.mat.json","textures":{"albedo":"../link/secret.png"}})",
                  ErrorCode::InvalidArgument));
    CHECK(p.fails("material.write", R"({"material_path":"a.yun.mat.json","metallic_factor":2})",
                  ErrorCode::InvalidArgument));
    CHECK_FALSE(fs::exists(p.scene / "a.yun.mat.json"));
    CHECK_FALSE(fs::exists(p.outside / "x.yun.mat.json"));
    // Atomic write: no temporary file left behind.
    CHECK(std::distance(fs::directory_iterator(file.parent_path()), fs::directory_iterator{}) == 1);
}

TEST_CASE("asset.import copies textures and models without escaping or overwriting",
          "[ai_bridge][asset_import][security]") {
    Project p;
    p.png(p.root / "incoming" / "red.png", 255);
    const std::string import_red = R"({"source_path":"../incoming/red.png","dest_dir":"../assets/tex"})";

    const auto first = p.call("asset.import", import_red);
    REQUIRE(first.has_value());
    CHECK(first->find(R"("path":"../assets/tex/red.png")") != std::string::npos);
    // Same content again: nothing written. Different content under that name: refused.
    const auto again = p.call("asset.import", import_red);
    REQUIRE(again.has_value());
    CHECK(again->find(R"("written":[])") != std::string::npos);
    const std::string before = read_text(p.root / "assets" / "tex" / "red.png");
    p.png(p.root / "incoming" / "red.png", 7);
    CHECK(p.fails("asset.import", import_red, yr::ErrorCode::AlreadyExists));
    CHECK(read_text(p.root / "assets" / "tex" / "red.png") == before);

    using yr::ErrorCode;
    const auto bad = [&](const std::string& args) { return p.fails("asset.import", args, ErrorCode::InvalidArgument); };
    CHECK(bad(R"({"source_path":"../incoming/red.png","dest_dir":"../link"})"));
    CHECK(bad(R"({"source_path":"../incoming/red.png","dest_dir":"../../outside"})"));
    CHECK(bad(R"({"source_path":"../incoming/red.png","dest_dir":"../assets","file_name":"../evil.png"})"));
    CHECK(bad(R"({"source_path":"../incoming/red.png","dest_dir":"../assets","file_name":"evil.exe"})"));
    CHECK(bad(R"({"data_base64":"aGVsbG8=","file_name":"fake.png","dest_dir":"../assets"})")); // not an image
    CHECK(bad(R"({"data_base64":"aGVsbG8=","file_name":"m.gltf","dest_dir":"../assets"})"));
    CHECK(bad(R"({"dest_dir":"../assets"})"));
    p.png(p.outside / "secret.png", 1);
    CHECK(bad(R"({"source_path":"../link/secret.png","dest_dir":"../assets"})"));

    // A glTF cannot pull files from outside its folder into the project.
    for (const char* uri : {"../../outside/secret.bin", "C:/Windows/win.ini", "%2e%2e/secret.bin", "x.exe"}) {
        std::ofstream(p.root / "incoming" / "evil.gltf", std::ios::trunc)
            << R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":4,"uri":")" << uri << R"("}]})";
        CHECK(bad(R"({"source_path":"../incoming/evil.gltf","dest_dir":"../assets/models"})"));
    }
    // A model that does not load leaves nothing behind.
    std::ofstream(p.root / "incoming" / "broken.bin", std::ios::binary) << "1234";
    std::ofstream(p.root / "incoming" / "broken.gltf")
        << R"({"buffers":[{"byteLength":4,"uri":"broken.bin"}],"meshes":"nope"})";
    CHECK_FALSE(p.call("asset.import", R"({"source_path":"../incoming/broken.gltf","dest_dir":"../assets/broken"})"));
    CHECK_FALSE(fs::exists(p.root / "assets" / "broken" / "broken.gltf"));
    CHECK_FALSE(fs::exists(p.root / "assets" / "broken" / "broken.bin"));
    CHECK(fs::exists(p.outside / "secret.png"));
    CHECK(std::distance(fs::directory_iterator(p.outside), fs::directory_iterator{}) == 1);
}

TEST_CASE("asset.apply needs a runtime; scene.save accepts the project folder", "[ai_bridge][asset_apply]") {
    Project p;
    CHECK(p.fails("asset.apply", R"({"entity_id":"a","material":""})", yr::ErrorCode::UnsupportedFeature));
    // Relative scene.save paths resolve under the host's project folder.
    REQUIRE(p.call("scene.save", R"({"scene_path":"out/saved.json"})").has_value());
    CHECK(fs::exists(p.root / "out" / "saved.json"));
    CHECK_FALSE(p.call("scene.save", R"({"scene_path":"link/escape.json"})").has_value());
    CHECK(p.nothing_escaped());
}

TEST_CASE("Frame time statistics use nearest-rank percentiles", "[ai_bridge][profile]") {
    std::vector<yr::f64> samples;
    for (int i = 100; i >= 1; --i) samples.push_back(static_cast<yr::f64>(i)); // 1..100 ms, unsorted
    const auto stats = yr::ai_bridge::compute_frame_time_stats(samples);
    CHECK(stats.frames_sampled == 100u);
    CHECK(stats.p50_ms == 50.0);
    CHECK(stats.p95_ms == 95.0);
    CHECK(stats.max_ms == 100.0);
    CHECK(stats.hitch_count == 84u); // 17..100

    const std::vector<yr::f64> one{16.6};
    const auto single = yr::ai_bridge::compute_frame_time_stats(one);
    CHECK(single.p50_ms == 16.6);
    CHECK(single.p95_ms == 16.6);
    CHECK(single.hitch_count == 0u);
    CHECK(yr::ai_bridge::compute_frame_time_stats({}).frames_sampled == 0u);
}

TEST_CASE("render.profile_frame passes frames and camera_entity to the hook", "[ai_bridge][profile]") {
    yr::ecs::World world;
    yr::u32 frames = 0;
    std::string camera;
    yr::ai_bridge::McpEngineHooks hooks;
    hooks.profile_frame = [&](yr::u32 n, std::string_view c) -> yr::Result<yr::ai_bridge::FrameReport> {
        frames = n;
        camera = c;
        return yr::ai_bridge::FrameReport{.frames_sampled = n, .p95_ms = 3.5, .hitch_count = 2};
    };
    auto registry = yr::ai_bridge::create_mcp_registry();
    yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));

    REQUIRE(registry->invoke("render.profile_frame", "{}").has_value());
    CHECK(frames == 1u);
    CHECK(camera.empty());
    const auto report = registry->invoke("render.profile_frame", R"({"frames":120,"camera_entity":"cam_b"})");
    REQUIRE(report.has_value());
    CHECK(frames == 120u);
    CHECK(camera == "cam_b");
    for (const char* field : {"frames_sampled", "p50_ms", "p95_ms", "max_ms", "hitch_count"}) {
        CHECK(report->find(field) != std::string::npos);
    }
}
