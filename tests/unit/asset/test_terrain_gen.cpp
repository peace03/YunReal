// Terrain recipe generator (terrain.generate): height ops, erosion, the .r16 round trip and the
// splat / macro / detail-normal maps of the layer rules.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/heightmap.hpp"
#include "yunreal/asset/terrain_gen.hpp"
#include "test_temp.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

using namespace yr;

namespace {

asset::TerrainGenSpec base_spec(u32 n = 129, f32 spacing = 2.0f) {
    asset::TerrainGenSpec s;
    s.width = n;
    s.height = n;
    s.sample_spacing_m = spacing;
    s.origin = {-0.5f * static_cast<f32>(n - 1) * spacing, -0.5f * static_cast<f32>(n - 1) * spacing};
    return s;
}

/// Height at world (x, z) by the nearest sample.
f32 at(const asset::TerrainHeightField& f, f32 x, f32 z) {
    const auto i = static_cast<usize>(std::lround((x - f.origin[0]) / f.sample_spacing_m));
    const auto j = static_cast<usize>(std::lround((z - f.origin[1]) / f.sample_spacing_m));
    return f.heights[j * f.width + i];
}

asset::TerrainGenOp op(const char* type) {
    asset::TerrainGenOp o;
    o.type = type;
    return o;
}

f32 max_slope(const asset::TerrainHeightField& f) {
    f32 m = 0.0f;
    for (u32 z = 0; z < f.height; ++z) {
        for (u32 x = 0; x + 1 < f.width; ++x) {
            const usize i = static_cast<usize>(z) * f.width + x;
            m = std::max(m, std::abs(f.heights[i + 1] - f.heights[i]) / f.sample_spacing_m);
        }
    }
    return m;
}

} // namespace

TEST_CASE("terrain recipe: noise is deterministic per seed and the distance ramp keeps the centre flat",
          "[asset][terrain_gen]") {
    auto spec = base_spec();
    auto n = op("noise");
    n.amplitude_m = 20.0f;
    n.feature_size_m = 40.0f;
    n.inner_m = 30.0f;
    n.outer_m = 90.0f;
    spec.ops = {n};
    const auto a = asset::generate_terrain_heights(spec);
    const auto b = asset::generate_terrain_heights(spec);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    CHECK(a->heights == b->heights);
    CHECK(at(*a, 0.0f, 0.0f) == 0.0f);       // inside inner_m: untouched
    CHECK(at(*a, 10.0f, -20.0f) == 0.0f);
    CHECK(a->max_height_m - a->min_height_m > 10.0f); // the rim has relief
    spec.seed = 2;
    const auto c = asset::generate_terrain_heights(spec);
    REQUIRE(c.has_value());
    CHECK(c->heights != a->heights);
}

TEST_CASE("terrain recipe: mountain, flatten, basin and path shape the field", "[asset][terrain_gen]") {
    auto spec = base_spec();
    auto m = op("mountain");
    m.center = {60.0f, 0.0f};
    m.radius_m = 60.0f;
    m.height_m = 80.0f;
    auto flat = op("flatten");
    flat.center = {-60.0f, -60.0f};
    flat.radius_m = 15.0f;
    flat.falloff_m = 10.0f;
    flat.height_m = 3.0f;
    auto lake = op("basin");
    lake.points = {{-100.0f, 40.0f}, {-40.0f, 40.0f}, {-40.0f, 100.0f}, {-100.0f, 100.0f}};
    lake.height_m = 0.0f;
    lake.depth_m = 6.0f;
    lake.falloff_m = 10.0f;
    spec.ops = {m, flat, lake};
    auto f = asset::generate_terrain_heights(spec);
    REQUIRE(f.has_value());
    CHECK(at(*f, 60.0f, 0.0f) == Catch::Approx(80.0f).margin(0.01));
    CHECK(at(*f, 60.0f, 70.0f) == 0.0f); // outside the radius
    CHECK(at(*f, -60.0f, -60.0f) == Catch::Approx(3.0f));
    CHECK(at(*f, -60.0f, -72.0f) == Catch::Approx(3.0f).margin(1.0)); // inside the falloff band
    CHECK(at(*f, -70.0f, 70.0f) == Catch::Approx(-6.0f));            // deep inside the lake
    CHECK(at(*f, -42.0f, 70.0f) < 0.0f);                              // shore slope under water
    CHECK(at(*f, -42.0f, 70.0f) > -6.0f);

    // A path across the mountain flank follows the line's own heights, 1 m sunk.
    auto spec2 = base_spec();
    spec2.ops = {m};
    auto path = op("path");
    path.points = {{20.0f, -40.0f}, {20.0f, 40.0f}};
    path.width_m = 4.0f;
    path.depth_m = 1.0f;
    path.falloff_m = 2.0f;
    spec2.ops.push_back(path);
    const auto before = asset::generate_terrain_heights(base_spec() /*flat*/);
    auto with_path = asset::generate_terrain_heights(spec2);
    REQUIRE(with_path.has_value());
    REQUIRE(before.has_value());
    spec2.ops.pop_back();
    const auto no_path = asset::generate_terrain_heights(spec2);
    REQUIRE(no_path.has_value());
    // On the line ends the path sits 1 m below the mountain surface there.
    CHECK(at(*with_path, 20.0f, -40.0f) == Catch::Approx(at(*no_path, 20.0f, -40.0f) - 1.0f).margin(0.05));
    // Midway the path is the straight line between its end heights, not the bulging flank.
    const f32 mid_line = 0.5f * (at(*no_path, 20.0f, -40.0f) + at(*no_path, 20.0f, 40.0f)) - 1.0f;
    CHECK(at(*with_path, 20.0f, 0.0f) == Catch::Approx(mid_line).margin(0.05));
    CHECK(at(*no_path, 20.0f, 0.0f) > mid_line + 10.0f);
}

