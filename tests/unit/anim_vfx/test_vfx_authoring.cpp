// AI VFX P3: motifs, semantic knobs, style / camera profiles, linter, LLM catalog.
#include "vfx_review_sheet.hpp"
#include "yunreal/render/vfx_recipe.hpp"
#include "yunreal/core/source_path.hpp"
#include "test_temp.hpp"

#include <catch2/catch_test_macros.hpp>
#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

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

VfxRecipe parse_ok(const std::string& json, std::string_view style = {}) {
    auto r = parse_vfx_recipe(json, schema(), style);
    INFO(json);
    INFO((r ? std::string() : r.error().message));
    REQUIRE(r.has_value());
    return *r;
}

std::string dump(const VfxRecipe& r) {
    std::string s;
    (void)glz::write_json(r, s);
    return s;
}

/// The P2 sample with `knobs` inserted at the top level.
std::string vortex_with(const std::string& knobs) {
    std::string json = read_file(repo_root() / "samples" / "vfx" / "vortex_p2.yun.vfx.json");
    const auto at = json.find("\"layers\"");
    return json.substr(0, at) + "\"knobs\": " + knobs + ",\n  " + json.substr(at);
}

} // namespace

TEST_CASE("VFX knobs: identity knobs leave the recipe unchanged", "[vfx][p3][knobs]") {
    const auto plain = parse_ok(read_file(repo_root() / "samples" / "vfx" / "vortex_p2.yun.vfx.json"));
    const auto identity = parse_ok(vortex_with(
        R"({"intensity":1,"scale":1,"speed":1,"density":1,"lifetime":1,"readability":0,"color":{"hue":0,"saturation":1}})"));
    CHECK(dump(plain) == dump(identity));
}

TEST_CASE("VFX knobs: each knob drives its low-level values", "[vfx][p3][knobs]") {
    const auto base = parse_ok(vortex_with("{}"));
    const auto& b0 = base.layers[0];

    const auto dense = parse_ok(vortex_with(R"({"density":2})"));
    CHECK(dense.layers[0].count == b0.count * 2);

    const auto big = parse_ok(vortex_with(R"({"scale":2})"));
    CHECK(big.layers[0].size[1] == b0.size[1] * 2.0f);
    CHECK(big.layers[0].emitter.radius == b0.emitter.radius * 2.0f);
    CHECK(big.layers[0].forces.vortex.tangential == b0.forces.vortex.tangential * 2.0f);
    CHECK(big.bounds.max[1] == base.bounds.max[1] * 2.0f);

    const auto fast = parse_ok(vortex_with(R"({"speed":2})"));
    CHECK(fast.layers[0].lifetime_sec == b0.lifetime_sec / 2.0f);
    CHECK(fast.layers[0].forces.drag == b0.forces.drag * 2.0f);
    CHECK(fast.layers[0].count == b0.count);

    const auto longer = parse_ok(vortex_with(R"({"lifetime":2})"));
    CHECK(longer.layers[0].lifetime_sec == b0.lifetime_sec * 2.0f);
    CHECK(longer.layers[0].count == b0.count * 2); // emission rate kept

    const auto bright = parse_ok(vortex_with(R"({"intensity":2})"));
    CHECK(bright.layers[2].intensity == base.layers[2].intensity * 2.0f);

    // Hue +120 deg turns pure red into (near) pure green; saturation 0 gives grey.
    const auto hue = parse_ok(
        R"({"version":"0","name":"h","knobs":{"color":{"hue":120}},"layers":[{"name":"a","renderer":"sprite","count":1,"lifetime_sec":1,"color_start":[1,0,0,1]}]})");
    CHECK(std::abs(hue.layers[0].color_start[0]) < 1e-4f);
    CHECK(std::abs(hue.layers[0].color_start[1] - 1.0f) < 1e-4f);
    const auto grey = parse_ok(
        R"({"version":"0","name":"h","knobs":{"color":{"saturation":0}},"layers":[{"name":"a","renderer":"sprite","count":1,"lifetime_sec":1,"color_start":[1,0,0,1]}]})");
    CHECK(grey.layers[0].color_start[0] == grey.layers[0].color_start[1]);

    // Readability boosts only far-LOD layers (funnel_silhouette), not near/combat ones (funnel).
    const auto readable = parse_ok(vortex_with(R"({"readability":0.5})"));
    CHECK(readable.layers[0].count == b0.count);
    CHECK(readable.layers[1].count > base.layers[1].count);
    CHECK(readable.layers[1].size[1] == base.layers[1].size[1] * 1.5f);
    CHECK(readable.layers[1].color_end[3] > base.layers[1].color_end[3]);

    // Layer knobs multiply the recipe's; baking leaves identity knobs behind.
    const auto both = parse_ok(
        R"({"version":"0","name":"k","knobs":{"density":2},"layers":[{"name":"a","renderer":"sprite","count":10,"lifetime_sec":1,"knobs":{"density":3}}]})");
    CHECK(both.layers[0].count == 60u);
    CHECK(both.knobs.density == 1.0f);
    CHECK(both.layers[0].knobs.density == 1.0f);
}

