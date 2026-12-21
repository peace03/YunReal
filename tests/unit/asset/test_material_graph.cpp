// Item 214 (Phase E4): procedural material graph (parse, .ptex import, bake determinism, tiling,
// Slang source) and the partial .efkefc -> VFX recipe converter.
#include "yunreal/asset/efkefc_convert.hpp"
#include "yunreal/asset/material_graph.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>

using namespace yr;
using namespace yr::asset;

namespace {

constexpr std::string_view kNoiseGraph = R"({
  "format": "yr.matgraph", "name": "t", "seed": 3, "size": 64,
  "nodes": [
    {"name": "n", "type": "noise", "parameters": {"noise": "opensimplex2", "fractal": "fbm", "octaves": 4, "frequency": 3, "tile": TILE}},
    {"name": "c", "type": "colorize", "parameters": {"gradient": [{"pos": 0, "color": "#202020"}, {"pos": 1, "color": "#e0c080"}]}},
    {"name": "s", "type": "scratches", "parameters": {"count": 12, "length": [0.05, 0.2], "width": 0.004, "seed": 2}},
    {"name": "b", "type": "blend", "parameters": {"mode": "screen", "amount": 0.7}},
    {"name": "h", "type": "normal", "parameters": {"strength": 0.01}},
    {"name": "w", "type": "warp", "parameters": {"strength": 0.03}},
    {"name": "out", "type": "output", "parameters": {"roughness": 0.8}}
  ],
  "connections": [
    {"from": "n", "to": "c", "to_port": 0}, {"from": "c", "to": "b", "to_port": 0}, {"from": "s", "to": "b", "to_port": 1},
    {"from": "s", "to": "w", "to_port": 0}, {"from": "n", "to": "w", "to_port": 1},
    {"from": "w", "to": "h", "to_port": 0}, {"from": "b", "to": "out", "to_port": 0}, {"from": "h", "to": "out", "to_port": 4},
    {"from": "n", "to": "out", "to_port": 2}, {"from": "w", "to": "out", "to_port": 6}
  ]
})";

std::string graph_text(bool tile) {
    std::string s(kNoiseGraph);
    s.replace(s.find("TILE"), 4, tile ? "1" : "0");
    return s;
}

} // namespace

TEST_CASE("material graph: parse, topological order and errors", "[asset][e4][material_graph]") {
    auto g = parse_material_graph(graph_text(true));
    REQUIRE(g.has_value());
    CHECK(g->nodes.size() == 7);
    CHECK(g->source_format == "yrmatgraph");
    // Inputs come before their users.
    for (usize i = 0; i < g->nodes.size(); ++i) {
        for (const i32 in : g->nodes[i].inputs) CHECK(in < static_cast<i32>(i));
    }
    CHECK_FALSE(parse_material_graph(R"({"format": "yr.matgraph", "nodes": [{"name": "x", "type": "teapot"}]})").has_value());
    CHECK_FALSE(parse_material_graph(R"({"format": "other"})").has_value());
    // A cycle is rejected.
    CHECK_FALSE(parse_material_graph(R"({"format": "yr.matgraph", "nodes": [
        {"name": "a", "type": "invert"}, {"name": "b", "type": "invert"}, {"name": "out", "type": "output"}],
        "connections": [{"from": "a", "to": "b"}, {"from": "b", "to": "a"}, {"from": "a", "to": "out"}]})")
                    .has_value());
}

TEST_CASE("material graph: bake is deterministic across thread counts and tiles without a seam", "[asset][e4][material_graph]") {
    auto g = parse_material_graph(graph_text(true));
    REQUIRE(g.has_value());
    auto a = bake_material_graph(*g, 64, 1);
    auto b = bake_material_graph(*g, 64, 4);
    REQUIRE(a.has_value());
    REQUIRE(b.has_value());
    CHECK(pack_material_maps(*a) == pack_material_maps(*b));
    const MatSeamStats tiled = material_seam_delta_e(a->albedo, 64);
    CHECK(tiled.excess <= 2.0);

    auto u = parse_material_graph(graph_text(false));
    REQUIRE(u.has_value());
    auto c = bake_material_graph(*u, 64, 2);
    REQUIRE(c.has_value());
    const MatSeamStats untiled = material_seam_delta_e(c->albedo, 64);
    CHECK(untiled.excess > tiled.excess); // the control shows the seam the cosine blend removes

    const auto unpacked = unpack_material_maps(pack_material_maps(*a), 64);
    CHECK(unpacked.albedo == a->albedo);
    CHECK(unpacked.roughness == a->roughness);
}

