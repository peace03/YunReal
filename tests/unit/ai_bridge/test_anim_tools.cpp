// P2 anim.* MCP tools: glTF clip import, clip edits, motion QA (full / gate, patches re-checked)
// and a batch.run DAG over them. Sample: samples/anim/walker.gltf.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"

#include <glaze/glaze.hpp>

#include <chrono>
#include <filesystem>
#include <string>

namespace {

namespace fs = std::filesystem;

struct Project {
    fs::path base, root, scene;
    yr::ecs::World world;
    std::unique_ptr<yr::ai_bridge::IMcpToolRegistry> registry = yr::ai_bridge::create_mcp_registry();

    Project() {
        base = fs::temp_directory_path() /
               ("yr_anim_mcp_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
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

/// A 30 degree knee pop over two frames (0.8 s) in the left swing phase.
constexpr const char* kPopOp =
    R"({"op":"rotate_delta","joint":"shin_l","t0":0.8,"t1":0.83333,"axis":[1,0,0],"angle_deg":30,"blend":"step"})";
/// Root drifts 12 cm forward during the left single support: the planted left foot slides.
constexpr const char* kSlideOp =
    R"({"op":"translate_delta","joint":"pelvis","t0":0.15,"t1":0.45,"offset":[0,0,0.12],"blend":"ramp_hold"})";

} // namespace

TEST_CASE("anim.import writes one .yrclip.json per glTF animation", "[ai_bridge][anim][p2]") {
    Project p;
    auto doc = p.ok("anim.import", R"({"source_path":"chars/walker.gltf","dest_dir":"anims"})");
    CHECK(doc["joint_count"].get_number() == 19);
    CHECK(doc["mesh_vertex_count"].get_number() == 1891);
    REQUIRE(doc["clips"].get_array().size() == 2u);
    CHECK(doc["clips"].get_array()[0]["path"].get_string() == "anims/walker.walk.yrclip.json");
    CHECK(fs::exists(p.scene / "anims" / "walker.idle.yrclip.json"));
    // No silent replacement; a single clip on request; paths stay confined.
    CHECK_FALSE(p.call("anim.import", R"({"source_path":"chars/walker.gltf","dest_dir":"anims"})").has_value());
    CHECK(p.ok("anim.import", R"({"source_path":"chars/walker.gltf","clip":"idle","dest_dir":"anims","overwrite":true})")["clips"].get_array().size() == 1u);
    CHECK_FALSE(p.call("anim.import", R"({"source_path":"../../../outside.gltf"})").has_value());
    CHECK_FALSE(p.call("anim.import", R"({"source_path":"chars/walker.png"})").has_value());
}

TEST_CASE("anim.qa: clean walk passes, injected defects fail and the gate patches fix them", "[ai_bridge][anim][p2]") {
    Project p;
    (void)p.ok("anim.import", R"({"source_path":"chars/walker.gltf","dest_dir":"anims"})");
    auto clean = p.ok("anim.qa", R"({"clip_path":"anims/walker.walk.yrclip.json"})");
    CHECK(clean["passed"].get_boolean());
    CHECK(clean["frame_count"].get_number() == 61);
    CHECK(clean["feet"].get_array().size() == 2u);
    const auto clean_gate = p.call("anim.qa", R"({"source_path":"chars/walker.gltf","clip":"walk","output_mode":"gate"})");
    REQUIRE(clean_gate.has_value());
    CHECK(clean_gate->size() < 150u);

    for (const char* defect : {kPopOp, kSlideOp}) {
        INFO("defect " << defect);
        // anim.edit writes the defective clip; anim.qa gates it.
        auto edit = p.ok("anim.edit", std::string(R"({"clip_path":"anims/walker.walk.yrclip.json","ops":[)") + defect +
                                          R"(],"out_path":"anims/bad.yrclip.json","overwrite":true})");
        CHECK(edit["ops_applied"].get_number() == 1);
        CHECK(edit["keys_after"].get_number() >= edit["keys_before"].get_number());
        const std::string request = R"({"clip_path":"anims/bad.yrclip.json","edits":[],"output_mode":"gate"})";
        auto gated = p.call("anim.qa", request);
        REQUIRE(gated.has_value());
        CHECK(gated->size() <= 1800u);
        glz::generic gate{};
        REQUIRE_FALSE(glz::read_json(gate, *gated));
        CHECK_FALSE(gate["passed"].get_boolean());
        const std::string expected = defect == kPopOp ? "popping" : "foot_slide";
        CHECK(gate["failures"].get_array()[0]["code"].get_string() == expected);
        auto& patches = gate["suggested_patches"].get_array();
        REQUIRE_FALSE(patches.empty());
        // RFC 6902: append each patch value to the request's /edits, then re-run.
        std::string edits;
        for (auto& op : patches) {
            CHECK(op["op"].get_string() == "add");
            CHECK(op["path"].get_string() == "/edits/-");
            edits += (edits.empty() ? "" : ",") + to_text(op["value"]);
        }
        auto again = p.ok("anim.qa", R"({"clip_path":"anims/bad.yrclip.json","output_mode":"gate","edits":[)" + edits + "]}");
        INFO("gate " << *gated << "\nre-check " << to_text(again));
        CHECK(again["passed"].get_boolean());
        // The same op objects are anim.edit ops: write the fixed clip and check it from disk.
        (void)p.ok("anim.edit", R"({"clip_path":"anims/bad.yrclip.json","ops":[)" + edits +
                                    R"(],"out_path":"anims/fixed.yrclip.json","overwrite":true})");
        CHECK(p.ok("anim.qa", R"({"clip_path":"anims/fixed.yrclip.json"})")["passed"].get_boolean());
    }
}

TEST_CASE("anim.qa gate stays under 1800 B with many defects; impacts exempt", "[ai_bridge][anim][p2]") {
    Project p;
    std::string ops;
    const char* joints[] = {"shin_l", "thigh_r", "spine", "head", "forearm_r", "upperarm_l", "hand_l", "neck"};
    int frame = 3;
    for (const char* j : joints) {
        for (int k = 0; k < 2; ++k, frame += 3) {
            ops += (ops.empty() ? "" : ",") + std::string(R"({"op":"rotate_delta","joint":")") + j + R"(","t0":)" +
                   std::to_string(frame / 30.0) + R"(,"t1":)" + std::to_string((frame + 1) / 30.0) +
                   R"(,"axis":[1,0,0],"angle_deg":40,"blend":"step"})";
        }
    }
    auto gated = p.call("anim.qa", R"({"source_path":"chars/walker.gltf","clip":"walk","output_mode":"gate","max_issues":50,"edits":[)" + ops + "]}");
    REQUIRE(gated.has_value());
    CHECK(gated->size() <= 1800u);
    glz::generic gate{};
    REQUIRE_FALSE(glz::read_json(gate, *gated));
    CHECK_FALSE(gate["passed"].get_boolean());
    CHECK(gate["omitted_count"].get_number() > 0);

    auto exempt = p.ok("anim.qa", std::string(R"({"source_path":"chars/walker.gltf","clip":"walk","edits":[)") + kPopOp +
                                      R"(],"options":{"impacts":[{"time_sec":0.82,"radius_sec":0.1,"label":"kick"}]}})");
    CHECK(exempt["passed"].get_boolean());
    CHECK(exempt["exempt_count"].get_number() >= 1);
    // Bad edits and options are errors, not QA failures.
    CHECK_FALSE(p.call("anim.qa", R"({"source_path":"chars/walker.gltf","edits":[{"op":"warp","t0":0,"t1":1}]})").has_value());
    CHECK_FALSE(p.call("anim.qa", R"({"source_path":"chars/walker.gltf","options":{"jerk_limit":-1}})").has_value());
    CHECK_FALSE(p.call("anim.qa", R"({"source_path":"chars/walker.gltf","clip_path":"x.yrclip.json"})").has_value());
    CHECK_FALSE(p.call("anim.edit", R"({"source_path":"chars/walker.gltf","ops":[],"out_path":"a.yrclip.json"})").has_value());
    // Size limits hold on the MCP paths too: a retime chain past 600 s fails in anim.edit and in
    // anim.qa's in-memory edits, and too many impacts are an options error.
    const std::string stretch = R"([{"op":"retime","t0":0,"t1":2,"speed":0.05},{"op":"retime","t0":0,"t1":40,"speed":0.05}])";
    CHECK_FALSE(p.call("anim.edit", R"({"source_path":"chars/walker.gltf","ops":)" + stretch +
                                        R"(,"out_path":"anims/long.yrclip.json"})").has_value());
    CHECK_FALSE(p.call("anim.qa", R"({"source_path":"chars/walker.gltf","edits":)" + stretch + "}").has_value());
    std::string impacts;
    for (int i = 0; i < 257; ++i) impacts += (i ? "," : "") + std::string(R"({"time_sec":0.5})");
    CHECK_FALSE(p.call("anim.qa", R"({"source_path":"chars/walker.gltf","options":{"impacts":[)" + impacts + "]}}").has_value());
}

TEST_CASE("batch.run: anim.import -> anim.qa gate -> anim.edit only when the QA passes", "[ai_bridge][anim][batch][p2]") {
    Project p;
    const auto dag = [](const std::string& edits, const char* out) {
        return std::string(R"({"steps":[
          {"id":"imp","tool":"anim.import","params":{"source_path":"chars/walker.gltf","clip":"walk","dest_dir":"anims","overwrite":true}},
          {"id":"qa","tool":"anim.qa","params":{"clip_path":"@imp.clips.0.path","output_mode":"gate","edits":[)") + edits + R"(]}},
          {"id":"slow","tool":"anim.edit","only_if_pass":"qa","params":{"clip_path":"@imp.clips.0.path","ops":[{"op":"retime","t0":0,"t1":2,"speed":0.8}],"out_path":")" + out + R"(","overwrite":true}}]})";
    };
    auto good = p.ok("batch.run", dag("", "anims/walk_slow.yrclip.json"));
    CHECK(good["passed"].get_boolean());
    CHECK(good["ok_count"].get_number() == 3);
    CHECK(fs::exists(p.scene / "anims" / "walk_slow.yrclip.json"));
    CHECK(good["steps"].get_array()[2]["output"]["duration_after"].get_number() > 2.49);

    auto bad = p.ok("batch.run", dag(kSlideOp, "anims/walk_bad_slow.yrclip.json"));
    CHECK_FALSE(bad["passed"].get_boolean());
    const auto& steps = bad["steps"].get_array();
    CHECK(steps[1]["status"].get_string() == "ok");
    CHECK_FALSE(steps[1]["passed"].get_boolean());
    CHECK(steps[2]["status"].get_string() == "skipped");
    CHECK_FALSE(fs::exists(p.scene / "anims" / "walk_bad_slow.yrclip.json"));

    auto idx = p.ok("tools.domain", R"({"domain":"anim"})");
    CHECK(idx["tools"].get_array().size() == 3u);
}
