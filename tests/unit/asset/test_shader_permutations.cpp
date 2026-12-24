// Phase G4-c: the shader permutation cap and the mesh reduction of the software ray scene.
#include "yunreal/asset/mesh_lod.hpp"
#include "yunreal/asset/shader_compiler.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>

using namespace yr;

TEST_CASE("Shader permutations are counted once and refused past the cap", "[asset][slang][permutations]") {
    struct Reset {
        ~Reset() { asset::detail::reset_shader_permutations(); }
    } const reset;
    asset::detail::reset_shader_permutations(4, 3);
    const auto dir = std::filesystem::temp_directory_path() / "yr_permutation_test";
    std::filesystem::create_directories(dir);
    const auto file = (dir / "perm.slang").string();
    std::ofstream(file) << "[shader(\"compute\")] [numthreads(1,1,1)] void cs_a() {}\n"
                           "[shader(\"compute\")] [numthreads(1,1,1)] void cs_b() {}\n";
    auto compiler = asset::create_slang_compiler(std::filesystem::path{});
    REQUIRE(compiler.has_value());
    const auto compile = [&](const char* entry, std::vector<std::string> defines) {
        return (*compiler)->compile({.source_path = file, .entry_point = entry, .defines = std::move(defines)}).has_value();
    };
    CHECK(compile("cs_a", {}));
    CHECK(compile("cs_a", {"A", "B"}));
    CHECK(compile("cs_a", {"B", "A"})); // same set
    CHECK(asset::shader_permutation_stats().total == 2u);
    CHECK(compile("cs_a", {"A"}));
    CHECK_FALSE(compile("cs_a", {"C"})); // per entry point
    CHECK(compile("cs_a", {"A"}));       // known ones keep compiling
    CHECK(compile("cs_b", {}));
    CHECK_FALSE(compile("cs_b", {"A"})); // total
    const auto stats = asset::shader_permutation_stats();
    CHECK(stats.total == 4u);
    CHECK(stats.max_per_entry == 3u);
    CHECK(stats.max_entry.ends_with("perm.slang:cs_a"));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("simplify_indices reaches its budget and keeps small meshes", "[asset][lod]") {
    asset::MeshAsset grid;
    constexpr u32 n = 129;
    for (u32 y = 0; y < n; ++y) {
        for (u32 x = 0; x < n; ++x) grid.vertices.push_back({.position = {static_cast<f32>(x), 0.0f, static_cast<f32>(y)}});
    }
    for (u32 y = 0; y + 1 < n; ++y) {
        for (u32 x = 0; x + 1 < n; ++x) {
            const u32 i = y * n + x;
            grid.indices.insert(grid.indices.end(), {i, i + n, i + 1, i + 1, i + n, i + n + 1});
        }
    }
    CHECK(asset::simplify_indices(grid, 100000) == grid.indices);
    const auto small = asset::simplify_indices(grid, 1000);
    CHECK(small.size() / 3u <= 1250u);
    CHECK_FALSE(small.empty());
    CHECK(std::ranges::all_of(small, [&](u32 i) { return i < grid.vertices.size(); }));
}
