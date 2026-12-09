// P1 QA tools over MCP: mesh.lint `quality`, mesh.shape_diff, and the batch.run conditional DAG
// (QA pass runs everything, an injected defect skips the follow-up; invalid DAGs are refused).
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/mesh_recipe.hpp"
#include "yunreal/asset/mesh_shape_diff.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace {

namespace fs = std::filesystem;

constexpr const char* kTable = R"({"parts":[
 {"name":"leg0","shape":{"op":"translate","offset":[-0.45,0.35,-0.25],"children":[{"op":"box","size":[0.05,0.7,0.05]}]}},
 {"name":"leg1","shape":{"op":"translate","offset":[0.45,0.35,-0.25],"children":[{"op":"box","size":[0.05,0.7,0.05]}]}},
 {"name":"leg2","shape":{"op":"translate","offset":[-0.45,0.35,0.25],"children":[{"op":"box","size":[0.05,0.7,0.05]}]}},
 {"name":"leg3","shape":{"op":"translate","offset":[0.45,0.35,0.25],"children":[{"op":"box","size":[0.05,0.7,0.05]}]}},
 {"name":"top","shape":{"op":"translate","offset":[0,0.72,0],"children":[{"op":"box","size":[1,0.04,0.6]}]}}]})";

/// The table with a vase hovering 4 cm above its top (a mechanical lint failure).
std::string floating_vase() {
    std::string json = kTable;
    json.insert(json.rfind(']'), R"(,{"name":"vase","shape":{"op":"translate","offset":[0,0.83,0],"children":[{"op":"box","size":[0.1,0.1,0.1]}]}})");
    return json;
}

/// A flat cone roof: unbevelled 31 degree rim (razor edge) and a 32-way apex (shading pinch).
constexpr const char* kRoof =
    R"({"parts":[{"name":"roof","shape":{"op":"translate","offset":[0,0.15,0],"children":[{"op":"cone","radius":0.5,"height":0.3}]}}]})";

struct Project {
    fs::path base, root, scene, outside;
    yr::ecs::World world;
    std::unique_ptr<yr::ai_bridge::IMcpToolRegistry> registry = yr::ai_bridge::create_mcp_registry();

    Project() {
        base = fs::temp_directory_path() /
               ("yr_qadag_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        root = base / "project";
        scene = root / "scenes";
        outside = base / "outside";
        fs::create_directories(scene);
        fs::create_directories(outside);
#ifdef _WIN32
        const std::string cmd =
            "cmd /c mklink /J \"" + (root / "link").string() + "\" \"" + outside.string() + "\" >nul";
        REQUIRE(std::system(cmd.c_str()) == 0);
#else
        fs::create_directory_symlink(outside, root / "link");
#endif
        yr::ai_bridge::McpEngineHooks hooks;
        hooks.active_scene_dir = [this] { return scene; };
        hooks.writable_roots = {root};
        yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));
    }
    ~Project() {
        std::error_code ec;
        fs::remove(root / "link", ec);
        fs::remove_all(base, ec);
    }
    yr::Result<std::string> call(const char* tool, const std::string& args) { return registry->invoke(tool, args); }

    /// Front silhouette of `recipe` as an alpha-masked .png at `path` (scene relative).
    void write_reference(const std::string& recipe, const fs::path& path) {
        const auto model = yr::asset::build_mesh_recipe(recipe);
        REQUIRE(model.has_value());
        const auto mask = yr::asset::render_silhouette(model->parts, yr::asset::ShapeView::front, 800, 600, 40);
        REQUIRE(mask.has_value());
        yr::asset::ImageRgba8 img{.width = mask->width, .height = mask->height};
        img.pixels.assign(static_cast<std::size_t>(img.width) * img.height * 4, 0);
        for (std::size_t i = 0; i < mask->pixels.size(); ++i) {
            img.pixels[i * 4] = 200;
            img.pixels[i * 4 + 3] = mask->pixels[i] ? 255 : 0;
        }
        fs::create_directories((scene / path).parent_path());
        REQUIRE(yr::asset::write_png_rgba8((scene / path).string(), img).has_value());
    }
};

