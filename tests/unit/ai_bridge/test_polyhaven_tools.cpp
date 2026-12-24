// Phase H-a: Poly Haven client (verified downloads, cache cleanup, EXR) and the MCP tools, with a
// fake transport: no network and no GPU.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/polyhaven.hpp"

#include "test_temp.hpp"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include <windows.h>
#include <bcrypt.h>

namespace {

namespace fs = std::filesystem;
namespace polyhaven = yr::asset::polyhaven;

std::string md5(const std::string& bytes) {
    unsigned char digest[16]{};
    REQUIRE(BCryptHash(BCRYPT_MD5_ALG_HANDLE, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
                       static_cast<ULONG>(bytes.size()), digest, sizeof(digest)) == 0);
    std::string out;
    for (const unsigned char b : digest) out += std::format("{:02x}", b);
    return out;
}

std::string slurp(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::string file_entry(const std::string& name, const std::string& bytes) {
    return std::format(R"({{"url":"https://dl.polyhaven.org/file/{}","size":{},"md5":"{}")", name, bytes.size(),
                       md5(bytes));
}

/// URL -> body. Unknown URLs fail like a 404.
struct Server {
    std::map<std::string, std::string> pages;
    int requests = 0;

    polyhaven::HttpGet http() {
        return [this](const std::string& url, yr::u64 max_bytes) -> yr::Result<std::string> {
            ++requests;
            const auto it = pages.find(url);
            if (it == pages.end()) return yr::make_error(yr::ErrorCode::NotFound, url);
            if (it->second.size() > max_bytes) return yr::make_error(yr::ErrorCode::InvalidArgument, "too big");
            return it->second;
        };
    }

    /// A one-triangle glTF model "tri" with an external buffer under `buffer_name`.
    void model(const std::string& buffer_name = "tri.bin") {
        const float positions[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
        const std::string bin(reinterpret_cast<const char*>(positions), sizeof(positions));
        const std::string gltf = std::format(
            R"({{"asset":{{"version":"2.0"}},"scene":0,"scenes":[{{"nodes":[0]}}],"nodes":[{{"mesh":0}}],
"meshes":[{{"primitives":[{{"attributes":{{"POSITION":0}}}}]}}],
"accessors":[{{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}}],
"bufferViews":[{{"buffer":0,"byteLength":36}}],"buffers":[{{"uri":"{}","byteLength":36}}]}})",
            buffer_name);
        pages["https://api.polyhaven.com/info/tri"] = R"({"type":2,"name":"Tri","authors":{"A":"All"}})";
        pages["https://api.polyhaven.com/files/tri"] =
            std::format(R"({{"gltf":{{"1k":{{"gltf":{},"include":{{"{}":{}}}}}}}}}}})",
                        file_entry("tri_1k.gltf", gltf), buffer_name, file_entry("tri.bin", bin) + "}");
        pages["https://dl.polyhaven.org/file/tri_1k.gltf"] = gltf;
        pages["https://dl.polyhaven.org/file/tri.bin"] = bin;
    }
};

/// Minimal uncompressed single-part scanline EXR, 2x1, FLOAT channels B G R.
std::string tiny_exr(float r, float g, float b) {
    std::string out;
    const auto raw = [&out](const void* p, size_t n) { out.append(static_cast<const char*>(p), n); };
    const auto i32 = [&raw](int v) { raw(&v, 4); };
    const auto f32 = [&raw](float v) { raw(&v, 4); };
    const auto text = [&out](const char* s) { out.append(s, std::strlen(s) + 1); };
    const auto attribute = [&](const char* name, const char* type, int size) {
        text(name);
        text(type);
        i32(size);
    };
    i32(20000630);
    i32(2);
    attribute("channels", "chlist", 3 * 18 + 1);
    for (const char* name : {"B", "G", "R"}) {
        text(name);
        i32(2);  // FLOAT
        i32(0);  // pLinear + reserved
        i32(1);
        i32(1);
    }
    out += '\0';
    attribute("compression", "compression", 1);
    out += '\0';
    for (const char* name : {"dataWindow", "displayWindow"}) {
        attribute(name, "box2i", 16);
        i32(0);
        i32(0);
        i32(1);
        i32(0);
    }
    attribute("lineOrder", "lineOrder", 1);
    out += '\0';
    attribute("pixelAspectRatio", "float", 4);
    f32(1.0f);
    attribute("screenWindowCenter", "v2f", 8);
    f32(0.0f);
    f32(0.0f);
    attribute("screenWindowWidth", "float", 4);
    f32(1.0f);
    out += '\0';
    const unsigned long long offset = out.size() + 8;
    raw(&offset, 8);
    i32(0);      // y
    i32(2 * 12); // bytes of this scanline
    for (const float v : {b, g, r}) {
        f32(v);
        f32(v);
    }
    return out;
}

} // namespace

