#include <catch2/catch_test_macros.hpp>

#include "yunreal/render/render_graph.hpp"

#include <glaze/glaze.hpp>

TEST_CASE("RenderGraph contract stub and Glaze JSON reflection compile cleanly", "[rdg][contract]") {
    constexpr const char* kRdgJson = R"({
        "$schema": "../../schemas/yun.rdg.schema.json",
        "version": "1.0",
        "name": "test_graph",
        "resources": [
            { "name": "gbuffer_albedo", "kind": "texture_2d", "format": "RGBA8_UNORM", "scale": 1.0, "transient": true }
        ],
        "passes": [
            { "name": "gbuffer", "type": "graphics", "shader": "shaders/pbr/gbuffer.slang", "enabled": true, "reads": [], "writes": ["gbuffer_albedo"] }
        ]
    })";

    yr::render::RdgDocument doc;
    const auto ec = glz::read_json(doc, kRdgJson);
    REQUIRE(!ec);
    REQUIRE(doc.version == "1.0");
    REQUIRE(doc.resources.size() == 1);
    REQUIRE(doc.resources[0].kind == yr::render::RdgResourceKind::Texture2D);
    REQUIRE(doc.passes.size() == 1);
    REQUIRE(doc.passes[0].type == yr::render::RdgPassType::Graphics);

    yr::render::RenderGraph rdg;
    REQUIRE(!rdg.get_texture("gbuffer_albedo").is_valid());
    REQUIRE(rdg.last_stats().total_passes == 0);
    auto res = rdg.load_from_json(kRdgJson);
    REQUIRE(!res.has_value());
    REQUIRE(res.error().code == yr::ErrorCode::NotImplemented);
}
