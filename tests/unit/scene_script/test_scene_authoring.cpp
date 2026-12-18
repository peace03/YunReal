#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/scene/scene_authoring.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <string>

using Catch::Approx;
using yr::ecs::Collider;
using yr::ecs::SceneComponents;
using yr::ecs::SceneDocument;
using yr::ecs::SceneEntityDesc;
using yr::ecs::Transform;

namespace {

SceneEntityDesc make_box(std::string id, std::array<float, 3> pos, std::array<float, 3> scale) {
    SceneComponents c;
    c.transform = Transform{.position = pos, .scale = scale};
    return SceneEntityDesc{.id = std::move(id), .components = c};
}

const Transform& transform_of(const SceneDocument& doc, std::string_view id) {
    const auto it = std::ranges::find(doc.entities, id, &SceneEntityDesc::id);
    REQUIRE(it != doc.entities.end());
    return *it->components->transform;
}

} // namespace

TEST_CASE("SceneCheckpointStack rolls back to specific and latest checkpoints",
          "[scene][authoring]") {
    yr::scene::SceneCheckpointStack stack;
    const auto a = stack.push("initial", "{\"v\":1}");
    const auto b = stack.push("add chair", "{\"v\":2}");
    const auto c = stack.push("move chair", "{\"v\":3}");
    CHECK(a == "cp_1");
    CHECK(b == "cp_2");
    CHECK(c == "cp_3");
    REQUIRE(stack.list().size() == 3);
    CHECK(stack.list()[1].label == "add chair");
    CHECK(stack.list()[1].byte_size == 7);

    auto latest = stack.rollback("");
    REQUIRE(latest);
    CHECK(*latest == "{\"v\":3}");
    CHECK(stack.list().size() == 3);

    auto to_b = stack.rollback(b);
    REQUIRE(to_b);
    CHECK(*to_b == "{\"v\":2}");
    REQUIRE(stack.list().size() == 2);
    CHECK(stack.list().back().id == "cp_2");

    auto gone = stack.rollback(c);
    REQUIRE_FALSE(gone);
    CHECK(gone.error().code == yr::ErrorCode::NotFound);
    CHECK(stack.push("next", "{}") == "cp_4");

    yr::scene::SceneCheckpointStack empty;
    CHECK(empty.rollback("").error().code == yr::ErrorCode::NotFound);
}

TEST_CASE("SceneCheckpointStack evicts oldest beyond max depth", "[scene][authoring]") {
    yr::scene::SceneCheckpointStack stack(2);
    (void)stack.push("a", "1");
    (void)stack.push("b", "2");
    (void)stack.push("c", "3");
    const auto infos = stack.list();
    REQUIRE(infos.size() == 2);
    CHECK(infos.front().id == "cp_2");
    CHECK(stack.rollback("cp_1").error().code == yr::ErrorCode::NotFound);
}

TEST_CASE("place_grounded rests entities on floor and supports", "[scene][authoring]") {
    SceneDocument doc;
    // Floating crate with default unit box: should land on y = 0.5.
    doc.entities.push_back(make_box("crate", {3.0f, 7.0f, 3.0f}, {1.0f, 1.0f, 1.0f}));
    // Table: 2x1x2 box, top at y = 1.0.
    doc.entities.push_back(make_box("table", {0.0f, 0.5f, 0.0f}, {2.0f, 1.0f, 2.0f}));

    SECTION("floor") {
        auto r = yr::scene::place_grounded(doc, {.entity_id = "crate", .x = 3.0f, .z = 3.0f});
        REQUIRE(r);
        CHECK(r->final_position[1] == Approx(0.5f));
        CHECK_FALSE(r->support_entity_id.has_value());
        CHECK(transform_of(doc, "crate").position[1] == Approx(0.5f));
    }

    SECTION("on top of table, new entity with collider") {
        auto r = yr::scene::place_grounded(
            doc, {.entity_id = "vase", .x = 0.2f, .z = -0.3f, .create_if_missing = true});
        REQUIRE(r);
        CHECK(r->final_position[1] == Approx(1.5f));
        REQUIRE(r->support_entity_id);
        CHECK(*r->support_entity_id == "table");

        // Collider-defined half height wins over scale.
        auto& crate = doc.entities[0];
        crate.components->collider = Collider{.half_extents = {0.25f, 0.1f, 0.25f}};
        auto r2 = yr::scene::place_grounded(doc, {.entity_id = "crate", .x = 0.8f, .z = 0.0f});
        REQUIRE(r2);
        CHECK(r2->final_position[1] == Approx(1.1f));
    }

    SECTION("explicit support and missing ids") {
        auto r = yr::scene::place_grounded(
            doc, {.entity_id = "crate", .x = 5.0f, .z = 5.0f, .support_entity_id = "table"});
        REQUIRE(r);
        CHECK(r->final_position[1] == Approx(1.5f));

        CHECK(yr::scene::place_grounded(doc, {.entity_id = "nope"}).error().code ==
              yr::ErrorCode::NotFound);
        CHECK(yr::scene::place_grounded(doc, {.entity_id = "crate", .support_entity_id = "nope"})
                  .error()
                  .code == yr::ErrorCode::NotFound);
    }
}