TEST_CASE("polyhaven: URL and path rules", "[ai_bridge][polyhaven][security]") {
    CHECK(polyhaven::url_allowed("https://api.polyhaven.com/assets?type=models"));
    CHECK(polyhaven::url_allowed("https://dl.polyhaven.org/file/a.jpg"));
    for (const char* bad : {"http://api.polyhaven.com/assets", "https://evil.com/a", "https://api.polyhaven.com.evil.com/a",
                            "https://user@api.polyhaven.com/a", "https://api.polyhaven.com:444/a",
                            "https://api.polyhaven.com", "file:///c:/x"}) {
        INFO(bad);
        CHECK_FALSE(polyhaven::url_allowed(bad));
    }
    CHECK(polyhaven::safe_relative_path("textures/a_diff_2k.jpg"));
    for (const char* bad : {"", "../a.jpg", "a/../b", "/a", "a//b", "C:/a", "a\\b", ".hidden", "a/", "a b"}) {
        INFO(bad);
        CHECK_FALSE(polyhaven::safe_relative_path(bad));
    }
}

TEST_CASE("polyhaven: verified download, cache hit and cleanup", "[ai_bridge][polyhaven]") {
    Server server;
    server.model();
    const fs::path cache = yr::test::unique_temp_path("ph_cache");
    polyhaven::Client client(cache, server.http());

    const auto first = client.fetch({.id = "tri", .resolution = "1k"});
    REQUIRE(first.has_value());
    CHECK(first->downloaded == 2);
    CHECK(first->type == "models");
    const auto again = client.fetch({.id = "tri", .resolution = "1k"});
    REQUIRE(again.has_value());
    CHECK(again->downloaded == 0);

    // A changed cache file is fetched again.
    std::ofstream(cache / "tri" / "1k" / "tri.bin", std::ios::binary) << std::string(36, 'x');
    const auto repaired = client.fetch({.id = "tri", .resolution = "1k"});
    REQUIRE(repaired.has_value());
    CHECK(repaired->downloaded == 1);

    const auto cleaned = polyhaven::clean_cache(cache);
    REQUIRE(cleaned.has_value());
    CHECK(cleaned->files == 2);
    CHECK_FALSE(fs::exists(cache));

    // A folder without the marker is never deleted.
    fs::create_directories(cache);
    std::ofstream(cache / "keep.txt") << "mine";
    CHECK_FALSE(polyhaven::clean_cache(cache).has_value());
    CHECK(fs::exists(cache / "keep.txt"));
    CHECK_FALSE(client.fetch({.id = "tri", .resolution = "1k"}).has_value());
}

