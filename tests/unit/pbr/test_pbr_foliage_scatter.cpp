// ECR-G03 CPU scatter: byte-identical output for the same inputs, every placement rule holds,
// max_instances caps the count and the output is sorted by species (ranges match).
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/render/foliage.hpp"
#include "yunreal/render/terrain_clipmap.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

using namespace yr;
namespace fo = yr::render::foliage;

namespace {

constexpr u32 kSamples = 129;
constexpr f32 kSpacing = 1.0f;
constexpr f32 kExtent = (kSamples - 1) * kSpacing;
const std::array<f32, 3> kOrigin{-64.0f, 2.0f, 10.0f};

struct Fixture {
    std::vector<f32> heights;
    std::vector<u8> splat;
    ecs::FoliageField field;

    Fixture() {
        // Flat west half, steep (normal.y ~ 0.45) east half; gentle rise along z for the height rule.
        heights.resize(static_cast<usize>(kSamples) * kSamples);
        for (u32 z = 0; z < kSamples; ++z) {
            for (u32 x = 0; x < kSamples; ++x) {
                heights[z * kSamples + x] = (x < 64u ? 0.0f : 2.0f * static_cast<f32>(x - 64u)) + 0.05f * static_cast<f32>(z);
            }
        }
        // Splat layer 0 covers the south half (v < 0.5), layer 1 the north half.
        splat.resize(32u * 32u * 4u, 0u);
        for (u32 y = 0; y < 32u; ++y) {
            for (u32 x = 0; x < 32u; ++x) splat[(y * 32u + x) * 4u + (y < 16u ? 0u : 1u)] = 255u;
        }
        ecs::FoliageSpecies grass{.mesh = "grass.glb", .density_per_m2 = 0.5f, .min_scale = 0.7f, .max_scale = 1.3f,
                                  .min_height_m = 2.0f, .max_height_m = 6.0f, .min_normal_y = 0.8f,
                                  .splat_layer = 0, .min_splat_weight = 0.5f};
        ecs::FoliageSpecies rock{.mesh = "rock.glb", .density_per_m2 = 0.05f, .min_normal_y = 0.0f};
        field = {.species = {grass, rock}, .seed = 42};
    }

    fo::ScatterResult run() const {
        const fo::SplatView view{.rgba = splat, .width = 32, .height = 32};
        return fo::scatter_foliage(field, {.heights = heights, .width = kSamples, .depth = kSamples,
                                           .spacing_m = kSpacing, .origin = kOrigin},
                                   std::span(&view, 1u));
    }
};

f32 height_at(const Fixture& f, f32 x, f32 z) {
    return render::terrain::sample_heightfield(f.heights, kSamples, kSamples, kSpacing, x, z);
}

} // namespace

TEST_CASE("Foliage scatter is deterministic and byte-identical", "[pbr][foliage][scatter]") {
    Fixture fx;
    const auto a = fx.run();
    const auto b = fx.run();
    REQUIRE(a.instances.size() > 1000u);
    REQUIRE(a.instances.size() == b.instances.size());
    CHECK(std::memcmp(a.instances.data(), b.instances.data(), a.instances.size() * sizeof(a.instances[0])) == 0);
    CHECK(a.ranges == b.ranges);
    fx.field.seed = 43;
    const auto c = fx.run();
    CHECK((c.instances.size() != a.instances.size() ||
           std::memcmp(a.instances.data(), c.instances.data(), a.instances.size() * sizeof(a.instances[0])) != 0));
}

