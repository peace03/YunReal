// scene_spatial_query over MCP (no GPU): ground gap, penetration, camera occlusion, relation, errors.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/components.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <glaze/glaze.hpp>

#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace spatial_test {

struct Ground {
    std::string status;
    std::optional<float> gap_m;
    std::string support;
};
struct Penetration {
    std::string entity;
    float depth_m = 0.0f;
    std::string method;
};
struct Blocker {
    std::string entity;
    yr::u32 rays = 0;
};
struct Occlusion {
    std::string status;
    float visible_fraction = 0.0f;
    std::vector<Blocker> blockers;
};
struct Relation {
    float distance_m = 0.0f;
    std::string frame;
    std::vector<std::string> direction;
};
struct Response {
    Ground ground;
    std::vector<Penetration> penetrations;
    std::optional<Occlusion> occlusion;
    std::optional<Relation> relation;
};

} // namespace spatial_test

namespace {

struct Stage {
    yr::runtime::EngineRuntime rt;
    Stage() {
        REQUIRE(rt.initialize({.headless = true,
                               .enable_rhi = false,
                               .enable_physics = true,
                               .enable_audio = false,
                               .enable_animation = false,
                               .enable_scripts = false})
                    .has_value());
        box("floor", {0.0f, -0.5f, 0.0f}, {10.0f, 0.5f, 10.0f});
        auto cam = rt.world().raw().entity("cam");
        cam.set<yr::ecs::Transform>({.position = {0.0f, 0.5f, 5.0f}});
        cam.set<yr::ecs::Camera>({});
    }
    void box(const char* name, std::array<float, 3> position, std::array<float, 3> half) {
        auto e = rt.world().raw().entity(name);
        e.set<yr::ecs::Transform>({.position = position});
        e.set<yr::ecs::Collider>({.half_extents = half});
        e.set<yr::ecs::RigidBody>({.motion_type = "static"});
    }
    spatial_test::Response query(std::string_view params) {
        const auto r = rt.mcp_registry().invoke("scene_spatial_query", params);
        INFO(params << " -> " << (r ? *r : r.error().message));
        REQUIRE(r.has_value());
        spatial_test::Response out;
        REQUIRE_FALSE(glz::read<glz::opts{.error_on_unknown_keys = false}>(out, *r));
        return out;
    }
    yr::ErrorCode error(std::string_view params) {
        const auto r = rt.mcp_registry().invoke("scene_spatial_query", params);
        REQUIRE_FALSE(r.has_value());
        return r.error().code;
    }
};

bool near(float a, float b) { return std::abs(a - b) < 0.02f; }

} // namespace

TEST_CASE("spatial query: resting, floating, sunk and unsupported objects", "[runtime][spatial-query]") {
    Stage s;
    s.box("crate", {0.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f});
    auto r = s.query(R"({"target":"crate"})");
    CHECK(r.ground.status == "resting");
    CHECK(r.ground.support == "floor");
    CHECK(r.penetrations.empty());

    // Static colliders moved after the first query must be seen where they are now.
    s.box("crate", {0.0f, 0.8f, 0.0f}, {0.5f, 0.5f, 0.5f});
    r = s.query(R"({"target":"crate"})");
    CHECK(r.ground.status == "floating");
    REQUIRE(r.ground.gap_m);
    CHECK(near(*r.ground.gap_m, 0.3f));

    s.box("crate", {0.0f, 0.3f, 0.0f}, {0.5f, 0.5f, 0.5f});
    r = s.query(R"({"target":"crate"})");
    CHECK(r.ground.status == "sunk");
    REQUIRE(r.ground.gap_m);
    CHECK(near(*r.ground.gap_m, -0.2f));
    REQUIRE(r.penetrations.size() == 1);
    CHECK(r.penetrations[0].entity == "floor");
    CHECK(r.penetrations[0].method == "shape");
    CHECK(near(r.penetrations[0].depth_m, 0.2f));

    s.box("crate", {30.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f});
    CHECK(s.query(R"({"target":"crate"})").ground.status == "no_support");
}