glz::generic parse(const std::string& json) {
    glz::generic doc{};
    REQUIRE_FALSE(glz::read_json(doc, json));
    return doc;
}

bool has_failure(const glz::generic& gate, const std::string& metric) {
    return std::ranges::any_of(gate["failures"].get_array(),
                               [&](const auto& f) { return f["metric"].get_string() == metric; });
}

} // namespace

TEST_CASE("mesh.lint quality: clean recipe passes, razor / pinch recipe fails with waivers", "[ai_bridge][mesh_quality]") {
    Project p;
    const auto clean = p.call("mesh.lint", std::string(R"({"quality":{},"recipe":)") + kTable + "}");
    REQUIRE(clean.has_value());
    auto doc = parse(*clean);
    CHECK(doc["ok"].get_boolean());
    CHECK(doc["quality"]["total"]["has_uv"].get_boolean());
    CHECK(doc["quality"]["total"]["razor_edge_ratio"].get_number() == 0.0);
    // Without quality the response is exactly the old shape.
    const auto old = p.call("mesh.lint", std::string(R"({"recipe":)") + kTable + "}");
    REQUIRE(old.has_value());
    CHECK_FALSE(parse(*old).contains("quality"));

    const auto gate = p.call("mesh.lint", std::string(R"({"output_mode":"gate","quality":{},"recipe":)") + kRoof + "}");
    REQUIRE(gate.has_value());
    CHECK(gate->size() <= 1800);
    doc = parse(*gate);
    CHECK_FALSE(doc["passed"].get_boolean());
    CHECK(has_failure(doc, "razor_edge_ratio"));
    CHECK(has_failure(doc, "shading_pinch_count"));
    // Applying the suggested waivers to /quality passes the same mesh.
    std::string quality = "{";
    for (const auto& op : doc["suggested_patches"].get_array()) {
        const std::string path = op["path"].get_string();
        REQUIRE(path.starts_with("/quality/"));
        std::string value;
        REQUIRE_FALSE(glz::write_json(op["value"], value));
        quality += (quality.size() > 1 ? "," : "") + std::string("\"") + path.substr(9) + "\":" + value;
    }
    quality += "}";
    const auto waived = p.call("mesh.lint", R"({"output_mode":"gate","quality":)" + quality + R"(,"recipe":)" + kRoof + "}");
    REQUIRE(waived.has_value());
    CHECK(parse(*waived)["passed"].get_boolean());

    CHECK_FALSE(p.call("mesh.lint", std::string(R"({"quality":{"nope":1},"recipe":)") + kTable + "}").has_value());
}

TEST_CASE("mesh.lint quality reads .glb UVs", "[ai_bridge][mesh_quality]") {
    Project p;
    REQUIRE(p.call("mesh.generate", std::string(R"({"output_path":"props/t.glb","recipe":)") + kTable + "}").has_value());
    // Box-projected UVs tile, so a .glb (unique-UV default) reports their overlap ...
    const auto tiled = p.call("mesh.lint", R"({"glb_path":"props/t.glb","quality":{}})");
    REQUIRE(tiled.has_value());
    auto doc = parse(*tiled);
    CHECK_FALSE(doc["ok"].get_boolean());
    CHECK(doc["quality"]["total"]["uv_overlap_ratio"].get_number() > 0.3);
    CHECK(doc["lint"]["defects"].get_array()[0]["type"].get_string() == "uv_overlap");
    // ... and passes once the overlap check is off; texel density stays even.
    const auto ok = p.call("mesh.lint", R"({"glb_path":"props/t.glb","quality":{"check_uv_overlap":false}})");
    REQUIRE(ok.has_value());
    doc = parse(*ok);
    CHECK(doc["ok"].get_boolean());
    CHECK(doc["quality"]["total"]["texel_density_cv"].get_number() < 0.05);
}