TEST_CASE("Foliage scatter obeys height, slope, splat and range rules", "[pbr][foliage][scatter]") {
    Fixture fx;
    const auto r = fx.run();
    REQUIRE(r.ranges.size() == 2u);
    CHECK(r.ranges[0][0] == 0u);
    CHECK(r.ranges[1][0] == r.ranges[0][1]);
    CHECK(r.ranges[0][1] + r.ranges[1][1] == r.instances.size());
    CHECK(r.ranges[0][1] > 500u);
    CHECK(r.ranges[1][1] > 200u);
    u32 violations = 0;
    u32 rocks_on_slope = 0;
    for (usize i = 0; i < r.instances.size(); ++i) {
        const auto& in = r.instances[i];
        const ecs::FoliageSpecies& sp = fx.field.species[in.species];
        const f32 lx = in.position[0] - kOrigin[0];
        const f32 lz = in.position[2] - kOrigin[2];
        const bool expected_species = i < r.ranges[0][1] ? in.species == 0u : in.species == 1u;
        const bool inside = lx >= 0.0f && lx < kExtent && lz >= 0.0f && lz < kExtent;
        const bool on_ground = std::abs(in.position[1] - (kOrigin[1] + height_at(fx, lx, lz))) < 1e-4f;
        const f32 gx = (height_at(fx, lx + kSpacing, lz) - height_at(fx, lx - kSpacing, lz)) / (2.0f * kSpacing);
        const f32 gz = (height_at(fx, lx, lz + kSpacing) - height_at(fx, lx, lz - kSpacing)) / (2.0f * kSpacing);
        const f32 normal_y = 1.0f / std::sqrt(gx * gx + gz * gz + 1.0f);
        const bool slope_ok = normal_y >= sp.min_normal_y;
        const bool height_ok = in.position[1] >= sp.min_height_m && in.position[1] <= sp.max_height_m;
        const bool scale_ok = in.scale >= sp.min_scale && in.scale <= sp.max_scale;
        bool splat_ok = true;
        if (sp.splat_layer >= 0) {
            const auto px = std::min(static_cast<u32>(lx / kExtent * 32.0f), 31u);
            const auto py = std::min(static_cast<u32>(lz / kExtent * 32.0f), 31u);
            splat_ok = fx.splat[(py * 32u + px) * 4u + static_cast<u32>(sp.splat_layer)] / 255.0f >= sp.min_splat_weight;
        }
        violations += (expected_species && inside && on_ground && slope_ok && height_ok && scale_ok && splat_ok) ? 0u : 1u;
        rocks_on_slope += (in.species == 1u && normal_y < 0.8f) ? 1u : 0u;
    }
    CHECK(violations == 0u);
    CHECK(rocks_on_slope > 0u); // min_normal_y 0 allows the steep half
}

TEST_CASE("Foliage scatter respects max_instances and the area rectangle", "[pbr][foliage][scatter]") {
    Fixture fx;
    const auto full = fx.run();
    fx.field.max_instances = 1000;
    const auto capped = fx.run();
    const auto again = fx.run();
    REQUIRE(full.instances.size() > 1000u);
    CHECK(capped.instances.size() == 1000u);
    CHECK(capped.ranges[0][1] + capped.ranges[1][1] == 1000u);
    CHECK(std::memcmp(capped.instances.data(), again.instances.data(), 1000u * sizeof(capped.instances[0])) == 0);
    fx.field.max_instances = 500000;
    fx.field.area_min = {10.0f, 20.0f};
    fx.field.area_max = {30.0f, 50.0f};
    const auto area = fx.run();
    REQUIRE(!area.instances.empty());
    for (const auto& in : area.instances) {
        const f32 lx = in.position[0] - kOrigin[0];
        const f32 lz = in.position[2] - kOrigin[2];
        CHECK((lx >= 10.0f && lx < 30.0f && lz >= 20.0f && lz < 50.0f));
    }
}

TEST_CASE("Foliage scatter leaves holes empty and keeps every other instance", "[pbr][foliage][scatter][holes]") {
    Fixture fx;
    const auto all = fx.run();
    const std::array<std::array<f32, 4>, 2> holes{{{10.0f, 20.0f, 40.0f, 50.0f}, {100.0f, 0.0f, 128.0f, 8.0f}}};
    const fo::SplatView view{.rgba = fx.splat, .width = 32, .height = 32};
    const auto cut = fo::scatter_foliage(fx.field, {.heights = fx.heights, .width = kSamples, .depth = kSamples,
                                                    .spacing_m = kSpacing, .origin = kOrigin, .holes = holes},
                                         std::span(&view, 1u));
    const auto inside = [&](const render::FoliageInstance& i) {
        const f32 x = i.position[0] - kOrigin[0];
        const f32 z = i.position[2] - kOrigin[2];
        return std::ranges::any_of(holes, [&](const auto& r) { return x >= r[0] && z >= r[1] && x < r[2] && z < r[3]; });
    };
    // Fixed draws per grid cell: the cut scatter is the full one minus the instances in the holes.
    std::vector<render::FoliageInstance> want;
    for (const auto& i : all.instances) {
        if (!inside(i)) want.push_back(i);
    }
    REQUIRE(want.size() + 100u < all.instances.size());
    REQUIRE(cut.instances.size() == want.size());
    CHECK(std::memcmp(cut.instances.data(), want.data(), want.size() * sizeof(want[0])) == 0);
    CHECK(std::ranges::none_of(cut.instances, inside));
}