TEST_CASE("spatial query: full, partial and out-of-view occlusion", "[runtime][spatial-query]") {
    Stage s;
    s.box("crate", {0.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f});
    constexpr std::string_view kQuery = R"({"target":"crate","camera":"cam"})";
    auto r = s.query(kQuery);
    REQUIRE(r.occlusion);
    CHECK(r.occlusion->status == "visible");

    s.box("wall", {0.0f, 1.0f, 2.0f}, {3.0f, 1.0f, 0.1f});
    r = s.query(kQuery);
    CHECK(r.occlusion->status == "occluded");
    REQUIRE(r.occlusion->blockers.size() == 1);
    CHECK(r.occlusion->blockers[0].entity == "wall");

    s.box("wall", {-3.0f, 1.0f, 2.0f}, {3.0f, 1.0f, 0.1f}); // covers the left half only
    r = s.query(kQuery);
    CHECK(r.occlusion->status == "partial");
    CHECK(r.occlusion->visible_fraction > 0.2f);
    CHECK(r.occlusion->visible_fraction < 0.8f);

    s.box("crate", {0.0f, 0.5f, 9.0f}, {0.5f, 0.5f, 0.5f}); // behind the camera
    CHECK(s.query(kQuery).occlusion->status == "out_of_view");
}

TEST_CASE("spatial query: distance and direction between two entities", "[runtime][spatial-query]") {
    Stage s;
    s.box("a", {0.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f});
    s.box("b", {3.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f});
    auto r = s.query(R"({"target":"a","other":"b"})");
    REQUIRE(r.relation);
    CHECK(near(r.relation->distance_m, 2.0f));
    CHECK(r.relation->frame == "world");
    CHECK(r.relation->direction == std::vector<std::string>{"right"});

    s.box("b", {0.0f, 3.5f, -2.0f}, {0.5f, 0.5f, 0.5f});
    r = s.query(R"({"target":"a","other":"b"})");
    CHECK(r.relation->direction == std::vector<std::string>{"up", "front"});

    // Seen from a frame turned 180 degrees about +Y, world +X is on the left.
    auto turned = s.rt.world().raw().entity("turned");
    turned.set<yr::ecs::Transform>({.rotation_euler_deg = {0.0f, 180.0f, 0.0f}});
    s.box("b", {-0.0f, -2.0f, 0.0f}, {0.5f, 0.5f, 0.5f});
    CHECK(s.query(R"({"target":"a","other":"b"})").relation->direction == std::vector<std::string>{"down"});
    s.box("b", {3.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f});
    r = s.query(R"({"target":"a","other":"b","frame":"turned"})");
    CHECK(r.relation->direction == std::vector<std::string>{"left"});
}

TEST_CASE("spatial query: a mesh without a collider is still checked", "[runtime][spatial-query]") {
    Stage s;
    auto e = s.rt.world().raw().entity("prop");
    e.set<yr::ecs::Transform>({.position = {0.0f, 1.5f, 0.0f}});
    e.set<yr::ecs::MeshRenderer>({.mesh = "procedural://cube"});
    const auto r = s.query(R"({"target":"prop"})");
    CHECK(r.ground.status == "floating");
    REQUIRE(r.ground.gap_m);
    CHECK(near(*r.ground.gap_m, 1.0f));
}

TEST_CASE("spatial query: input errors", "[runtime][spatial-query]") {
    Stage s;
    s.box("crate", {0.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f});
    CHECK(s.error(R"({})") == yr::ErrorCode::InvalidArgument);
    CHECK(s.error(R"({"target":"nope"})") == yr::ErrorCode::NotFound);
    CHECK(s.error(R"({"target":"crate","camera":"nope"})") == yr::ErrorCode::NotFound);
    CHECK(s.error(R"({"target":"crate","other":"nope"})") == yr::ErrorCode::NotFound);
    CHECK(s.error(R"({"target":"crate","other":"floor","frame":"nope"})") == yr::ErrorCode::NotFound);
    CHECK(s.error(R"({"target":"cam"})") == yr::ErrorCode::InvalidArgument); // nothing solid
    CHECK(s.error(R"({"target":"crate","tolerance_m":-1})") == yr::ErrorCode::InvalidArgument);
    CHECK(s.error(R"({"target":"crate","typo":1})") == yr::ErrorCode::ParseError);
}

TEST_CASE("spatial query: listed in the scene tool domain", "[runtime][spatial-query]") {
    Stage s;
    const auto scene = s.rt.mcp_registry().invoke("tools.domain", R"({"domain":"scene"})");
    REQUIRE(scene.has_value());
    CHECK(scene->find("scene_spatial_query") != std::string::npos);
}
