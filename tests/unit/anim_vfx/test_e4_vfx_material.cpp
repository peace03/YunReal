// Item 214 (Phase E4): GPU material bake vs the CPU bake, converted Effekseer recipes against the
// VFX schema, and the Effekseer runtime (only when built with YR_ENABLE_EFFEKSEER).
#include "yunreal/asset/material_graph.hpp"
#include "yunreal/render/effekseer_effects.hpp"
#include "yunreal/render/material_bake_gpu.hpp"
#include "yunreal/render/vfx_recipe.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>

using namespace yr;

namespace {

const std::filesystem::path kE4 = std::filesystem::path(YR_SAMPLES_DIR).parent_path() / "docs" / "experiments" / "phase_e4";

} // namespace

TEST_CASE("material graph: GPU bake matches the CPU bake within 1/255", "[material_graph][e4][vulkan]") {
    auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true, .enable_validation = true,
                                       .enable_gpu_timestamps = true});
    REQUIRE(dev.has_value());
    auto graph = asset::load_material_graph((kE4 / "graphs" / "e4_rust.yrmatgraph.json").string());
    REQUIRE(graph.has_value());
    render::MaterialBakeGpuStats st;
    auto gpu = render::bake_material_graph_gpu(**dev, *graph, 64, &st);
    REQUIRE(gpu.has_value());
    auto cpu = asset::bake_material_graph(*graph, 64, 2);
    REQUIRE(cpu.has_value());
    const std::vector<f32> ref = asset::pack_material_maps(*cpu);
    REQUIRE(ref.size() == gpu->size());
    f64 worst = 0.0;
    for (usize i = 0; i < ref.size(); ++i) worst = std::max(worst, std::abs(static_cast<f64>(ref[i]) - (*gpu)[i]));
    CHECK(worst <= 1.0 / 255.0);
    CHECK((*dev)->validation_error_count() == 0);
}

TEST_CASE("efkefc converter output validates against the VFX recipe schema", "[vfx][e4]") {
    for (const char* name : {"e4_spark_fountain", "e4_ribbon_spiral", "e4_track_comet"}) {
        auto r = render::load_vfx_recipe(kE4 / "effects" / "converted" / (std::string(name) + ".yun.vfx.json"));
        INFO(name);
        REQUIRE(r.has_value());
        CHECK_FALSE(r->layers.empty());
    }
}

TEST_CASE("Effekseer effects: path routing and runtime spike", "[vfx][e4][effekseer][vulkan]") {
    CHECK(render::is_effekseer_effect_path("fx/a.efkefc"));
    CHECK(render::is_effekseer_effect_path("FX/A.EFK"));
    CHECK_FALSE(render::is_effekseer_effect_path("fx/a.yun.vfx.json"));
    render::EffekseerEffects fx;
    auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true, .enable_validation = true});
    REQUIRE(dev.has_value());
    if (!render::EffekseerEffects::available()) {
        CHECK(fx.initialize(**dev).error().code == ErrorCode::UnsupportedFeature);
        return;
    }
    REQUIRE(fx.initialize(**dev).has_value());
    REQUIRE(fx.preload((kE4 / "effects" / "e4_spark_fountain.efkefc").string()).has_value());
    auto created = fx.prewarm(**dev);
    REQUIRE(created.has_value());
    CHECK(*created >= 1u);
    CHECK(fx.stats().prewarm_pipelines == fx.stats().pipelines);
    CHECK_FALSE(fx.preload((kE4 / "effects" / "missing.efkefc").string()).has_value());
    fx.destroy(**dev);
    CHECK((*dev)->validation_error_count() == 0);
}