TEST_CASE("terrain recipe: hydraulic and thermal erosion carve and relax", "[asset][terrain_gen]") {
    auto spec = base_spec(129, 4.0f);
    auto m = op("mountain");
    m.radius_m = 200.0f;
    m.height_m = 150.0f;
    m.ridged = 0.6f;
    m.feature_size_m = 80.0f;
    spec.ops = {m};
    const auto raw = asset::generate_terrain_heights(spec);
    REQUIRE(raw.has_value());

    auto erode = op("erode");
    erode.droplets = 20000;
    spec.ops.push_back(erode);
    const auto eroded = asset::generate_terrain_heights(spec);
    REQUIRE(eroded.has_value());
    f64 changed = 0.0;
    for (usize i = 0; i < raw->heights.size(); ++i) changed += std::abs(raw->heights[i] - eroded->heights[i]);
    CHECK(changed / static_cast<f64>(raw->heights.size()) > 0.05); // material moved
    CHECK(*std::ranges::max_element(eroded->flow) == Catch::Approx(1.0f)); // flow normalized to 0..1
    CHECK(*std::ranges::max_element(raw->flow) == 0.0f);

    spec.ops = {m};
    auto thermal = op("thermal");
    thermal.iterations = 200;
    thermal.talus_deg = 20.0f;
    spec.ops.push_back(thermal);
    const auto relaxed = asset::generate_terrain_heights(spec);
    REQUIRE(relaxed.has_value());
    CHECK(max_slope(*relaxed) < max_slope(*raw));
    f64 sum_raw = 0.0, sum_relaxed = 0.0;
    for (usize i = 0; i < raw->heights.size(); ++i) {
        sum_raw += raw->heights[i];
        sum_relaxed += relaxed->heights[i];
    }
    CHECK(sum_relaxed == Catch::Approx(sum_raw).epsilon(1e-4)); // mass conserving
}

TEST_CASE("terrain recipe: invalid recipes are refused", "[asset][terrain_gen]") {
    auto spec = base_spec();
    spec.ops = {op("volcano")};
    CHECK_FALSE(asset::generate_terrain_heights(spec).has_value());
    spec = base_spec();
    spec.width = asset::kTerrainGenMaxSamples + 1;
    CHECK_FALSE(asset::generate_terrain_heights(spec).has_value());
    spec = base_spec();
    auto p = op("path");
    p.points = {{0.0f, 0.0f}};
    spec.ops = {p};
    CHECK_FALSE(asset::generate_terrain_heights(spec).has_value());
    spec = base_spec();
    auto n = op("noise");
    n.amplitude_m = std::nanf("");
    spec.ops = {n};
    CHECK_FALSE(asset::generate_terrain_heights(spec).has_value());
    spec = base_spec();
    spec.layers.push_back({.layer = 9});
    CHECK_FALSE(asset::generate_terrain_heights(spec).has_value());
}

