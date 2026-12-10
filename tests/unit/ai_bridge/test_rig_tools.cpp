// rig.qa / rig.weight_edit / rig.auto MCP tools: the clean walker passes the gate, a rig with injected
// defects (bleed, spike, twist spread) fails it, the RFC 6902 patches appended to /weight_edits
// make the re-check pass, rig.weight_edit writes the fixed rig, rig.auto rigs and skins a static
// humanoid, and the sources stay unchanged.
#include <catch2/catch_test_macros.hpp>

#include "rig_defects.hpp"

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/animation/gltf_rig_export.hpp"

#include <glaze/glaze.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

namespace fs = std::filesystem;

struct Project {
    fs::path base, root, scene;
    yr::ecs::World world;
    std::unique_ptr<yr::ai_bridge::IMcpToolRegistry> registry = yr::ai_bridge::create_mcp_registry();

    Project() {
        base = fs::temp_directory_path() /
               ("yr_rig_mcp_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        root = base / "project";
        scene = root / "scenes";
        fs::create_directories(scene / "chars");
        fs::copy_file(fs::path(YR_SAMPLES_DIR) / "anim" / "walker.gltf", scene / "chars" / "walker.gltf");
        yr::ai_bridge::McpEngineHooks hooks;
        hooks.active_scene_dir = [this] { return scene; };
        hooks.writable_roots = {root};
        yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));
    }
    ~Project() {
        std::error_code ec;
        fs::remove_all(base, ec);
    }
    yr::Result<std::string> call(const char* tool, const std::string& args) { return registry->invoke(tool, args); }
    glz::generic ok(const char* tool, const std::string& args) {
        auto r = call(tool, args);
        INFO(tool << " " << args);
        if (!r) FAIL(r.error().message << ": " << r.error().detail);
        glz::generic doc{};
        REQUIRE_FALSE(glz::read_json(doc, *r));
        return doc;
    }
};

std::string to_text(const glz::generic& v) {
    std::string out;
    REQUIRE_FALSE(glz::write_json(v, out));
    return out;
}

std::string file_bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

/// walker with one bleed, one spike and one twist spread, written next to it.
void write_broken(const fs::path& out, std::initializer_list<int> which) {
    using namespace yr::animation;
    auto rig = load_gltf_rig((fs::path(YR_SAMPLES_DIR) / "anim" / "walker.gltf").string());
    REQUIRE(rig.has_value());
    const auto defects = rig_defects::all_defects();
    for (const int d : which) REQUIRE(defects[static_cast<std::size_t>(d)].inject(rig->meshes[0], rig->skin.joints, rig->skin.inverse_bind_matrices) > 0u);
    GltfRigExport ex{.name = "broken", .joints = rig->skin.joints, .inverse_bind = rig->skin.inverse_bind_matrices,
                     .mesh = rig->meshes[0], .clips = rig->clips};
    REQUIRE(write_gltf_rig(out.string(), ex).has_value());
}

} // namespace