TEST_CASE("VFX knobs past the particle limit fail with a fix", "[vfx][p3][knobs]") {
    auto r = parse_vfx_recipe(
        R"({"version":"0","name":"k","knobs":{"density":2},"layers":[{"name":"a","renderer":"sprite","count":100000,"lifetime_sec":1},
             {"name":"b","renderer":"sprite","count":100000,"lifetime_sec":1}]})",
        schema());
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().message.find("Fix:") != std::string::npos);
    CHECK(r.error().message.find("after knobs") != std::string::npos);
}

TEST_CASE("VFX motifs: presets fill the layer, its own keys win", "[vfx][p3][motif]") {
    const auto r = parse_ok(
        R"({"version":"0","name":"m","layers":[{"name":"a","motif":"burst"},{"name":"b","motif":"burst","count":7,"emitter":{"position":[0,2,0]}}]})");
    CHECK(r.layers[0].emission == "burst");
    CHECK(r.layers[0].count == 400u);
    CHECK(r.layers[0].motif == "burst");
    CHECK(r.layers[1].count == 7u);
    CHECK(r.layers[1].emitter.position[1] == 2.0f);
    CHECK(r.layers[1].emitter.shape == "sphere"); // nested preset keys survive the merge
    for (const auto m : kVfxMotifNames) {
        CHECK_FALSE(vfx_motif_preset(m).empty());
        parse_ok(R"({"version":"0","name":"m","layers":[{"name":"a","motif":")" + std::string(m) + "\"}]}");
    }
}

TEST_CASE("VFX motifs the renderer cannot draw are rejected with a fix", "[vfx][p3][motif]") {
    for (const char* m : {"screen", "decal", "dissolve", "burts"}) {
        auto r = parse_vfx_recipe(std::string(R"({"version":"0","name":"m","layers":[{"name":"a","motif":")") + m + "\"}]}", schema());
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().message.find("$.layers[0].motif") != std::string::npos);
        CHECK(r.error().message.find("Fix: use one of burst") != std::string::npos);
    }
}

TEST_CASE("VFX styles: realistic is the identity, toon bands and saturates", "[vfx][p3][style]") {
    const std::string json = read_file(repo_root() / "samples" / "vfx" / "vortex_p2.yun.vfx.json");
    const auto real = parse_ok(json);
    const auto real2 = parse_ok(json, "realistic");
    CHECK(dump(real) == dump(real2));
    const auto toon = parse_ok(json, "toon");
    CHECK(toon.style == "toon");
    for (const auto& l : toon.layers) CHECK(l.bands == 2u);
    CHECK(toon.layers[2].intensity == real.layers[2].intensity * 0.5f);        // additive glow halved
    CHECK(toon.layers[1].color_end[3] == real.layers[1].color_end[3] * 1.5f);  // alpha fill denser
    CHECK_FALSE(parse_vfx_recipe(json, schema(), "anime").has_value());
}

TEST_CASE("VFX camera profiles", "[vfx][p3][camera]") {
    for (const auto name : kVfxCameraNames) REQUIRE(cli::vfx_camera_profile(name).has_value());
    CHECK(cli::vfx_camera_profile("topdown")->min_far_coverage == 0.02f);
    CHECK(cli::vfx_camera_profile("fps")->max_near_occlusion == 0.30f);
    CHECK(cli::vfx_camera_profile("review")->max_near_occlusion == 1.0f);
    auto bad = cli::vfx_camera_profile("vr");
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error().message.find("Fix:") != std::string::npos);
}