TEST_CASE("polyhaven: hostile answers are refused", "[ai_bridge][polyhaven][security]") {
    const fs::path cache = yr::test::unique_temp_path("ph_cache_bad");
    {
        Server server;
        server.model();
        server.pages["https://dl.polyhaven.org/file/tri.bin"][0] ^= 1; // MD5 mismatch
        CHECK_FALSE(polyhaven::Client(cache, server.http()).fetch({.id = "tri", .resolution = "1k"}).has_value());
        CHECK_FALSE(fs::exists(cache / "tri" / "1k" / "tri.bin"));
    }
    {
        Server server;
        server.model("../../escape.bin");
        const auto r = polyhaven::Client(cache, server.http()).fetch({.id = "tri", .resolution = "1k"});
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find("Unsafe") != std::string::npos);
        CHECK_FALSE(fs::exists(cache.parent_path() / "escape.bin"));
    }
    Server server;
    server.model();
    polyhaven::Client client(cache, server.http());
    for (const char* id : {"..", "a/b", "", "a?b"}) CHECK_FALSE(client.fetch({.id = id}).has_value());
    CHECK_FALSE(client.fetch({.id = "tri", .resolution = "8k"}).has_value());
    CHECK(server.requests == 0);
}

TEST_CASE("polyhaven: EXR converts to Radiance .hdr", "[ai_bridge][polyhaven]") {
    const fs::path dir = yr::test::unique_temp_path("ph_exr");
    fs::create_directories(dir);
    std::ofstream(dir / "a.exr", std::ios::binary) << tiny_exr(4.0f, 2.0f, 1.0f);
    REQUIRE(polyhaven::convert_exr_to_hdr(dir / "a.exr", dir / "a.hdr").has_value());
    const auto hdr = yr::asset::load_hdr_rgba32f(dir / "a.hdr");
    REQUIRE(hdr.has_value());
    CHECK(hdr->width == 2);
    CHECK(std::abs(hdr->pixels[0] - 4.0f) < 0.05f); // RGBE: 8-bit mantissa
    CHECK(std::abs(hdr->pixels[1] - 2.0f) < 0.05f); // RGBE: 8-bit mantissa
    CHECK(std::abs(hdr->pixels[2] - 1.0f) < 0.05f); // RGBE: 8-bit mantissa
    std::ofstream(dir / "bad.exr", std::ios::binary) << "not an exr";
    CHECK_FALSE(polyhaven::convert_exr_to_hdr(dir / "bad.exr", dir / "bad.hdr").has_value());
}

TEST_CASE("asset.fetch_polyhaven imports, conditions and reports provenance", "[ai_bridge][polyhaven]") {
    Server server;
    server.model();
    const fs::path base = yr::test::unique_temp_path("ph_tool");
    const fs::path scene = base / "scenes";
    fs::create_directories(scene);
    yr::ecs::World world;
    auto registry = yr::ai_bridge::create_mcp_registry();
    std::string patch;
    yr::ai_bridge::McpEngineHooks hooks;
    hooks.active_scene_dir = [scene] { return scene; };
    hooks.writable_roots = {base};
    hooks.polyhaven_http = server.http();
    hooks.polyhaven_cache_dir = base.parent_path() / (base.filename().string() + "_cache");
    hooks.patch_live_scene = [&patch](std::string_view p) -> yr::Result<std::string> {
        patch = p;
        return std::string("{}");
    };
    yr::ai_bridge::register_default_tools(*registry, world, hooks);

    const auto r = registry->invoke("asset.fetch_polyhaven",
                                    R"({"id":"tri","resolution":"1k","position":[2,0,3],"yaw_deg":90})");
    INFO((r ? std::string() : r.error().message));
    REQUIRE(r.has_value());
    CHECK(r->find("Powered by Poly Haven") != std::string::npos);
    CHECK(r->find(R"("placed":true)") != std::string::npos);
    CHECK(patch.find(R"("path":"/entities/-")") != std::string::npos);
    CHECK(patch.find("ph_tri") != std::string::npos);
    const fs::path dest = scene / "polyhaven" / "tri" / "1k";
    CHECK(fs::exists(dest / "tri_1k.gltf"));
    CHECK(fs::exists(dest / "tri.bin"));
    CHECK(slurp(dest / "tri.provenance.json").find("CC0-1.0") != std::string::npos);
    CHECK_FALSE(registry->invoke("asset.fetch_polyhaven", R"({"id":"tri","resolution":"1k","dest_dir":"../../x"})")
                    .has_value());
    (void)polyhaven::clean_cache(hooks.polyhaven_cache_dir);
}