TEST_CASE("mesh.shape_diff compares against a reference png and writes an overlay", "[ai_bridge][shape_diff]") {
    Project p;
    p.write_reference(kTable, "refs/table.png");
    const auto self = p.call("mesh.shape_diff", std::string(R"({"resolution":512,"reference_path":"refs/table.png","recipe":)") + kTable + "}");
    REQUIRE(self.has_value());
    auto doc = parse(*self);
    CHECK(doc["passed"].get_boolean());
    CHECK(doc["silhouette_iou"].get_number() >= 0.95);
    CHECK(doc["aspect_ratio_err_pct"].get_number() <= 2.0);

    // The table stretched 1.5x along X.
    std::string wide = kTable;
    for (std::size_t at = 0; (at = wide.find("\"shape\":", at)) != std::string::npos;) {
        const std::size_t open = at + 8;
        const std::size_t close = wide.find("]}]}", open) + 4;
        wide.insert(close, "]}");
        wide.insert(open, R"({"op":"scale","factor":[1.5,1,1],"children":[)");
        at = close;
    }
    const auto gate = p.call("mesh.shape_diff", R"({"output_mode":"gate","reference_path":"refs/table.png","diff_overlay_out":"refs/diff.png","recipe":)" + wide + "}");
    REQUIRE(gate.has_value());
    CHECK(gate->size() <= 1800);
    doc = parse(*gate);
    CHECK_FALSE(doc["passed"].get_boolean());
    CHECK(has_failure(doc, "silhouette_iou"));
    // A table is ambiguous without scale: "1.5x wider" fits no worse than "legs too short", so the
    // MCP test checks the verdict; the per-slice stretch hint is proven on a stepped tower in
    // test_mesh_shape_diff.cpp.
    CHECK(has_failure(doc, "aspect_ratio_err_pct"));
    CHECK(fs::exists(p.scene / "refs" / "diff.png"));

    // Path policy: no overwrite without asking, never the reference itself, never outside.
    const std::string base = std::string(R"(,"recipe":)") + kTable + "}";
    auto r = p.call("mesh.shape_diff", R"({"reference_path":"refs/table.png","diff_overlay_out":"refs/diff.png")" + base);
    CHECK((!r && r.error().code == yr::ErrorCode::AlreadyExists));
    CHECK_FALSE(p.call("mesh.shape_diff", R"({"reference_path":"refs/table.png","overwrite":true,"diff_overlay_out":"refs/table.png")" + base).has_value());
    CHECK_FALSE(p.call("mesh.shape_diff", R"({"reference_path":"../../../outside.png")" + base).has_value());
    CHECK_FALSE(p.call("mesh.shape_diff", R"({"reference_path":"refs/table.png","diff_overlay_out":"../link/x.png")" + base).has_value());
    CHECK_FALSE(fs::exists(p.outside / "x.png"));
    CHECK_FALSE(p.call("mesh.shape_diff", R"({"reference_path":"refs/table.png","view":"back")" + base).has_value());
}