TEST_CASE("rig.qa gate: clean rig passes, injected defects fail and the patches fix them", "[ai_bridge][rig]") {
    Project p;
    const auto clean_gate = p.call("rig.qa", R"({"source_path":"chars/walker.gltf","output_mode":"gate"})");
    REQUIRE(clean_gate.has_value());
    INFO(*clean_gate);
    CHECK(clean_gate->size() < 150u);
    CHECK(clean_gate->find("\"passed\":true") != std::string::npos);
    auto full = p.ok("rig.qa", R"({"source_path":"chars/walker.gltf"})");
    CHECK(full["passed"].get_boolean());
    CHECK(full["stressed_joints"].get_number() == 18);
    CHECK(full["vertex_count"].get_number() == 1891);

    write_broken(p.scene / "chars" / "broken.glb", {0, 4, 6});
    const std::string before = file_bytes(p.scene / "chars" / "broken.glb");
    auto gated = p.call("rig.qa", R"({"source_path":"chars/broken.glb","weight_edits":[],"output_mode":"gate"})");
    REQUIRE(gated.has_value());
    INFO("gate " << *gated);
    CHECK(gated->size() <= 1800u);
    glz::generic gate{};
    REQUIRE_FALSE(glz::read_json(gate, *gated));
    CHECK_FALSE(gate["passed"].get_boolean());
    std::string codes;
    for (auto& f : gate["failures"].get_array()) codes += f["code"].get_string() + " ";
    CHECK(codes.find("candy_wrapper") != std::string::npos);
    CHECK(codes.find("limb_drag") != std::string::npos);
    CHECK(codes.find("weight_spike") != std::string::npos);
    auto& patches = gate["suggested_patches"].get_array();
    REQUIRE_FALSE(patches.empty());
    std::string edits;
    for (auto& op : patches) {
        CHECK(op["op"].get_string() == "add");
        CHECK(op["path"].get_string() == "/weight_edits/-");
        edits += (edits.empty() ? "" : ",") + to_text(op["value"]);
    }
    auto again = p.ok("rig.qa", R"({"source_path":"chars/broken.glb","output_mode":"gate","weight_edits":[)" + edits + "]}");
    INFO("re-check " << to_text(again));
    CHECK(again["passed"].get_boolean());
    // rig.qa never writes: the source bytes are unchanged.
    CHECK(file_bytes(p.scene / "chars" / "broken.glb") == before);

    // The same objects are rig.weight_edit ops: write the fixed rig and check it from disk.
    auto written = p.ok("rig.weight_edit", R"({"source_path":"chars/broken.glb","ops":[)" + edits + R"(],"out_path":"chars/fixed.glb"})");
    CHECK(written["changed_vertices"].get_number() > 0);
    CHECK(written["clips"].get_number() == 2);
    CHECK(p.ok("rig.qa", R"({"source_path":"chars/fixed.glb","output_mode":"gate"})")["passed"].get_boolean());
    CHECK(file_bytes(p.scene / "chars" / "broken.glb") == before);
    // No silent replacement, never onto the source, paths confined, bad edits are errors.
    CHECK_FALSE(p.call("rig.weight_edit", R"({"source_path":"chars/broken.glb","ops":[)" + edits + R"(],"out_path":"chars/fixed.glb"})").has_value());
    CHECK_FALSE(p.call("rig.weight_edit", R"({"source_path":"chars/broken.glb","ops":[)" + edits + R"(],"out_path":"chars/broken.glb","overwrite":true})").has_value());
    CHECK_FALSE(p.call("rig.weight_edit", R"({"source_path":"chars/broken.glb","ops":[],"out_path":"chars/x.glb"})").has_value());
    CHECK_FALSE(p.call("rig.qa", R"({"source_path":"../../../outside.glb"})").has_value());
    CHECK_FALSE(p.call("rig.qa", R"({"source_path":"chars/walker.gltf","weight_edits":[{"op":"melt"}]})").has_value());
    CHECK_FALSE(p.call("rig.qa", R"({"source_path":"chars/walker.gltf","options":{"bend_deg":[400]}})").has_value());
}

TEST_CASE("rig.qa gate stays under 1800 B with many spikes", "[ai_bridge][rig]") {
    Project p;
    using namespace yr::animation;
    auto rig = load_gltf_rig((p.scene / "chars" / "walker.gltf").string());
    REQUIRE(rig.has_value());
    // 40 single-vertex spikes on the limbs + every other defect.
    auto& m = rig->meshes[0];
    for (std::size_t v = 0, n = 0; v < m.positions.size() && n < 40; v += 37, ++n) rig_defects::spike(m, rig->skin.joints, static_cast<yr::u32>(v), "head");
    for (const auto& d : rig_defects::all_defects()) (void)d.inject(m, rig->skin.joints, rig->skin.inverse_bind_matrices);
    REQUIRE(write_gltf_rig((p.scene / "chars" / "many.gltf").string(),
                           {.joints = rig->skin.joints, .inverse_bind = rig->skin.inverse_bind_matrices, .mesh = m})
                .has_value());
    for (const char* max_issues : {"1", "8", "50"}) {
        auto gated = p.call("rig.qa", std::string(R"({"source_path":"chars/many.gltf","output_mode":"gate","max_issues":)") + max_issues + "}");
        REQUIRE(gated.has_value());
        CHECK(gated->size() <= 1800u);
        glz::generic gate{};
        REQUIRE_FALSE(glz::read_json(gate, *gated));
        CHECK_FALSE(gate["passed"].get_boolean());
        CHECK(gate["omitted_count"].get_number() > 0);
    }
}