TEST_CASE("Foliage placements are kept exactly, skip the rules and are never thinned", "[pbr][foliage][scatter][placements]") {
    Fixture fx;
    const auto before = fx.run();
    // Grass (species 0): one on the steep east half (slope/height/splat rules would reject it),
    // one 0.5 m above the surface. Rock (species 1): placed relative to the terrain origin.
    fx.field.species[0].placements = {{.position = {100.0f, 0.0f, 100.0f}, .yaw_deg = 90.0f, .scale = 3.0f},
                                      {.position = {10.0f, 0.5f, 12.0f}, .yaw_deg = -90.0f, .scale = 0.5f},
                                      {.position = {5.0f, 0.0f, std::nanf("")}},   // non-finite: skipped
                                      {.position = {6.0f, 0.0f, 6.0f}, .scale = 0.0f}}; // scale <= 0: skipped
    fx.field.species[1].placements_on_terrain = false;
    fx.field.species[1].placements = {{.position = {20.0f, 7.0f, 30.0f}}};
    const auto with = fx.run();
    REQUIRE(with.instances.size() == before.instances.size() + 3u);
    CHECK(with.ranges[0][1] == before.ranges[0][1] + 2u);
    CHECK(with.ranges[1][1] == before.ranges[1][1] + 1u);
    const auto find = [&](f32 lx, f32 lz) -> const render::FoliageInstance* {
        for (const auto& in : with.instances) {
            if (in.position[0] == kOrigin[0] + lx && in.position[2] == kOrigin[2] + lz) return &in;
        }
        return nullptr;
    };
    const auto* a = find(100.0f, 100.0f);
    const auto* b = find(10.0f, 12.0f);
    const auto* c = find(20.0f, 30.0f);
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    REQUIRE(c != nullptr);
    CHECK(a->species == 0u);
    CHECK(a->scale == 3.0f);
    CHECK(std::abs(a->yaw - 1.5707963f) < 1e-5f);
    CHECK(std::abs(a->position[1] - (kOrigin[1] + height_at(fx, 100.0f, 100.0f))) < 1e-4f);
    CHECK(std::abs(b->yaw - 4.7123890f) < 1e-5f); // -90 deg wraps to 270
    CHECK(std::abs(b->position[1] - (kOrigin[1] + height_at(fx, 10.0f, 12.0f) + 0.5f)) < 1e-4f);
    CHECK(c->species == 1u);
    CHECK(c->position[1] == kOrigin[1] + 7.0f);
    // Ranges stay sorted by species with the placements inside their species' range.
    for (usize i = 0; i < with.instances.size(); ++i) {
        CHECK(with.instances[i].species == (i < with.ranges[0][1] ? 0u : 1u));
    }

    // max_instances thins the scatter only: the 3 placements survive any budget, even 2.
    fx.field.max_instances = 100;
    const auto capped = fx.run();
    CHECK(capped.instances.size() == 100u);
    CHECK(std::ranges::count_if(capped.instances, [&](const auto& in) {
              return (in.scale == 3.0f || in.scale == 0.5f || in.position[1] == kOrigin[1] + 7.0f);
          }) >= 3);
    fx.field.max_instances = 2;
    const auto tiny = fx.run();
    CHECK(tiny.instances.size() == 3u);

    // Placements only (density 0) and an empty area keep exactly the placements.
    fx.field.max_instances = 500000;
    fx.field.species[0].density_per_m2 = 0.0f;
    fx.field.species[1].density_per_m2 = 0.0f;
    const auto only = fx.run();
    CHECK(only.instances.size() == 3u);
    fx.field.species[0].density_per_m2 = 0.5f;
    fx.field.area_min = {10.0f, 10.0f};
    fx.field.area_max = {10.0f, 30.0f};
    CHECK(fx.run().instances.size() == 3u);
}

