// Look preset registry: one-line preset, partial override merge, pack loading and applying to a
// scene document.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/scene/look_preset.hpp"

#include <algorithm>

using Catch::Approx;
using namespace yr;

namespace {

ecs::SceneDocument sample_doc() {
    ecs::SceneDocument doc;
    ecs::SceneEntityDesc sun{.id = "Sun"};
    sun.components = ecs::SceneComponents{};
    sun.components->transform = ecs::Transform{.rotation_euler_deg = {-45.0f, 30.0f, 0.0f}};
    sun.components->directional_light = ecs::DirectionalLight{};
    ecs::SceneEntityDesc post{.id = "Post"};
    post.components = ecs::SceneComponents{};
    post.components->post_process_volume = ecs::PostProcessVolume{.exposure_ev = 0.7f, .vignette_intensity = 0.5f};
    doc.entities = {sun, post};
    return doc;
}

const ecs::SceneComponents& comps(const ecs::SceneDocument& d, std::string_view id) {
    const auto it = std::ranges::find(d.entities, id, &ecs::SceneEntityDesc::id);
    REQUIRE(it != d.entities.end());
    return *it->components;
}

} // namespace

TEST_CASE("Built-in look presets all resolve and apply", "[scene][look]") {
    const auto registry = scene::LookPresetRegistry::with_builtins();
    CHECK(registry.presets().size() == 8);
    for (const char* name : {"studio_pbr", "cinematic_agx", "daylight_exterior", "cine_golden_hour", "cine_storm",
                             "jeju_morning_haze", "jeju_overcast_wind", "jeju_golden_coast"}) {
        const auto delta = scene::resolve_look(registry, name);
        REQUIRE(delta.has_value());
        auto doc = sample_doc();
        REQUIRE(scene::apply_look(doc, *delta).has_value());
    }
}

TEST_CASE("One-line look_preset plus partial overrides", "[scene][look]") {
    const auto registry = scene::LookPresetRegistry::with_builtins();
    auto doc = sample_doc();
    const auto delta = scene::resolve_look(
        registry, "cine_golden_hour",
        R"({"sun_elevation_deg":20,"post_process_volume":{"exposure_ev":1.5},"directional_light":{"intensity_lux":1234}})");
    REQUIRE(delta.has_value());
    const auto report = scene::apply_look(doc, *delta);
    REQUIRE(report.has_value());
    const auto& post = *comps(doc, "Post").post_process_volume;
    CHECK(post.exposure_ev == Approx(1.5f));          // override wins over the preset's 0.3
    CHECK(post.tonemap_look == 1u);                   // preset value kept
    CHECK(post.bloom_intensity == Approx(0.15f));
    CHECK(post.white_balance[0] == Approx(1.08f));
    const auto& sun = comps(doc, "Sun");
    CHECK(sun.directional_light->intensity_lux == Approx(1234.0f)); // override
    CHECK(sun.directional_light->color[2] == Approx(0.32f));        // preset
    CHECK(sun.transform->rotation_euler_deg[0] == Approx(-20.0f));  // overridden elevation
    CHECK(sun.transform->rotation_euler_deg[1] == Approx(250.0f));  // preset azimuth
    // The scene had no SkyAtmosphere: one entity is created.
    REQUIRE(report->entities_created.size() == 1);
    CHECK(report->entities_created[0] == "look_sky");
    CHECK(comps(doc, "look_sky").sky_atmosphere->dynamic_sky);
}

TEST_CASE("Look overrides reject unknown names and fields", "[scene][look]") {
    const auto registry = scene::LookPresetRegistry::with_builtins();
    CHECK_FALSE(scene::resolve_look(registry, "nope").has_value());
    CHECK_FALSE(scene::resolve_look(registry, "studio_pbr", R"({"post_process_volume":{"exposure":1}})").has_value());
    CHECK_FALSE(scene::resolve_look(registry, "studio_pbr", R"({"post_process_volume":{"exposure_ev":"x"}})").has_value());
    CHECK_FALSE(scene::resolve_look(registry, "studio_pbr", R"([1])").has_value());
}

TEST_CASE("Look preset packs load all or nothing", "[scene][look]") {
    auto registry = scene::LookPresetRegistry::with_builtins();
    const auto added = registry.load_pack_json(
        R"({"presets":[{"name":"my_look","description":"d","look":{"post_process_volume":{"exposure_ev":-1}}}]})");
    REQUIRE(added.has_value());
    CHECK(*added == 1);
    CHECK(registry.find("my_look") != nullptr);
    // A duplicate of a built-in, a bad field and a bad name each reject the whole pack.
    CHECK_FALSE(registry.load_pack_json(R"({"presets":[{"name":"ok_one","look":{}},{"name":"studio_pbr","look":{}}]})").has_value());
    CHECK(registry.find("ok_one") == nullptr);
    CHECK_FALSE(registry.load_pack_json(R"({"presets":[{"name":"bad_field","look":{"sky_atmosphere":{"nope":1}}}]})").has_value());
    CHECK_FALSE(registry.load_pack_json(R"({"presets":[{"name":"Bad Name","look":{}}]})").has_value());
    CHECK_FALSE(registry.load_pack_json(R"({"presets":[)").has_value());
    CHECK(registry.presets().size() == 9);
}
