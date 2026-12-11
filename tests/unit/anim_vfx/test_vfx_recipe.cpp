#include "yunreal/render/vfx_recipe.hpp"
#include "yunreal/core/source_path.hpp"

#include <catch2/catch_test_macros.hpp>
#include <glaze/glaze.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace yr;
using namespace yr::render;

namespace {

std::filesystem::path repo_root() {
    auto p = yr::source_path(__FILE__).parent_path();
    for (int i = 0; i < 6 && !std::filesystem::exists(p / "schemas"); ++i) p = p.parent_path();
    return p;
}

std::string read_file(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

const std::string& schema() {
    static const std::string s = read_file(repo_root() / "schemas" / "yun.vfx.schema.json");
    return s;
}

std::string with_layer(const std::string& layer_fields) {
    return R"({"version":"0","name":"t","layers":[{"name":"a","renderer":"sprite","count":10,"lifetime_sec":1.0)" +
           layer_fields + "}]}";
}

void expect_error(const std::string& json, const std::string& fragment) {
    auto r = parse_vfx_recipe(json, schema());
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::SchemaValidationError);
    INFO(r.error().message);
    CHECK(r.error().message.find(fragment) != std::string::npos);
}

} // namespace

TEST_CASE("VFX recipe v0: the sample vortex loads with schema defaults", "[vfx][recipe]") {
    auto r = load_vfx_recipe(repo_root() / "samples" / "vfx" / "vortex.yun.vfx.json");
    REQUIRE(r.has_value());
    CHECK(r->name == "vortex");
    REQUIRE(r->layers.size() == 3);
    CHECK(r->layers[1].renderer == "ribbon");
    CHECK(r->layers[1].ribbon_points == 20u);
    CHECK(r->layers[0].blend == "additive");
    CHECK(r->layers[2].forces.vortex.axis[1] == 1.0f); // default kept

    auto minimal = parse_vfx_recipe(with_layer(""), schema());
    REQUIRE(minimal.has_value());
    CHECK(minimal->seed == 42u);
    CHECK(minimal->layers[0].emitter.shape == "point");
}

TEST_CASE("VFX recipe v0: every C++ field is declared by the schema", "[vfx][recipe]") {
    // A recipe serialised from the aggregates must pass the closed schema: a field added to the
    // struct without a schema entry fails here.
    VfxRecipe recipe{.name = "roundtrip"};
    recipe.layers.push_back({.name = "a"});
    recipe.layers.push_back({.name = "b", .renderer = "ribbon", .blend = "additive"});
    std::string json;
    REQUIRE_FALSE(glz::write_json(recipe, json));
    auto r = parse_vfx_recipe(json, schema());
    INFO((r ? std::string() : r.error().message));
    REQUIRE(r.has_value());
    CHECK(r->layers.size() == 2);
}

TEST_CASE("VFX recipe v0: invalid input is rejected with the JSON path", "[vfx][recipe]") {
    expect_error(with_layer(R"(,"colour":[1,1,1,1])"), "unknown key \"colour\"");
    expect_error(with_layer(R"(,"count":"many")"), "$.layers[0].count");
    expect_error(with_layer(R"(,"count":0)"), "minimum");
    expect_error(with_layer(R"(,"count":2.5)"), "expected integer");
    expect_error(with_layer(R"(,"blend":"multiply")"), "is not one of");
    expect_error(with_layer(R"(,"size":[0.1])"), "at least 2");
    expect_error(with_layer(R"(,"emitter":{"spread":3})"), "$.layers[0].emitter.spread");
    expect_error(with_layer(R"(,"emitter":{"speed":[2,1]})"), "min must be <= max");
    expect_error(with_layer(R"(,"color_start":[1,1,1,2])"), "alpha");
    expect_error(with_layer(R"(,"forces":{"vortex":{"axis":[0,0,0]}})"), "non-zero");
    expect_error(R"({"version":"0","name":"t","layers":[]})", "at least 1");
    expect_error(R"({"version":"1","name":"t","layers":[{"name":"a","renderer":"sprite","count":1,"lifetime_sec":1}]})",
                 "is not one of");
    expect_error(R"({"name":"t","layers":[{"name":"a","renderer":"sprite","count":1,"lifetime_sec":1}]})",
                 "missing required key \"version\"");
    expect_error(R"({"version":"0","name":"t","layers":[{"name":"a","renderer":"sprite","count":1,"lifetime_sec":1},
                                                        {"name":"a","renderer":"ribbon","count":1,"lifetime_sec":1}]})",
                 "duplicate layer name");
    expect_error(R"({"version":"0","name":"t","bounds":{"min":[0,0,0],"max":[1,-1,1]},
                    "layers":[{"name":"a","renderer":"sprite","count":1,"lifetime_sec":1}]})",
                 "$.bounds");

    auto not_json = parse_vfx_recipe("{", schema());
    REQUIRE_FALSE(not_json.has_value());
    CHECK(not_json.error().code == ErrorCode::ParseError);
}

