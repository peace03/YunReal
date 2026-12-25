// Phase H-d: trim-sheet visuals of a modular level (merged mesh, untouched colliders, decals).
#include "yunreal/level_gen/dungeon_generator.hpp"
#include "yunreal/level_gen/trim_level.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>

using namespace yr;
using namespace yr::level_gen;

namespace {

asset::TrimSheet sample_sheet() {
    auto sheet = asset::load_trim_sheet(std::filesystem::path(YR_TRIM_SHEETS_DIR) / "industrial" / "trim_sheet.json");
    REQUIRE(sheet.has_value());
    return *sheet;
}

usize count(const ecs::SceneDocument& doc, auto&& pick) {
    return static_cast<usize>(std::ranges::count_if(doc.entities, [&](const auto& e) { return e.components && pick(*e.components); }));
}

} // namespace

TEST_CASE("trim level: every face keeps the sheet's density for many layouts", "[level_gen][trim][phase-hd]") {
    const auto sheet = sample_sheet();
    for (u64 seed = 1; seed <= 12; ++seed) {
        for (const char* ceiling : {"solid", "open"}) {
            GeneratorConfig cfg{.seed = seed, .room_count = 12, .ceiling_mode = ceiling};
            if (seed % 3 == 0) {
                cfg.unit_size_m = 3.1f;
                cfg.room_height_m = 2.7f;
            }
            auto layout = generate_modular_level(cfg);
            REQUIRE(layout.has_value());
            auto mesh = build_trim_mesh(*layout, cfg, sheet);
            if (!mesh) FAIL(mesh.error().message);
            const auto s = asset::measure_trim_mesh(*mesh, sheet);
            INFO("seed " << seed << " " << ceiling << " min " << s.density_min << " max " << s.density_max);
            CHECK(s.outside_strip == 0);
            CHECK(s.density_min == Catch::Approx(512.0f).epsilon(2e-3));
            CHECK(s.density_max == Catch::Approx(512.0f).epsilon(2e-3));
            for (const auto& [id, area] : s.area_m2) {
                if (std::string_view(ceiling) == "solid") CHECK(area > 0.0f); // every role is used
            }
            // Winding matches the stored normal (single-sided material).
            u32 flipped = 0;
            for (usize i = 0; i + 2 < mesh->indices.size(); i += 3) {
                const auto& a = mesh->vertices[mesh->indices[i]];
                const auto& b = mesh->vertices[mesh->indices[i + 1]];
                const auto& c = mesh->vertices[mesh->indices[i + 2]];
                f64 e[3], f[3];
                for (usize k = 0; k < 3; ++k) {
                    e[k] = static_cast<f64>(b.position[k]) - a.position[k];
                    f[k] = static_cast<f64>(c.position[k]) - a.position[k];
                }
                const f64 d = (e[1] * f[2] - e[2] * f[1]) * a.normal[0] + (e[2] * f[0] - e[0] * f[2]) * a.normal[1] +
                              (e[0] * f[1] - e[1] * f[0]) * a.normal[2];
                flipped += d < 0.0 ? 1u : 0u;
            }
            CHECK(flipped == 0);
        }
    }
}

TEST_CASE("trim level: visuals swap to one draw, colliders and lights stay", "[level_gen][trim][phase-hd]") {
    const auto sheet = sample_sheet();
    GeneratorConfig cfg{.seed = 42, .room_count = 10};
    cfg.beacon_material = "beacon.yun.mat.json";
    auto layout = generate_modular_level(cfg);
    REQUIRE(layout.has_value());
    auto before = build_scene_document(*layout, cfg);
    REQUIRE(before.has_value());
    auto after = *before;
    const TrimSceneOptions options{.mesh = "level.glb", .material = "sheet.yun.mat.json", .albedo = "a.jpg",
                                   .normal = "n.jpg", .decal_density = 0.5f, .surface_detail = 0.7f};
    auto report = apply_trim_visuals(after, *layout, sheet, options);
    REQUIRE(report.has_value());
    const auto collider = [](const ecs::SceneComponents& c) { return c.collider.has_value(); };
    const auto light = [](const ecs::SceneComponents& c) { return c.point_light.has_value(); };
    const auto mesh = [](const ecs::SceneComponents& c) { return c.mesh_renderer.has_value(); };
    const auto decal = [](const ecs::SceneComponents& c) { return c.decal.has_value(); };
    CHECK(count(after, collider) == count(*before, collider));
    CHECK(count(after, light) == count(*before, light));
    CHECK(count(after, mesh) == 2); // merged shell + goal beacon
    CHECK(count(*before, mesh) == report->removed_mesh_entities + 1);
    CHECK(report->decals > 10);
    CHECK(count(after, decal) == report->decals);
    CHECK(count(after, [](const auto& c) { return c.post_process_volume && c.post_process_volume->surface_detail == 0.7f; }) == 1);

    auto again = *before;
    REQUIRE(apply_trim_visuals(again, *layout, sheet, options).has_value());
    REQUIRE(again.entities.size() == after.entities.size());
    for (usize i = 0; i < again.entities.size(); ++i) { // deterministic placement
        CHECK(again.entities[i].components->transform->position == after.entities[i].components->transform->position);
    }
    TrimSceneOptions bad = options;
    bad.decal_density = 1.5f;
    CHECK_FALSE(apply_trim_visuals(again, *layout, sheet, bad).has_value());

    auto partial = sheet;
    std::erase_if(partial.strips, [](const auto& s) { return s.role == "pipe"; });
    CHECK_FALSE(build_trim_mesh(*layout, cfg, partial).has_value());
}