TEST_CASE("batch.run: QA pass runs every step, a QA failure skips the follow-up", "[ai_bridge][batch]") {
    Project p;
    p.write_reference(kTable, "refs/table.png");
    const auto dag = [](const std::string& recipe, const char* out) {
        return std::string(R"({"steps":[
          {"id":"gen","tool":"mesh.generate","params":{"output_path":")") + out + R"(","recipe":)" + recipe + R"(}},
          {"id":"lint","tool":"mesh.lint","params":{"glb_path":"@gen.path","output_mode":"gate"}},
          {"id":"shape","tool":"mesh.shape_diff","only_if_pass":"lint","params":{"glb_path":"@gen.path","reference_path":"refs/table.png","resolution":512,"output_mode":"gate"}}]})";
    };
    const auto good = p.call("batch.run", dag(kTable, "props/good.glb"));
    REQUIRE(good.has_value());
    auto doc = parse(*good);
    CHECK(doc["status"].get_string() == "ok");
    CHECK(doc["passed"].get_boolean());
    CHECK(doc["ok_count"].get_number() == 3);
    for (const auto& s : doc["steps"].get_array()) {
        CHECK(s["status"].get_string() == "ok");
        CHECK(s["duration_ms"].get_number() >= 0.0);
    }
    CHECK(doc["steps"].get_array()[1]["output"]["passed"].get_boolean());
    CHECK(doc["steps"].get_array()[0]["summary"]["path"].get_string() == "props/good.glb");

    const auto bad = p.call("batch.run", dag(floating_vase(), "props/bad.glb"));
    REQUIRE(bad.has_value());
    doc = parse(*bad);
    CHECK(doc["status"].get_string() == "ok"); // nothing failed to run ...
    CHECK_FALSE(doc["passed"].get_boolean());  // ... but the QA did not pass
    const auto& steps = doc["steps"].get_array();
    CHECK(steps[0]["status"].get_string() == "ok");
    CHECK(steps[1]["status"].get_string() == "ok");
    CHECK_FALSE(steps[1]["passed"].get_boolean());
    CHECK(steps[2]["status"].get_string() == "skipped");
    CHECK(steps[2]["reason"].get_string().find("lint") != std::string::npos);
    CHECK(doc["skipped_count"].get_number() == 1);

    // Gate receipt: short, names the step that did not pass and the skipped one.
    const std::string gated = dag(floating_vase(), "props/bad2.glb");
    const auto g = p.call("batch.run", gated.substr(0, gated.size() - 1) + R"(,"output_mode":"gate"})");
    REQUIRE(g.has_value());
    CHECK(g->size() <= 1800);
    doc = parse(*g);
    CHECK_FALSE(doc["passed"].get_boolean());
    // gen (its own lint is not ok) and lint did not pass; shape was skipped.
    REQUIRE(doc["failures"].get_array().size() == 3);
    CHECK(doc["failures"].get_array()[0]["code"].get_string() == "not_passed");
    CHECK(doc["failures"].get_array()[1]["code"].get_string() == "not_passed");
    CHECK(doc["failures"].get_array()[2]["code"].get_string() == "skipped");

    // A failed tool call fails its step and skips its readers; independent steps still run.
    const auto broken = p.call("batch.run", R"({"steps":[
      {"id":"a","tool":"mesh.lint","params":{"glb_path":"missing.glb"}},
      {"id":"b","tool":"mesh.lint","params":{"glb_path":"@a.path"}},
      {"id":"c","tool":"tools.index"}]})");
    REQUIRE(broken.has_value());
    doc = parse(*broken);
    CHECK(doc["status"].get_string() == "failed");
    CHECK(doc["steps"].get_array()[0]["status"].get_string() == "failed");
    CHECK(doc["steps"].get_array()[1]["status"].get_string() == "skipped");
    CHECK(doc["steps"].get_array()[2]["status"].get_string() == "ok");
}