TEST_CASE("VFX schema errors carry a fix", "[vfx][p3][lint]") {
    const auto msg = [](const std::string& json) {
        auto r = parse_vfx_recipe(json, schema());
        REQUIRE_FALSE(r.has_value());
        return r.error().message;
    };
    const auto unknown = msg(R"({"version":"0","name":"m","layers":[{"name":"a","motif":"burst","densty":2}]})");
    CHECK(unknown.find("unknown key \"densty\". Fix: remove it or use one of:") != std::string::npos);
    CHECK(unknown.find("knobs") != std::string::npos);
    CHECK(msg(R"({"version":"0","name":"m","layers":[{"name":"a","motif":"burst","count":0}]})").find("Fix: keep it within [1, 262144]") !=
          std::string::npos);
    CHECK(msg(R"({"version":"0","name":"m","layers":[{"name":"a"}]})").find("Fix: add \"renderer\"") != std::string::npos);
}

TEST_CASE("VFX linter warns with fixes", "[vfx][p3][lint]") {
    const auto r = parse_ok(
        R"({"version":"0","name":"l","prewarm_sec":0.9,"budget":{"high":100},"layers":[
            {"name":"ghost","renderer":"sprite","count":10,"lifetime_sec":1,"color_start":[1,1,1,0],"color_end":[1,1,1,0],"lods":["near"]},
            {"name":"boom","motif":"burst","lods":["near"],"emitter":{"position":[9,0,0]}},
            {"name":"trail","motif":"trail","lifetime_sec":0.4,"lods":["near"]}]})");
    const auto issues = lint_vfx_recipe(r);
    const auto has = [&](std::string_view path, std::string_view text) {
        return std::ranges::any_of(issues, [&](const VfxLintIssue& i) {
            return i.path == path && i.message.find(text) != std::string::npos && !i.fix.empty() && i.severity == "warning";
        });
    };
    CHECK(has("$.layers[0]", "never visible"));
    CHECK(has("$.layers[1].emitter.position", "outside bounds"));
    CHECK(has("$.prewarm_sec", "burst \"boom\""));
    CHECK(has("$.layers[2].ribbon_points", "dies before"));
    CHECK(has("$.layers", "far LOD"));
    CHECK(has("$.budget.high", "above budget.high"));

    for (const auto& e : std::filesystem::directory_iterator(repo_root() / "samples" / "vfx" / "motifs")) {
        auto m = load_vfx_recipe(e.path());
        INFO(e.path().string());
        REQUIRE(m.has_value());
        CHECK(lint_vfx_recipe(*m).empty());
    }
}

TEST_CASE("vfx-lint exit codes", "[vfx][p3][lint][cli]") {
    const auto tmp = yr::test::unique_temp_path("yr_vfx_lint");
    std::filesystem::create_directories(tmp);
    const auto run = [&](const std::string& json) {
        std::ofstream(tmp / "r.json", std::ios::binary) << json;
        const std::string path = (tmp / "r.json").string();
        std::vector<std::string_view> args{path};
        return cli::handle_vfx_lint(args);
    };
    CHECK(run(R"({"version":"0","name":"ok","layers":[{"name":"a","motif":"field"}]})") == 0);
    CHECK(run(R"({"version":"0","name":"warn","layers":[{"name":"a","motif":"field","lods":["near"]}]})") == 0);
    CHECK(run(R"({"version":"0","name":"bad","layers":[{"name":"a","motif":"screen"}]})") == 2);
    CHECK(run("{ not json") == 2);
    const std::string missing = (tmp / "missing.json").string();
    std::vector<std::string_view> args{missing};
    CHECK(cli::handle_vfx_lint(args) == 1);
    std::filesystem::remove_all(tmp);
}

