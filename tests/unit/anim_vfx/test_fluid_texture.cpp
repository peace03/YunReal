// Phase I-4 fluid texture bake: deterministic, looping, tiling ink, viscosity matters; the solver it
// shares with the VFX flipbooks still bakes the bytes it did before the split.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/render/fluid_texture.hpp"
#include "yunreal/render/vfx_flipbook.hpp"

#include <cmath>
#include <span>

namespace {

using yr::f64;
using yr::u32;
using yr::u64;
using yr::u8;
using yr::usize;
using yr::render::bake_fluid_texture;
using yr::render::FluidTextureImage;

u64 fnv(std::span<const u8> bytes) {
    u64 h = 1469598103934665603ull;
    for (const u8 b : bytes) {
        h ^= b;
        h *= 1099511628211ull;
    }
    return h;
}

const std::vector<u8>& frame(const FluidTextureImage& i, u32 f) { return i.levels[static_cast<usize>(f) * i.mips]; }

f64 delta(const std::vector<u8>& a, const std::vector<u8>& b, u32 channel) {
    f64 sum = 0.0;
    for (usize i = channel; i < a.size(); i += 4u) sum += std::abs(int(a[i]) - int(b[i]));
    return sum / static_cast<f64>(a.size() / 4u);
}

/// Mean step between neighbours: high = fine curls.
f64 detail(const std::vector<u8>& a, u32 n) {
    f64 sum = 0.0;
    for (u32 y = 0; y < n; ++y) {
        for (u32 x = 0; x + 1u < n; ++x) sum += std::abs(int(a[(y * n + x) * 4u]) - int(a[(y * n + x + 1u) * 4u]));
    }
    return sum / (n * (n - 1u));
}

} // namespace

TEST_CASE("VFX flipbooks are byte-identical after the solver moved to fluid_sim.hpp", "[vfx][flipbook][fluid]") {
#ifdef NDEBUG // the hashes were taken from the optimized build before the change
    CHECK(fnv(yr::render::bake_vfx_flipbook("fire", 32, 7)->rgba) == 0x41f09c0a00dbe834ull);
    CHECK(fnv(yr::render::bake_vfx_flipbook("smoke", 32, 7)->rgba) == 0x514cc701c12236aull);
#else
    SKIP("Reference hashes exist for the optimized build only");
#endif
}

TEST_CASE("Fluid texture: deterministic, loops, tiles and reacts to viscosity", "[vfx][fluid]") {
    const auto thin = bake_fluid_texture({.source = "ink", .viscosity = 0.0f, .resolution = 32, .seed = 3});
    REQUIRE(thin.has_value());
    CHECK(thin->resolution == 32u);
    REQUIRE(thin->levels.size() == static_cast<usize>(yr::render::kFluidTextureFrames) * thin->mips);
    REQUIRE(frame(*thin, 0).size() == 32u * 32u * 4u);
    const auto twice = bake_fluid_texture({.source = "ink", .viscosity = 0.0f, .resolution = 32, .seed = 3});
    REQUIRE(twice.has_value());
    CHECK((twice->levels == thin->levels));

    // The wrap 63 -> 0 is no bigger a step than the others.
    f64 largest = 0.0;
    for (u32 f = 0; f + 1u < yr::render::kFluidTextureFrames; ++f) largest = std::max(largest, delta(frame(*thin, f), frame(*thin, f + 1u), 0));
    CHECK(largest > 0.0);
    CHECK(delta(frame(*thin, yr::render::kFluidTextureFrames - 1u), frame(*thin, 0), 0) <= largest * 1.5);

    // Ink tiles: the step across the border is an ordinary step.
    const auto& a = frame(*thin, 10);
    f64 seam = 0.0;
    for (u32 y = 0; y < 32u; ++y) seam += std::abs(int(a[y * 32u * 4u]) - int(a[(y * 32u + 31u) * 4u]));
    CHECK(seam / 32.0 < detail(a, 32) * 2.5 + 1.0);

    const auto thick = bake_fluid_texture({.source = "ink", .viscosity = 1.0f, .resolution = 32, .seed = 3});
    REQUIRE(thick.has_value());
    CHECK(detail(frame(*thick, 20), 32) < detail(frame(*thin, 20), 32));
    const auto other = bake_fluid_texture({.source = "ink", .viscosity = 0.0f, .resolution = 32, .seed = 4});
    REQUIRE(other.has_value());
    CHECK_FALSE((other->levels == thin->levels));

    CHECK_FALSE(bake_fluid_texture({.source = "lava"}).has_value());
    CHECK_FALSE(bake_fluid_texture({.resolution = 100}).has_value());
}

TEST_CASE("Fluid texture: a plume stays inside its card", "[vfx][fluid]") {
    const auto smoke = bake_fluid_texture({.source = "smoke", .viscosity = 0.1f, .resolution = 32, .seed = 0});
    REQUIRE(smoke.has_value());
    f64 inside = 0.0;
    int border = 0;
    for (u32 f = 0; f < yr::render::kFluidTextureFrames; f += 9u) {
        const auto& a = frame(*smoke, f);
        for (u32 i = 0; i < 32u; ++i) {
            for (const u32 t : {i, 31u * 32u + i, i * 32u, i * 32u + 31u}) border = std::max(border, int(a[t * 4u + 1u]));
        }
        for (usize i = 1; i < a.size(); i += 4u) inside += a[i];
    }
    CHECK(inside > 0.0);
    CHECK(border <= 8);
}