TEST_CASE("VFX recipe v0: a malformed or unsupported schema keyword is an error", "[vfx][recipe]") {
    // The schema is read from disk at run time, so a broken keyword must not silently skip its check.
    const auto expect_schema_error = [](const std::string& schema_json, const std::string& fragment) {
        auto r = parse_vfx_recipe(R"({"a":1})", schema_json);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == ErrorCode::SchemaValidationError);
        INFO(r.error().message);
        CHECK(r.error().message.find(fragment) != std::string::npos);
    };
    expect_schema_error(R"({"type":"object","properties":{"a":{"type":5}}})", "\"type\" must be");
    expect_schema_error(R"({"type":"dict"})", "\"type\" must be");
    expect_schema_error(R"({"type":"object","properties":{"a":{"minimum":"0"}}})", "\"minimum\" must be");
    expect_schema_error(R"({"type":"object","properties":{"a":{"maximum":null}}})", "\"maximum\" must be");
    expect_schema_error(R"({"type":"object","properties":{"a":{"maxItems":true}}})", "\"maxItems\" must be");
    expect_schema_error(R"({"type":"object","properties":{"a":{"minItems":"1"}}})", "\"minItems\" must be");
    expect_schema_error(R"({"type":"object","properties":{"a":{"minLength":[1]}}})", "\"minLength\" must be");
    expect_schema_error(R"({"type":"object","properties":[]})", "\"properties\" must be");
    expect_schema_error(R"({"type":"object","properties":{"a":{"enum":1}}})", "\"enum\" must be");
    expect_schema_error(R"({"type":"object","required":"a"})", "\"required\" must be");
    expect_schema_error(R"({"type":"object","additionalProperties":"no"})", "\"additionalProperties\" must be");
    expect_schema_error(R"({"type":"object","properties":{"a":{"exclusiveMinimum":0}}})", "\"exclusiveMinimum\" is not supported");
    expect_schema_error(R"({"type":"object","properties":{"a":1}})", "schema node must be an object");
}

TEST_CASE("VFX recipe P2: zoom LOD fields and thresholds", "[vfx][recipe][p2]") {
    CHECK(vfx_lod_for_screen_fraction(0.79f) == 0u);
    CHECK(vfx_lod_for_screen_fraction(0.39f) == 1u);
    CHECK(vfx_lod_for_screen_fraction(0.20f) == 2u);
    auto r = parse_vfx_recipe(with_layer(R"(,"lods":["far"])"), schema());
    REQUIRE(r.has_value());
    CHECK_FALSE(vfx_layer_in_lod(r->layers[0], 0));
    CHECK(vfx_layer_in_lod(r->layers[0], 2));
    auto all = parse_vfx_recipe(with_layer(""), schema());
    REQUIRE(all.has_value());
    CHECK(vfx_layer_in_lod(all->layers[0], 0));
    CHECK(vfx_layer_in_lod(all->layers[0], 2));
    CHECK(all->sort == "depth");
    expect_error(with_layer(R"(,"lods":["far","far"])"), "duplicate LOD");
    expect_error(with_layer(R"(,"lods":["mid"])"), "is not one of");
    expect_error(with_layer(R"(,"lods":[])"), "at least 1");
    auto p2 = load_vfx_recipe(repo_root() / "samples" / "vfx" / "vortex_p2.yun.vfx.json");
    INFO((p2 ? std::string() : p2.error().message));
    REQUIRE(p2.has_value());
}

TEST_CASE("VFX recipe P2: scalability tiers drop, scale and attenuate to the budget", "[vfx][recipe][p2]") {
    VfxRecipe r{.name = "t"};
    r.layers = {{.name = "a", .count = 1000}, {.name = "b", .count = 200, .min_tier = "medium"}, {.name = "c", .count = 3, .min_tier = "high"}};
    r.budget = {.low = 100, .medium = 32768, .high = 131072};

    auto high = apply_vfx_tier(r, VfxTier::High);
    REQUIRE(high.has_value());
    REQUIRE(high->layers.size() == 3);
    CHECK(high->layers[0].count == 1000u); // unchanged within budget
    auto medium = apply_vfx_tier(r, VfxTier::Medium);
    REQUIRE(medium.has_value());
    REQUIRE(medium->layers.size() == 2); // c dropped
    CHECK(medium->layers[0].count == 500u);
    CHECK(medium->layers[1].count == 100u);
    auto low = apply_vfx_tier(r, VfxTier::Low);
    REQUIRE(low.has_value());
    REQUIRE(low->layers.size() == 1);
    CHECK(low->layers[0].count == 100u); // 250 scaled, attenuated to the budget of 100

    r.layers = {{.name = "only", .count = 5, .min_tier = "high"}};
    CHECK_FALSE(apply_vfx_tier(r, VfxTier::Low).has_value());
    CHECK(parse_vfx_tier("medium").value() == VfxTier::Medium);
    CHECK_FALSE(parse_vfx_tier("ultra").has_value());
    expect_error(with_layer(R"(,"min_tier":"ultra")"), "is not one of");
}

TEST_CASE("VFX recipe P2: tier attenuation never exceeds the budget", "[vfx][recipe][p2]") {
    VfxRecipe r{.name = "t"};
    r.layers = {{.name = "a", .count = 5000}, {.name = "b", .count = 7}, {.name = "c", .count = 1}, {.name = "d", .count = 300}};
    for (const u32 budget : {4u, 5u, 9u, 100u, 1001u, 5307u}) {
        r.budget.high = budget;
        auto t = apply_vfx_tier(r, VfxTier::High);
        REQUIRE(t.has_value());
        u64 sum = 0;
        for (const auto& l : t->layers) {
            CHECK(l.count >= 1u);
            sum += l.count;
        }
        CHECK(sum <= budget);
    }
    r.budget.high = 3; // below the 4 active layers
    auto too_small = apply_vfx_tier(r, VfxTier::High);
    REQUIRE_FALSE(too_small.has_value());
    CHECK(too_small.error().message.find("active layers") != std::string::npos);
}