TEST_CASE("terrain recipe: .r16 encoding round-trips through load_heightmap", "[asset][terrain_gen]") {
    auto spec = base_spec(65);
    auto m = op("mountain");
    m.radius_m = 50.0f;
    m.height_m = 40.0f;
    spec.base_height_m = -5.0f;
    spec.ops = {m};
    const auto f = asset::generate_terrain_heights(spec);
    REQUIRE(f.has_value());
    const auto r16 = asset::encode_terrain_r16(*f);
    CHECK(r16.height_offset == Catch::Approx(-5.0f));
    CHECK(r16.height_scale == Catch::Approx(40.0f).margin(0.01));
    const auto dir = yr::test::unique_temp_path("yr_test_terrain_gen");
    std::filesystem::create_directories(dir);
    {
        std::ofstream out(dir / "t.r16", std::ios::binary);
        out.write(reinterpret_cast<const char*>(r16.bytes.data()), static_cast<std::streamsize>(r16.bytes.size()));
    }
    const auto loaded = asset::load_heightmap(dir / "t.r16", 65, 65);
    REQUIRE(loaded.has_value());
    for (usize i = 0; i < f->heights.size(); i += 97) {
        CHECK(r16.height_offset + r16.height_scale * loaded->values[i] == Catch::Approx(f->heights[i]).margin(0.002));
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("terrain recipe: layer rules give splat weights, macro color and canopy normal", "[asset][terrain_gen]") {
    auto spec = base_spec(129, 2.0f);
    auto m = op("mountain");
    m.center = {64.0f, 0.0f};
    m.radius_m = 60.0f;
    m.height_m = 90.0f; // steep flanks
    spec.ops = {m};
    spec.map_size = 128;
    // Layer 0 forest (flat ground, green, canopy bumps), layer 2 rock (steep, grey), layer 5 high meadow.
    spec.layers = {{.layer = 0, .max_slope_deg = 30.0f, .color = {0.1f, 0.3f, 0.1f}, .color_noise = 0.0f, .bump_m = 2.0f},
                   {.layer = 2, .min_slope_deg = 30.0f, .color = {0.5f, 0.5f, 0.5f}, .color_noise = 0.0f},
                   {.layer = 5, .weight = 4.0f, .min_height_m = 85.0f, .max_slope_deg = 30.0f, .color = {0.8f, 0.7f, 0.3f}, .color_noise = 0.0f}};
    const auto f = asset::generate_terrain_heights(spec);
    REQUIRE(f.has_value());
    const auto maps = asset::build_terrain_maps(spec, *f, 64);
    REQUIRE(maps.has_value());
    REQUIRE(maps->splatmaps.size() == 2); // layer 5 lives in the second map
    CHECK(maps->macro_albedo.width == 128);
    CHECK(maps->preview.width == 64);
    auto px = [&](const asset::ImageRgba8& img, f32 x, f32 z, u32 c) {
        const u32 i = static_cast<u32>((x - f->origin[0]) / 256.0f * 128.0f);
        const u32 j = static_cast<u32>((z - f->origin[1]) / 256.0f * 128.0f);
        return img.pixels[(static_cast<usize>(j) * 128u + i) * 4u + c];
    };
    // Flat far corner: all forest, green macro color, bumpy detail normal.
    CHECK(px(maps->splatmaps[0], -100.0f, -100.0f, 0) == 255);
    CHECK(px(maps->splatmaps[0], -100.0f, -100.0f, 2) == 0);
    CHECK(px(maps->macro_albedo, -100.0f, -100.0f, 1) > px(maps->macro_albedo, -100.0f, -100.0f, 0));
    // Mountain flank (about 2 m rise per meter): rock, grey, flat detail normal.
    CHECK(px(maps->splatmaps[0], 30.0f, 0.0f, 2) == 255);
    CHECK(px(maps->macro_albedo, 30.0f, 0.0f, 0) == px(maps->macro_albedo, 30.0f, 0.0f, 1));
    CHECK(px(maps->macro_normal, 30.0f, 0.0f, 0) == 128);
    CHECK(px(maps->macro_normal, 30.0f, 0.0f, 2) == 255);
    // Summit: high meadow in the second map's G channel (layer 5).
    CHECK(px(maps->splatmaps[1], 64.0f, 0.0f, 1) > 128);
    CHECK(maps->layer_coverage[0] > maps->layer_coverage[2]);
    CHECK(maps->layer_coverage[1] == 0.0f);
    // The canopy bumps tilt some forest texels away from flat.
    u32 tilted = 0;
    for (usize i = 0; i < maps->macro_normal.pixels.size(); i += 4) {
        if (std::abs(static_cast<int>(maps->macro_normal.pixels[i]) - 128) > 8) ++tilted;
    }
    CHECK(tilted > 1000u);
}

TEST_CASE("terrain recipe: rule inside / outside polygons paint a path that tree gates skip", "[asset][terrain_gen]") {
    auto spec = base_spec(65, 2.0f);
    spec.map_size = 64;
    const std::vector<std::array<f32, 2>> path{{-40.0f, -4.0f}, {40.0f, -4.0f}, {40.0f, 4.0f}, {-40.0f, 4.0f}};
    asset::TerrainLayerRule forest{.layer = 0, .color = {0.1f, 0.3f, 0.1f}};
    forest.outside = {path};
    asset::TerrainLayerRule gravel{.layer = 3, .color = {0.5f, 0.5f, 0.5f}};
    gravel.inside = {path};
    spec.layers = {forest, gravel};
    const auto f = asset::generate_terrain_heights(spec);
    REQUIRE(f.has_value());
    const auto maps = asset::build_terrain_maps(spec, *f, 0);
    REQUIRE(maps.has_value());
    auto splat = [&](f32 x, f32 z, u32 c) {
        const u32 i = static_cast<u32>((x + 64.0f) / 128.0f * 64.0f);
        const u32 j = static_cast<u32>((z + 64.0f) / 128.0f * 64.0f);
        return maps->splatmaps[0].pixels[(static_cast<usize>(j) * 64u + i) * 4u + c];
    };
    CHECK(splat(0.0f, 0.0f, 3) == 255); // on the path: gravel only
    CHECK(splat(0.0f, 0.0f, 0) == 0);
    CHECK(splat(0.0f, 20.0f, 0) == 255); // off the path: forest only
    CHECK(splat(0.0f, 20.0f, 3) == 0);
    CHECK(splat(50.0f, 0.0f, 0) == 255); // past the path's end
    spec.layers[0].outside = {{{0.0f, 0.0f}, {1.0f, 1.0f}}}; // two points: not a polygon
    CHECK_FALSE(asset::generate_terrain_heights(spec).has_value());
}

TEST_CASE("terrain recipe: outside polygons keep a lake free of mountains and noise", "[asset][terrain_gen]") {
    auto spec = base_spec(129, 2.0f);
    const std::vector<std::array<f32, 2>> lake{{-128.0f, -128.0f}, {0.0f, -128.0f}, {0.0f, 128.0f}, {-128.0f, 128.0f}};
    auto m = op("mountain");
    m.center = {60.0f, 0.0f};
    m.radius_m = 120.0f;
    m.height_m = 100.0f;
    m.outside = {lake};
    m.outside_blend_m = 40.0f;
    auto n = op("noise");
    n.amplitude_m = 5.0f;
    n.feature_size_m = 30.0f;
    n.outside = {lake};
    spec.ops = {m, n};
    const auto f = asset::generate_terrain_heights(spec);
    REQUIRE(f.has_value());
    CHECK(at(*f, -10.0f, 0.0f) == 0.0f); // inside the lake polygon: untouched
    CHECK(at(*f, -60.0f, 40.0f) == 0.0f);
    CHECK(at(*f, 10.0f, 0.0f) > 0.0f);   // rising out of it ...
    CHECK(at(*f, 10.0f, 0.0f) < 0.3f * at(*f, 50.0f, 0.0f)); // ... gently over outside_blend_m
    CHECK(at(*f, 60.0f, 0.0f) == Catch::Approx(100.0f).margin(6.0f));
}

TEST_CASE("terrain recipe: noise bias lifts hills and warp_m roughens a lake shore", "[asset][terrain_gen]") {
    auto spec = base_spec(129, 2.0f);
    auto n = op("noise");
    n.amplitude_m = 10.0f;
    n.feature_size_m = 40.0f;
    n.bias = 1.0f;
    spec.ops = {n};
    const auto lifted = asset::generate_terrain_heights(spec);
    REQUIRE(lifted.has_value());
    CHECK(lifted->min_height_m >= 0.0f); // fbm >= -1, + 1 bias
    CHECK(lifted->max_height_m > 5.0f);

    auto lake = op("basin");
    lake.radius_m = 60.0f;
    lake.depth_m = 5.0f;
    lake.falloff_m = 4.0f;
    lake.height_m = -1.0f;
    spec.ops = {lake};
    const auto round = asset::generate_terrain_heights(spec);
    lake.warp_m = 15.0f;
    lake.feature_size_m = 30.0f;
    spec.ops = {lake};
    const auto rough = asset::generate_terrain_heights(spec);
    REQUIRE(round.has_value());
    REQUIRE(rough.has_value());
    // Along a circle just inside the round shore, the warped shore is sometimes dry, sometimes deep.
    int dry = 0, deep = 0;
    for (int a = 0; a < 72; ++a) {
        const f32 t = static_cast<f32>(a) * 0.0872665f;
        const f32 x = 56.0f * std::cos(t), z = 56.0f * std::sin(t);
        CHECK(at(*round, x, z) < -1.0f);
        if (at(*rough, x, z) > -0.99f) ++dry; // outside the warped polygon
        if (at(*rough, x, z) < -4.0f) ++deep;
    }
    CHECK(dry > 3);
    CHECK(deep > 3);
}