TEST_CASE("place_grounded avoid_overlap shifts away from neighbours", "[scene][authoring]") {
    SceneDocument doc;
    doc.entities.push_back(make_box("pillar", {0.0f, 1.0f, 0.0f}, {1.0f, 2.0f, 1.0f}));

    doc.entities.push_back(make_box("wall", {2.0f, 1.5f, 0.0f}, {0.2f, 3.0f, 4.0f}));
    auto r = yr::scene::place_grounded(
        doc, {.entity_id = "chair", .x = 2.0f, .z = 0.0f, .create_if_missing = true,
              .support_entity_id = std::string("floor_dummy_missing")});
    CHECK_FALSE(r); // missing support -> error, doc untouched
    CHECK(doc.entities.size() == 2);

    doc.entities.push_back(make_box("floor", {2.0f, -0.5f, 0.0f}, {20.0f, 1.0f, 20.0f}));
    auto placed = yr::scene::place_grounded(doc, {.entity_id = "chair",
                                                  .x = 2.0f,
                                                  .z = 0.0f,
                                                  .create_if_missing = true,
                                                  .support_entity_id = std::string("floor"),
                                                  .avoid_overlap = true});
    REQUIRE(placed);
    CHECK(placed->shifted_for_overlap);
    CHECK(placed->final_position[1] == Approx(0.5f));
    // Chair (half 0.5) must clear the wall (half x 0.1) on X or the wall's Z span.
    const float dx = std::abs(placed->final_position[0] - 2.0f);
    const float dz = std::abs(placed->final_position[2]);
    CHECK((dx >= 0.6f - 1e-3f || dz >= 2.5f - 1e-3f));

    // Free spot: no shift.
    auto free_spot = yr::scene::place_grounded(
        doc, {.entity_id = "chair", .x = -5.0f, .z = 5.0f, .avoid_overlap = true});
    REQUIRE(free_spot);
    CHECK_FALSE(free_spot->shifted_for_overlap);
    CHECK(free_spot->final_position[1] == Approx(0.5f));
}

TEST_CASE("scatter_grounded is deterministic and keeps min spacing", "[scene][authoring]") {
    const yr::scene::ScatterRequest req{
        .id_prefix = "rock",
        .count = 10,
        .min_x = -10.0f,
        .max_x = 10.0f,
        .min_z = -10.0f,
        .max_z = 10.0f,
        .min_spacing = 2.0f,
        .seed = 1234,
        .scale = {0.5f, 0.4f, 0.5f},
    };
    SceneDocument a;
    SceneDocument b;
    auto ids_a = yr::scene::scatter_grounded(a, req);
    auto ids_b = yr::scene::scatter_grounded(b, req);
    REQUIRE(ids_a);
    REQUIRE(ids_b);
    REQUIRE(ids_a->size() == 10);
    REQUIRE(a.entities.size() == 10);

    for (std::size_t i = 0; i < a.entities.size(); ++i) {
        const auto& pa = a.entities[i].components->transform->position;
        const auto& pb = b.entities[i].components->transform->position;
        CHECK(pa == pb);
        CHECK(pa[1] == Approx(0.2f));
        CHECK(pa[0] >= -10.0f);
        CHECK(pa[0] <= 10.0f);
        for (std::size_t j = i + 1; j < a.entities.size(); ++j) {
            const auto& pj = a.entities[j].components->transform->position;
            const float dx = pa[0] - pj[0];
            const float dz = pa[2] - pj[2];
            CHECK(std::sqrt(dx * dx + dz * dz) >= 2.0f);
        }
    }

    // Impossible spacing fails and leaves the document untouched.
    SceneDocument c;
    auto impossible = req;
    impossible.min_spacing = 100.0f;
    CHECK_FALSE(yr::scene::scatter_grounded(c, impossible));
    CHECK(c.entities.empty());

    // Re-scattering the same prefix collides.
    CHECK(yr::scene::scatter_grounded(a, req).error().code == yr::ErrorCode::AlreadyExists);
}

