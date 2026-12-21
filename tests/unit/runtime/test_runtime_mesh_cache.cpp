// Item 211 (Phase E1): YR_MESH_CACHE_DIR model cache. Unset = plain load_gltf_scene; set = the
// second load comes from the lossless .yrscene and carries exactly the same bytes.
#include "runtime_internal.hpp"

#include "yunreal/asset/mesh_optimize.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace {

namespace fs = std::filesystem;

void set_env(const char* name, const char* value) {
#ifdef _WIN32
    (void)_putenv_s(name, value);
#else
    if (*value) setenv(name, value, 1); else unsetenv(name);
#endif
}

template <class T> bool same(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0);
}

} // namespace

TEST_CASE("YR_MESH_CACHE_DIR: lossless .yrscene hit equals the glTF load byte for byte", "[runtime][e1][mesh_cache]") {
    const fs::path base = fs::temp_directory_path() /
                          ("yr_meshcache_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(base);
    yr::asset::SceneAsset s;
    s.meshes.push_back(yr::asset::create_procedural_uv_sphere(1.0f, 32, 48));
    s.materials.push_back({.name = "m", .base_color_factor = {0.2f, 0.4f, 0.6f, 1.0f}});
    s.meshes[0].submeshes.push_back({.first_index = 0, .index_count = static_cast<yr::u32>(s.meshes[0].indices.size()),
                                     .material_index = 0});
    s.instances.push_back({.mesh_index = 0});
    auto glb = yr::asset::encode_scene_glb(s);
    REQUIRE(glb.has_value());
    const fs::path model = base / "ball.glb";
    {
        std::ofstream f(model, std::ios::binary);
        f.write(reinterpret_cast<const char*>(glb->data()), static_cast<std::streamsize>(glb->size()));
    }
    using yr::runtime::detail::load_gltf_scene_cached;
    set_env("YR_MESH_CACHE_DIR", "");
    auto plain = load_gltf_scene_cached(model);
    REQUIRE(plain.has_value());
    CHECK(fs::is_empty(base / "ball.glb") == false);

    const fs::path cache = base / "cache";
    set_env("YR_MESH_CACHE_DIR", cache.string().c_str());
    auto miss = load_gltf_scene_cached(model);
    REQUIRE(miss.has_value());
    std::size_t entries = 0;
    for (const auto& e : fs::directory_iterator(cache)) entries += e.path().extension() == ".yrscene" ? 1 : 0;
    CHECK(entries == 1);
    auto hit = load_gltf_scene_cached(model);
    set_env("YR_MESH_CACHE_DIR", "");
    REQUIRE(hit.has_value());
    for (const auto* r : {&*miss, &*hit}) {
        REQUIRE(r->meshes.size() == plain->meshes.size());
        const auto& a = plain->meshes[0];
        const auto& b = r->meshes[0];
        CHECK(same(a.vertices, b.vertices));
        CHECK(same(a.indices, b.indices));
        CHECK(same(a.meshlets, b.meshlets));
        CHECK(same(a.colors, b.colors));
        REQUIRE(b.submeshes.size() == a.submeshes.size());
        CHECK(r->materials.size() == plain->materials.size());
        CHECK(r->materials[0].base_color_factor == plain->materials[0].base_color_factor);
        CHECK(r->instances.size() == plain->instances.size());
    }
    std::error_code ec;
    fs::remove_all(base, ec);
}