TEST_CASE("Foliage scatter reports the density max_instances cut per species", "[pbr][foliage][scatter][budget]") {
    Fixture fx;
    const auto full = fx.run();
    REQUIRE(full.budget.size() == 2u);
    for (usize s = 0; s < 2u; ++s) { // enough budget: everything requested is kept
        CHECK(full.budget[s].kept == full.ranges[s][1]);
        CHECK(full.budget[s].requested == full.budget[s].kept);
    }
    // 128 x 128 m at 0.5/m^2 = 8192 grass cells > 4 x 1000: the grass grid is coarsened, then both
    // species are thinned to 1000 together. The report still sees the full request.
    fx.field.max_instances = 1000;
    const auto cut = fx.run();
    REQUIRE(cut.budget.size() == 2u);
    CHECK(cut.budget[0].kept + cut.budget[1].kept == 1000u);
    for (usize s = 0; s < 2u; ++s) {
        CHECK(cut.budget[s].kept == cut.ranges[s][1]);
        CHECK(cut.budget[s].kept < cut.budget[s].requested);
    }
    CHECK(cut.budget[1].requested == full.budget[1].requested); // rock: same grid, exact count
    const f64 grass_ratio = static_cast<f64>(cut.budget[0].requested) / static_cast<f64>(full.budget[0].requested);
    CHECK(std::abs(grass_ratio - 1.0) < 0.1); // grass: estimated from the coarse grid
    // Placements are not part of the scatter budget.
    fx.field.species[1].placements = {{.position = {5.0f, 0.0f, 5.0f}}};
    const auto placed = fx.run();
    CHECK(placed.budget[1].kept + placed.budget[0].kept == 999u);
    CHECK(placed.ranges[1][1] == placed.budget[1].kept + 1u);
}

TEST_CASE("Foliage ground_radius_m sits slope instances on the lowest footprint height, sink_m buries them",
          "[pbr][foliage][scatter][ground]") {
    Fixture f;
    const fo::ScatterResult plain = f.run();
    f.field.species[1].ground_radius_m = 1.5f;
    f.field.species[1].sink_m = 0.25f;
    const fo::ScatterResult grounded = f.run();
    // Same candidates (the rules do not depend on the grounding), only the rock heights change.
    REQUIRE(grounded.instances.size() == plain.instances.size());
    u32 lowered_on_slope = 0;
    for (usize i = 0; i < plain.instances.size(); ++i) {
        const render::FoliageInstance& a = plain.instances[i];
        const render::FoliageInstance& b = grounded.instances[i];
        REQUIRE(a.species == b.species);
        CHECK(a.position[0] == b.position[0]);
        CHECK(a.position[2] == b.position[2]);
        if (a.species == 0u) {
            CHECK(a.position[1] == b.position[1]); // grass keeps the pivot height
            continue;
        }
        const f32 lx = b.position[0] - kOrigin[0];
        const f32 lz = b.position[2] - kOrigin[2];
        const f32 r = 1.5f * b.scale;
        f32 low = height_at(f, lx, lz);
        for (u32 k = 0; k < 8u; ++k) {
            const f32 ang = static_cast<f32>(k) * 0.78539816f;
            low = std::min(low, height_at(f, std::clamp(lx + r * std::cos(ang), 0.0f, kExtent),
                                          std::clamp(lz + r * std::sin(ang), 0.0f, kExtent)));
        }
        CHECK(std::abs(b.position[1] - (kOrigin[1] + low - 0.25f * b.scale)) < 1e-4f);
        CHECK(b.position[1] < a.position[1]); // never above the pivot height
        lowered_on_slope += (a.position[1] - b.position[1] > 0.25f * b.scale + 0.5f) ? 1u : 0u;
    }
    CHECK(lowered_on_slope > 0u); // the steep half (2 m per m) drops rocks well below their pivot
}

TEST_CASE("Foliage species area_min/max limit only that species' scatter", "[pbr][foliage][scatter][area]") {
    Fixture f;
    const fo::ScatterResult plain = f.run();
    f.field.species[1].area_min = {10.0f, 20.0f};
    f.field.species[1].area_max = {60.0f, 90.0f};
    const fo::ScatterResult limited = f.run();
    REQUIRE(limited.ranges[0][1] == plain.ranges[0][1]); // the other species is untouched
    for (u32 i = 0; i < plain.ranges[0][1]; ++i) {
        CHECK(std::memcmp(&plain.instances[plain.ranges[0][0] + i], &limited.instances[limited.ranges[0][0] + i],
                          sizeof(render::FoliageInstance)) == 0);
    }
    REQUIRE(limited.ranges[1][1] > 0u);
    CHECK(limited.ranges[1][1] < plain.ranges[1][1]);
    for (u32 i = 0; i < limited.ranges[1][1]; ++i) {
        const render::FoliageInstance& in = limited.instances[limited.ranges[1][0] + i];
        const f32 lx = in.position[0] - kOrigin[0];
        const f32 lz = in.position[2] - kOrigin[2];
        CHECK(lx >= 10.0f);
        CHECK(lx < 60.0f);
        CHECK(lz >= 20.0f);
        CHECK(lz < 90.0f);
    }
}