TEST_CASE("place_grounded and scatter_grounded reject invalid float input", "[scene][authoring]") {
    constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
    constexpr float kInf = std::numeric_limits<float>::infinity();
    const auto invalid = yr::ErrorCode::InvalidArgument;

    SceneDocument doc;
    doc.entities.push_back(make_box("crate", {0.0f, 3.0f, 0.0f}, {1.0f, 1.0f, 1.0f}));
    const SceneDocument before = doc;

    CHECK(yr::scene::place_grounded(doc, {.entity_id = "crate", .x = kNaN}).error().code ==
          invalid);
    CHECK(yr::scene::place_grounded(doc, {.entity_id = "crate", .z = kInf}).error().code ==
          invalid);
    CHECK(yr::scene::place_grounded(doc, {.entity_id = "crate", .default_ground_y = -kInf})
              .error()
              .code == invalid);
    CHECK(yr::scene::place_grounded(doc, {.entity_id = "crate", .overlap_search_step = 0.0f})
              .error()
              .code == invalid);
    CHECK(yr::scene::place_grounded(doc, {.entity_id = "new", .x = kNaN, .create_if_missing = true})
              .error()
              .code == invalid);
    CHECK(doc.entities.size() == before.entities.size());
    CHECK(transform_of(doc, "crate").position[1] == Approx(3.0f));

    // NaN already stored in a support entity must not leak into the placed entity.
    doc.entities.push_back(make_box("bad", {5.0f, kNaN, 5.0f}, {1.0f, 1.0f, 1.0f}));
    CHECK(yr::scene::place_grounded(doc, {.entity_id = "crate", .support_entity_id = "bad"})
              .error()
              .code == invalid);
    CHECK(transform_of(doc, "crate").position[1] == Approx(3.0f));

    const yr::scene::ScatterRequest base{
        .count = 3, .min_x = -5.0f, .max_x = 5.0f, .min_z = -5.0f, .max_z = 5.0f};
    const auto rejects = [&](yr::scene::ScatterRequest req) {
        SceneDocument d;
        auto r = yr::scene::scatter_grounded(d, req);
        return !r && r.error().code == invalid && d.entities.empty();
    };
    REQUIRE(yr::scene::scatter_grounded(doc, base)); // baseline is valid

    auto r = base;
    r.min_x = kNaN;
    CHECK(rejects(r));
    r = base;
    r.max_z = kInf;
    CHECK(rejects(r));
    r = base;
    r.min_spacing = kNaN;
    CHECK(rejects(r));
    r = base;
    r.default_ground_y = kInf;
    CHECK(rejects(r));
    r = base;
    r.min_x = 6.0f; // inverted X range
    CHECK(rejects(r));
    r = base;
    r.min_z = 6.0f; // inverted Z range
    CHECK(rejects(r));
    r = base;
    r.min_spacing = -1.0f;
    CHECK(rejects(r));
    r = base;
    r.scale = {1.0f, 0.0f, 1.0f};
    CHECK(rejects(r));
    r = base;
    r.scale = {-1.0f, 1.0f, 1.0f};
    CHECK(rejects(r));
    r = base;
    r.scale = {1.0f, 1.0f, kNaN};
    CHECK(rejects(r));
}

namespace {

// A 20 x 20 m ramp centred on the origin: height = 2 + 0.25 x, nothing outside.
std::optional<float> ramp(float x, float z) {
    if (std::abs(x) > 10.0f || std::abs(z) > 10.0f) {
        return std::nullopt;
    }
    return 2.0f + 0.25f * x;
}

} // namespace