TEST_CASE("batch.run: rig.qa gate -> rig.weight_edit only when the QA passes", "[ai_bridge][rig][batch]") {
    Project p;
    write_broken(p.scene / "chars" / "broken.glb", {1});
    const auto dag = [](const char* src, const char* out) {
        return std::string(R"({"steps":[
          {"id":"qa","tool":"rig.qa","params":{"source_path":")") + src + R"(","output_mode":"gate"}},
          {"id":"copy","tool":"rig.weight_edit","only_if_pass":"qa","params":{"source_path":")" + src +
               R"(","ops":[{"op":"smooth","vertices":[0],"passes":1}],"out_path":")" + out + R"(","overwrite":true}}]})";
    };
    auto good = p.ok("batch.run", dag("chars/walker.gltf", "chars/walker_copy.glb"));
    CHECK(good["passed"].get_boolean());
    CHECK(fs::exists(p.scene / "chars" / "walker_copy.glb"));
    auto bad = p.ok("batch.run", dag("chars/broken.glb", "chars/broken_copy.glb"));
    CHECK_FALSE(bad["passed"].get_boolean());
    CHECK(bad["steps"].get_array()[1]["status"].get_string() == "skipped");
    CHECK_FALSE(fs::exists(p.scene / "chars" / "broken_copy.glb"));
    auto idx = p.ok("tools.domain", R"({"domain":"rig"})");
    CHECK(idx["tools"].get_array().size() >= 3u);
}

TEST_CASE("rig.auto: static humanoid -> skinned glTF that walks and passes rig.qa", "[ai_bridge][rig][autorig]") {
    Project p;
    fs::copy_file(fs::path(YR_SAMPLES_DIR) / "rig" / "humanoid_a.glb", p.scene / "chars" / "humanoid_a.glb");
    const std::string before = file_bytes(p.scene / "chars" / "humanoid_a.glb");
    auto r = p.ok("rig.auto", R"({"source_path":"chars/humanoid_a.glb","out_path":"chars/humanoid_a_rig.glb","clip_source":"chars/walker.gltf"})");
    CHECK(r["ok"].get_boolean());
    CHECK(r["joints"].get_array().size() == 19u);
    CHECK(r["joints"].get_array()[0]["role"].get_string() == "pelvis");
    CHECK(r["bind_method"].get_string() == "geodesic");
    CHECK(r["clips"].get_number() == 1);
    CHECK(r["qa"]["passed"].get_boolean());
    CHECK(file_bytes(p.scene / "chars" / "humanoid_a.glb") == before);
    // The written rig loads as a skinned glTF and passes the rig.qa gate from disk.
    auto rig = yr::animation::load_gltf_rig((p.scene / "chars" / "humanoid_a_rig.glb").string());
    REQUIRE(rig.has_value());
    CHECK(rig->skin.joints.size() == 19u);
    CHECK(rig->clips.size() == 1u);
    CHECK(p.ok("rig.qa", R"({"source_path":"chars/humanoid_a_rig.glb","output_mode":"gate"})")["passed"].get_boolean());
    // Landmarks are applied; bad requests are errors and the source is never the target.
    auto lm = p.ok("rig.auto", R"({"source_path":"chars/humanoid_a.glb","out_path":"chars/lm.glb","qa":false,"landmarks":[{"role":"head","position":[0,1.46,0]}]})");
    CHECK(lm["landmarks_applied"].get_array().size() == 1u);
    CHECK_FALSE(lm.contains("qa"));
    CHECK_FALSE(p.call("rig.auto", R"({"source_path":"chars/humanoid_a.glb","out_path":"chars/humanoid_a.glb","overwrite":true})").has_value());
    CHECK_FALSE(p.call("rig.auto", R"({"source_path":"chars/humanoid_a.glb","out_path":"chars/lm.glb"})").has_value());
    CHECK_FALSE(p.call("rig.auto", R"({"source_path":"chars/humanoid_a.glb","out_path":"chars/x.glb","voxel_resolution":4096})").has_value());
    CHECK_FALSE(p.call("rig.auto", R"({"source_path":"chars/humanoid_a.glb","out_path":"chars/x.glb","bind_method":"heat"})").has_value());
    CHECK_FALSE(p.call("rig.auto", R"({"source_path":"chars/humanoid_a.glb","out_path":"chars/x.glb","landmarks":[{"role":"tail","position":[0,0,0]}]})").has_value());
    CHECK_FALSE(p.call("rig.auto", R"({"source_path":"../../../outside.glb","out_path":"chars/x.glb"})").has_value());
    CHECK(file_bytes(p.scene / "chars" / "humanoid_a.glb") == before);
}