TEST_CASE("material graph: Slang source evaluates every node once per texel", "[asset][e4][material_graph]") {
    auto g = parse_material_graph(graph_text(true));
    REQUIRE(g.has_value());
    const std::string src = material_graph_slang_source(*g);
    CHECK(src.find("cs_material_bake") != std::string::npos);
    CHECK(src.find("#include \"FastNoiseLite.hlsl\"") != std::string::npos);
    // One shared FastNoise Lite call site (inside the [noinline] tile_noise loop).
    usize calls = 0;
    for (usize p = src.find("fnlGetNoise2D("); p != std::string::npos; p = src.find("fnlGetNoise2D(", p + 1)) ++calls;
    CHECK(calls == 1);
    CHECK(src.find("const float4 v0 = m0(uv") != std::string::npos);
}

TEST_CASE("material graph: Material Maker .ptex subset imports with warnings", "[asset][e4][material_graph]") {
    constexpr std::string_view ptex = R"({"name": "g", "label": "rusty", "type": "graph",
      "nodes": [
        {"name": "fbm2", "type": "fbm2", "parameters": {"noise": 2, "scale_x": 4, "scale_y": 4, "iterations": 5, "persistence": 0.5, "folds": 1}},
        {"name": "colorize", "type": "colorize", "parameters": {"gradient": {"interpolation": 1, "points": [
          {"pos": 0, "r": 0.1, "g": 0.05, "b": 0.0, "a": 1}, {"pos": 1, "r": 0.8, "g": 0.4, "b": 0.1, "a": 1}]}}},
        {"name": "Material", "type": "material", "parameters": {"roughness": 0.9, "metallic": 0}}],
      "connections": [{"from": "fbm2", "from_port": 0, "to": "colorize", "to_port": 0},
                      {"from": "colorize", "from_port": 0, "to": "Material", "to_port": 0}]})";
    auto g = parse_material_graph(ptex);
    REQUIRE(g.has_value());
    CHECK(g->source_format == "ptex");
    CHECK(g->name == "rusty");
    CHECK_FALSE(g->warnings.empty()); // folds ignored
    auto maps = bake_material_graph(*g, 32, 2);
    REQUIRE(maps.has_value());
    CHECK(std::abs(maps->roughness.front() - 0.9f) < 1e-6f);
    CHECK_FALSE(parse_material_graph(R"({"type": "graph", "nodes": [{"name": "x", "type": "sdf3d_box"}]})").has_value());
}

#ifdef YR_E4_EFFECTS_DIR
TEST_CASE("efkefc: editor data decodes and converts to a VFX recipe", "[asset][e4][efkefc]") {
    auto f = load_efkefc(std::string(YR_E4_EFFECTS_DIR) + "/e4_spark_fountain.efkefc");
    REQUIRE(f.has_value());
    CHECK(f->project.name == "EffekseerProject");
    CHECK(f->project.find("Root/Children/Node/CommonValues/Generation/GenerationTime/Center") != nullptr);
    auto c = convert_efkefc_to_vfx_recipe(*f, "fountain");
    REQUIRE(c.has_value());
    REQUIRE(c->report.layers == 1);
    const EfkLayerReport& l = c->report.layer_reports.front();
    CHECK(l.drawing == "sprite");
    CHECK(std::abs(l.alive_estimate - 2000.0) < 1.0); // 100 frame life / 0.05 frame interval
    CHECK(c->recipe_json.find("\"blend\": \"additive\"") != std::string::npos);

    auto r = load_efkefc(std::string(YR_E4_EFFECTS_DIR) + "/e4_ribbon_spiral.efkefc");
    REQUIRE(r.has_value());
    auto rc = convert_efkefc_to_vfx_recipe(*r, "ribbon");
    REQUIRE(rc.has_value());
    CHECK(rc->report.layers == 2);
    CHECK_FALSE(rc->report.layer_reports.front().dropped.empty()); // parent spin cannot be carried

    const std::vector<u8> junk{'N', 'O', 'P', 'E', 0, 0, 0, 0};
    CHECK_FALSE(read_efkefc(junk).has_value());
}
#endif