TEST_CASE("place_grounded rests on the terrain surface", "[scene][authoring][terrain]") {
    SceneDocument doc;
    doc.entities.push_back(make_box("crate", {0.0f, 20.0f, 0.0f}, {1.0f, 1.0f, 1.0f}));
    // The terrain entity itself and environment-only entities are never box supports.
    auto terrain = make_box("land", {4.0f, 8.0f, 0.0f}, {1.0f, 1.0f, 1.0f});
    terrain.components->terrain = yr::ecs::Terrain{};
    doc.entities.push_back(terrain);
    auto volume = make_box("grade", {4.0f, 9.0f, 0.0f}, {1.0f, 1.0f, 1.0f});
    volume.components->post_process_volume = yr::ecs::PostProcessVolume{};
    doc.entities.push_back(volume);
    auto fog = make_box("haze", {0.0f, 10.0f, 0.0f}, {400.0f, 40.0f, 400.0f});
    fog.components->local_fog_volume = yr::ecs::LocalFogVolume{};
    doc.entities.push_back(fog);

    SECTION("slope height wins over default_ground_y, even above it") {
        auto r = yr::scene::place_grounded(
            doc, {.entity_id = "crate", .x = 4.0f, .z = 0.0f, .default_ground_y = 50.0f}, ramp);
        REQUIRE(r);
        CHECK(r->final_position[1] == Approx(3.0f + 0.5f));
        CHECK(r->on_terrain);
        CHECK_FALSE(r->support_entity_id.has_value());
    }

    SECTION("a support above the terrain wins; a buried one does not") {
        doc.entities.push_back(make_box("table", {-4.0f, 3.0f, 0.0f}, {2.0f, 1.0f, 2.0f})); // top 3.5
        doc.entities.push_back(make_box("buried", {6.0f, 0.0f, 0.0f}, {2.0f, 1.0f, 2.0f})); // top 0.5
        auto on_table = yr::scene::place_grounded(doc, {.entity_id = "crate", .x = -4.0f}, ramp);
        REQUIRE(on_table);
        CHECK(on_table->final_position[1] == Approx(4.0f));
        CHECK_FALSE(on_table->on_terrain);
        REQUIRE(on_table->support_entity_id);
        CHECK(*on_table->support_entity_id == "table");

        auto over_buried = yr::scene::place_grounded(doc, {.entity_id = "crate", .x = 6.0f}, ramp);
        REQUIRE(over_buried);
        CHECK(over_buried->final_position[1] == Approx(3.5f + 0.5f));
        CHECK(over_buried->on_terrain);
    }

    SECTION("default_ground_y only where neither terrain nor support exists") {
        auto r = yr::scene::place_grounded(
            doc, {.entity_id = "crate", .x = 30.0f, .z = 0.0f, .default_ground_y = -2.0f}, ramp);
        REQUIRE(r);
        CHECK(r->final_position[1] == Approx(-1.5f));
        CHECK_FALSE(r->on_terrain);
    }

    SECTION("the terrain entity as explicit support means its surface") {
        auto r = yr::scene::place_grounded(
            doc, {.entity_id = "crate", .x = -8.0f, .support_entity_id = "land"}, ramp);
        REQUIRE(r);
        CHECK(r->final_position[1] == Approx(0.0f + 0.5f));
        CHECK(r->on_terrain);
    }

    SECTION("pivot base seats a mesh on the lowest footprint point, sunk by sink_m") {
        auto centre = yr::scene::place_grounded(doc, {.entity_id = "crate", .x = 4.0f, .pivot = "base"}, ramp);
        REQUIRE(centre);
        CHECK(centre->final_position[1] == Approx(3.0f));
        auto slope = yr::scene::place_grounded(
            doc, {.entity_id = "crate", .x = 4.0f, .pivot = "base", .ground_radius_m = 2.0f, .sink_m = 0.2f},
            ramp);
        REQUIRE(slope);
        CHECK(slope->final_position[1] == Approx(2.5f - 0.2f));
        CHECK(transform_of(doc, "crate").position[1] == Approx(2.3f));
        auto bad = yr::scene::place_grounded(doc, {.entity_id = "crate", .x = 4.0f, .pivot = "top"}, ramp);
        CHECK_FALSE(bad);
    }

    SECTION("scatter follows the surface") {
        auto ids = yr::scene::scatter_grounded(
            doc, {.id_prefix = "rock", .count = 8, .min_x = -8.0f, .max_x = 8.0f, .min_z = -8.0f,
                  .max_z = 8.0f, .min_spacing = 1.0f},
            ramp);
        REQUIRE(ids);
        for (const auto& id : *ids) {
            const auto& p = transform_of(doc, id).position;
            // Rocks may stack on the earlier crate (x = z = 0); anywhere else they sit on the ramp.
            if (std::abs(p[0]) > 0.5f || std::abs(p[2]) > 0.5f) {
                CHECK(p[1] - 0.5f >= *ramp(p[0], p[2]) - 1e-4f);
            }
        }
    }
}