TEST_CASE("VFX LLM catalog: examples parse, every axis is documented, it stays small", "[vfx][p3][catalog]") {
    std::string doc = read_file(repo_root() / "docs" / "ai" / "vfx-catalog.md");
    std::erase(doc, '\r'); // core.autocrlf=true checks the doc out as CRLF.
    REQUIRE_FALSE(doc.empty());
    // ponytail: ~3 bytes per token for mixed Korean / JSON; a real tokenizer is not worth a dependency.
    CHECK(doc.size() < 3u * 4000u);
    for (const auto m : kVfxMotifNames) CHECK(doc.find("`" + std::string(m) + "`") != std::string::npos);
    for (const auto s : kVfxStyleNames) CHECK(doc.find("`" + std::string(s) + "`") != std::string::npos);
    for (const auto c : kVfxCameraNames) CHECK(doc.find("`" + std::string(c) + "`") != std::string::npos);
    for (const char* k : {"intensity", "scale", "speed", "density", "color", "lifetime", "readability"}) {
        CHECK(doc.find(std::string("| `") + k + "`") != std::string::npos);
    }
    usize examples = 0;
    for (usize at = doc.find("```json\n"); at != std::string::npos; at = doc.find("```json\n", at)) {
        at += 8;
        const usize end = doc.find("```", at);
        REQUIRE(end != std::string::npos);
        const auto example = parse_ok(doc.substr(at, end - at));
        CHECK(lint_vfx_recipe(example).empty()); // vfx-lint clean, not just parseable
        ++examples;
    }
    CHECK(examples >= 3u);
}

TEST_CASE("vortex_p3 passes the gates in all four style x camera combinations", "[vfx][p3][review][cli][vulkan]") {
    const auto tmp = yr::test::unique_temp_path("yr_vfx_p3_combos");
    std::filesystem::remove_all(tmp);
    const std::string recipe = (repo_root() / "samples" / "vfx" / "vortex_p3.yun.vfx.json").string();
    for (const char* style : {"realistic", "toon"}) {
        for (const char* camera : {"topdown", "fps"}) {
            const std::string dir = (tmp / (std::string(style) + "_" + camera)).string();
            std::vector<std::string_view> args{recipe, "--out", dir, "--p2", "--style", style, "--camera", camera, "--cost-width", "0"};
            INFO(style << " x " << camera);
            CHECK(cli::handle_vfx_review(args) == 0);
            const std::string json = read_file(std::filesystem::path(dir) / "review.json");
            CHECK(json.find("\"camera\": \"" + std::string(camera) + "\"") != std::string::npos);
            CHECK((json.find("\"style\": \"toon\"") != std::string::npos) == (std::string(style) == "toon"));
            CHECK((json.find("near_occlusion") != std::string::npos) == (std::string(camera) == "fps"));
        }
    }
    std::filesystem::remove_all(tmp);
}

TEST_CASE("VFX knobs: non-finite and out-of-range values are rejected", "[vfx][p3][knobs]") {
    struct Knob {
        const char* key;
        const char* too_big;
    };
    // Each knob, written at the recipe and at the layer level.
    for (const Knob k : {Knob{"intensity", "17"}, Knob{"scale", "21"}, Knob{"speed", "21"}, Knob{"density", "21"},
                         Knob{"lifetime", "21"}, Knob{"readability", "1.5"}, Knob{"hue", "361"}, Knob{"saturation", "5"}}) {
        const bool color = std::string_view(k.key) == "hue" || std::string_view(k.key) == "saturation";
        for (const char* v : {"NaN", "Infinity", "-Infinity", "1e999", "1e39", k.too_big, "-1e39"}) {
            const std::string knob = color ? std::string(R"({"color":{")") + k.key + "\":" + v + "}}"
                                           : std::string("{\"") + k.key + "\":" + v + "}";
            for (const bool layer : {false, true}) {
                const std::string json =
                    layer ? R"({"version":"0","name":"k","layers":[{"name":"a","motif":"field","knobs":)" + knob + "}]}"
                          : R"({"version":"0","name":"k","knobs":)" + knob + R"(,"layers":[{"name":"a","motif":"field"}]})";
                INFO(json);
                auto r = parse_vfx_recipe(json, schema());
                REQUIRE_FALSE(r.has_value());
                // Valid JSON numbers fail the schema range (path + fix); NaN / Infinity / overflow are not JSON.
                const bool parse_error = r.error().code == ErrorCode::ParseError;
                CHECK((parse_error || r.error().message.find("Fix: keep it within") != std::string::npos));
                if (!parse_error) CHECK(r.error().message.find(std::string(k.key)) != std::string::npos);
            }
        }
    }
}
