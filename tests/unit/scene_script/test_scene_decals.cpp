// Item 176 scene.add_decals: procedural decals scattered on the terrain (slope filter, oriented to
// the terrain normal), placed with an explicit normal, or wrapped around a mesh.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/scene/scene_authoring.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

using Catch::Approx;
using yr::ecs::SceneDocument;
using yr::ecs::SceneEntityDesc;

namespace {

/// Local +Y (projection normal) and +Z (up along the surface) of an entity's Transform.
std::pair<yr::Vec3, yr::Vec3> axes_of(const SceneEntityDesc& e) {
    const yr::Mat4 r = yr::ecs::euler_yxz_deg_to_mat4(e.components->transform->rotation_euler_deg);
    return {yr::Vec3(r * yr::Vec4(0, 1, 0, 0)), yr::Vec3(r * yr::Vec4(0, 0, 1, 0))};
}

// A plane rising 1 m per meter toward +X (45 deg) for x > 0, flat for x <= 0.
std::optional<float> ramp(float x, float /*z*/) {
    return x > 0.0f ? x : 0.0f;
}

} // namespace

TEST_CASE("add_decals scatters on the terrain within the slope filter, facing the terrain normal",
          "[scene][authoring][decal]") {
    SceneDocument doc;
    yr::scene::DecalPlaceRequest req{.kind = "crack", .center = {20.0f, 0.0f, 0.0f}, .count = 12, .radius_m = 8.0f,
                                     .min_slope_deg = 30.0f, .max_slope_deg = 60.0f, .seed = 7};
    auto ids = yr::scene::add_decals(doc, req, ramp);
    REQUIRE(ids.has_value());
    REQUIRE(ids->size() == 12u);
    for (const auto& e : doc.entities) {
        REQUIRE(e.components->decal.has_value());
        CHECK(e.components->decal->kind == "crack");
        const auto& p = e.components->transform->position;
        CHECK(p[1] == Approx(p[0]).margin(1e-3)); // on the ramp surface
        const yr::Vec3 n = axes_of(e).first;
        CHECK(n.x == Approx(-std::sqrt(0.5f)).margin(1e-3));
        CHECK(n.y == Approx(std::sqrt(0.5f)).margin(1e-3));
    }
    // Same request again: new ids, deterministic placement.
    SceneDocument doc2;
    auto again = yr::scene::add_decals(doc2, req, ramp);
    REQUIRE(again.has_value());
    CHECK(doc2.entities[3].components->transform->position == doc.entities[3].components->transform->position);

    // Flat-only filter on the ramp area finds no points: nothing is added.
    SceneDocument flat;
    req.min_slope_deg = 0.0f;
    req.max_slope_deg = 5.0f;
    auto none = yr::scene::add_decals(flat, req, ramp);
    REQUIRE(none.has_value());
    CHECK(none->empty());
}

TEST_CASE("add_decals water stains run down a wall and wrap covers four sides and the top",
          "[scene][authoring][decal]") {
    SceneDocument doc;
    auto one = yr::scene::add_decals(doc, {.kind = "water_stain", .id_prefix = "wall_stain",
                                           .center = {0.0f, 2.0f, 0.0f}, .normal = std::array<float, 3>{1, 0, 0}});
    REQUIRE(one.has_value());
    REQUIRE(*one == std::vector<std::string>{"wall_stain_0"});
    const auto [n, up] = axes_of(doc.entities[0]);
    CHECK(n.x == Approx(1.0f).margin(1e-4));
    CHECK(up.y == Approx(1.0f).margin(1e-4)); // the pattern's top edge is world up

    auto wrap = yr::scene::add_decals(doc, {.kind = "moss", .center = {5.0f, 1.0f, 5.0f},
                                            .wrap_half_extents = std::array<float, 3>{2.0f, 1.0f, 1.0f}});
    REQUIRE(wrap.has_value());
    CHECK(wrap->size() == 5u);
    CHECK(doc.entities.size() == 6u);
}

TEST_CASE("add_decals rejects unknown kinds and bad sizes without touching the scene", "[scene][authoring][decal]") {
    SceneDocument doc;
    CHECK_FALSE(yr::scene::add_decals(doc, {.kind = "graffiti"}).has_value());
    CHECK_FALSE(yr::scene::add_decals(doc, {.kind = "grime", .size_m = 0.0f}).has_value());
    CHECK_FALSE(yr::scene::add_decals(doc, {.kind = "grime", .count = 4, .radius_m = 3.0f}).has_value()); // no terrain
    CHECK(doc.entities.empty());
}