TEST_CASE("batch.run refuses invalid DAGs in dry_run and in a real run", "[ai_bridge][batch]") {
    Project p;
    const auto refused = [&](const std::string& steps) {
        for (const char* dry : {"true", "false"}) {
            const auto r = p.call("batch.run", R"({"dry_run":)" + std::string(dry) + R"(,"steps":)" + steps + "}");
            CHECK_FALSE(r.has_value());
        }
    };
    refused(R"([{"id":"a","tool":"tools.index","only_if_pass":"b"},{"id":"b","tool":"tools.index","only_if_pass":"a"}])");
    refused(R"([{"id":"a","tool":"tools.domain","params":{"domain":"@a.x"}}])");
    refused(R"([{"id":"a","tool":"tools.domain","params":{"domain":"@b.domains.0.domain"}},{"id":"b","tool":"tools.domain","params":{"domain":"@a.domain"}}])");
    refused(R"([{"id":"a","tool":"batch.run","params":{"steps":[]}}])");
    refused(R"([{"id":"a","tool":"tools.domain","params":{"domain":"@ghost.domain"}}])");
    refused(R"([{"id":"a","tool":"tools.index","only_if_pass":"ghost"}])");
    refused(R"([{"id":"a","tool":"tools.index"},{"id":"a","tool":"tools.index"}])");
    refused(R"([{"id":"a","tool":"no.such_tool"}])");
    refused(R"([{"id":"a.b","tool":"tools.index"}])");
    refused(R"([])");
    std::string many = "[";
    for (int i = 0; i < 33; ++i) {
        many += (i ? "," : "") + std::string(R"({"id":"s)") + std::to_string(i) + R"(","tool":"tools.index"})";
    }
    refused(many + "]");

    // A valid plan under dry_run: ordered by dependencies, nothing runs.
    const auto plan = p.call("batch.run", R"({"dry_run":true,"steps":[
      {"id":"late","tool":"mesh.generate","only_if_pass":"first","params":{"output_path":"x.glb","recipe":{"parts":[]}}},
      {"id":"first","tool":"tools.index"}]})");
    REQUIRE(plan.has_value());
    const auto doc = parse(*plan);
    CHECK(doc["status"].get_string() == "valid");
    CHECK(doc["order"].get_array()[0].get_string() == "first");
    CHECK(doc["steps"].get_array()[0]["status"].get_string() == "planned");
    CHECK_FALSE(fs::exists(p.scene / "x.glb"));

    // References substitute typed values; "@@" escapes a literal.
    const auto chained = p.call("batch.run", R"({"steps":[
      {"id":"idx","tool":"tools.index"},
      {"id":"dom","tool":"tools.domain","params":{"domain":"@idx.domains.0.domain"}},
      {"id":"lit","tool":"tools.domain","params":{"domain":"@@nothing"}}]})");
    REQUIRE(chained.has_value());
    const auto c = parse(*chained);
    CHECK(c["steps"].get_array()[1]["status"].get_string() == "ok");
    CHECK(c["steps"].get_array()[1]["output"]["domain"].get_string() == "scene");
    CHECK(c["steps"].get_array()[2]["status"].get_string() == "failed");
    CHECK(c["steps"].get_array()[2]["error"].get_string().find("@nothing") != std::string::npos);
}

TEST_CASE("batch.run and mesh.shape_diff are exposed through tools.*", "[ai_bridge][batch]") {
    Project p;
    const auto index = p.call("tools.index", "{}");
    REQUIRE(index.has_value());
    const auto idx = parse(*index);
    CHECK(std::ranges::any_of(idx["domains"].get_array(), [](const auto& d) { return d["domain"].get_string() == "batch"; }));
    const auto dom = p.call("tools.domain", R"({"domain":"batch"})");
    REQUIRE(dom.has_value());
    CHECK(parse(*dom)["tools"].get_array()[0]["name"].get_string() == "batch.run");
    const auto mesh = p.call("tools.domain", R"({"domain":"mesh"})");
    REQUIRE(mesh.has_value());
    CHECK(mesh->find("mesh.shape_diff") != std::string::npos);
    const auto described = p.call("tools.describe", R"({"tool":"batch.run","fields":["steps"]})");
    REQUIRE(described.has_value());
    CHECK(parse(*described)["input_schema"]["properties"].contains("steps"));
    const auto templ = p.call("tools.template", R"({"tool":"mesh.shape_diff"})");
    REQUIRE(templ.has_value());
    CHECK(parse(*templ)["arguments"].contains("reference_path"));
}
