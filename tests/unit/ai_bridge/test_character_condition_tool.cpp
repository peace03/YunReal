// Item 208: character.condition MCP tool (D1-a conditioner behind MCP). A synthetic self-generated
// T-pose humanoid source is conditioned into a character (glb + character.json + report), the
// license gate / bad options / escaping paths are rejected and the source stays unchanged.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/animation/character_conditioner.hpp"

#include <glaze/glaze.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

namespace fs = std::filesystem;
using yr::f32;
using yr::i32;
using yr::u32;
using yr::usize;

/// T-pose humanoid with the MPFB game_engine joint names, one 6-sided tube per bone (no third-party input).
yr::animation::CharacterSource tube_humanoid(const std::string& spdx) {
    yr::animation::CharacterSource s{.name = "tubes",
                                     .license = {.spdx = spdx, .author = "YunReal item 208 test",
                                                 .basis = "procedural tubes per bone in this test"}};
    const auto add = [&](const char* name, i32 parent, std::array<f32, 3> head, std::array<f32, 3> tail) {
        s.joints.push_back({.name = name, .parent = parent, .head = head, .tail = tail});
        return static_cast<i32>(s.joints.size() - 1);
    };
    const i32 root = add("Root", -1, {0, 0, 0}, {0, 0.1f, 0});
    const i32 pelvis = add("pelvis", root, {0, 0.95f, 0}, {0, 1.05f, 0});
    const i32 s1 = add("spine_01", pelvis, {0, 1.05f, 0}, {0, 1.2f, 0});
    const i32 s2 = add("spine_02", s1, {0, 1.2f, 0}, {0, 1.35f, 0});
    const i32 s3 = add("spine_03", s2, {0, 1.35f, 0}, {0, 1.5f, 0});
    const i32 neck = add("neck_01", s3, {0, 1.5f, 0}, {0, 1.6f, 0});
    add("head", neck, {0, 1.6f, 0}, {0, 1.8f, 0});
    for (int side = 0; side < 2; ++side) {
        const f32 sx = side == 0 ? 1.0f : -1.0f;
        const std::string x = side == 0 ? "_l" : "_r";
        const i32 cl = add(("clavicle" + x).c_str(), s3, {0.05f * sx, 1.45f, 0}, {0.18f * sx, 1.45f, 0});
        const i32 up = add(("upperarm" + x).c_str(), cl, {0.18f * sx, 1.45f, 0}, {0.46f * sx, 1.45f, 0});
        const i32 lo = add(("lowerarm" + x).c_str(), up, {0.46f * sx, 1.45f, 0}, {0.72f * sx, 1.45f, 0});
        add(("hand" + x).c_str(), lo, {0.72f * sx, 1.45f, 0}, {0.82f * sx, 1.45f, 0});
        const i32 th = add(("thigh" + x).c_str(), pelvis, {0.1f * sx, 0.95f, 0}, {0.1f * sx, 0.52f, 0});
        const i32 ca = add(("calf" + x).c_str(), th, {0.1f * sx, 0.52f, 0}, {0.1f * sx, 0.09f, 0});
        const i32 fo = add(("foot" + x).c_str(), ca, {0.1f * sx, 0.09f, 0}, {0.1f * sx, 0.03f, 0.12f});
        add(("ball" + x).c_str(), fo, {0.1f * sx, 0.03f, 0.12f}, {0.1f * sx, 0.03f, 0.2f});
    }
    for (usize j = 1; j < s.joints.size(); ++j) {
        const auto& a = s.joints[j].head;
        const auto& b = s.joints[j].tail;
        const f32 d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
        // Perpendicular axes: bones run along x, y or z only.
        const bool along_y = std::abs(d[1]) > std::abs(d[0]) && std::abs(d[1]) > std::abs(d[2]);
        const f32 r = j <= 6 ? 0.1f : 0.04f;
        const u32 base = static_cast<u32>(s.positions.size());
        for (int k = 0; k <= 6; ++k) {
            const f32 u = static_cast<f32>(k) / 6.0f;
            for (int m = 0; m < 6; ++m) {
                const f32 ang = static_cast<f32>(m) / 6.0f * 6.2831853f;
                const f32 c = std::cos(ang) * r, sn = std::sin(ang) * r;
                std::array<f32, 3> p{a[0] + d[0] * u, a[1] + d[1] * u, a[2] + d[2] * u};
                if (along_y) {
                    p[0] += c;
                    p[2] += sn;
                } else {
                    p[1] += c;
                    p[2] += sn;
                }
                s.positions.push_back(p);
                s.influences.push_back({{static_cast<f32>(j), 1.0f}});
            }
        }
        for (u32 k = 0; k < 6; ++k) {
            for (u32 m = 0; m < 6; ++m) {
                const u32 i0 = base + k * 6 + m, i1 = base + k * 6 + (m + 1) % 6;
                s.triangles.push_back({i0, i0 + 6, i1});
                s.triangles.push_back({i1, i0 + 6, i1 + 6});
            }
        }
    }
    return s;
}

std::string bytes_of(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

struct Project {
    fs::path base, root, scene;
    yr::ecs::World world;
    std::unique_ptr<yr::ai_bridge::IMcpToolRegistry> registry = yr::ai_bridge::create_mcp_registry();

    Project() {
        base = fs::temp_directory_path() /
               ("yr_char_cond_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        root = base / "project";
        scene = root / "scenes";
        fs::create_directories(scene / "chars");
        yr::ai_bridge::McpEngineHooks hooks;
        hooks.active_scene_dir = [this] { return scene; };
        hooks.writable_roots = {root};
        yr::ai_bridge::register_default_tools(*registry, world, std::move(hooks));
    }
    ~Project() {
        std::error_code ec;
        fs::remove_all(base, ec);
    }
    void write_source(const char* name, const std::string& spdx) {
        std::string json;
        REQUIRE_FALSE(glz::write_json(tube_humanoid(spdx), json));
        std::ofstream(scene / "chars" / name, std::ios::binary) << json;
    }
    yr::Result<std::string> call(const std::string& args) { return registry->invoke("character.condition", args); }
};

} // namespace

TEST_CASE("character.condition: source -> conditioned character files, bad input rejected", "[ai_bridge][character][208]") {
    Project p;
    p.write_source("tubes.source.json", "self-generated");
    const std::string before = bytes_of(p.scene / "chars" / "tubes.source.json");
    auto r = p.call(R"({"source_path":"chars/tubes.source.json","output_dir":"chars/out","name":"tubes_char","clips":true})");
    if (!r) FAIL(r.error().message << ": " << r.error().detail);
    glz::generic doc{};
    REQUIRE_FALSE(glz::read_json(doc, *r));
    CHECK(doc["name"].get_string() == "tubes_char");
    CHECK(doc["license"].get_string() == "self-generated");
    CHECK(std::abs(doc["height_m"].get_number() - 1.78) < 0.02);
    CHECK(doc["twist_joints"].get_number() > 0);
    CHECK_FALSE(doc["clips"].get_array().empty());
    CHECK(fs::exists(p.scene / "chars" / "out" / "tubes_char.glb"));
    CHECK(fs::exists(p.scene / "chars" / "out" / "tubes_char.character.json"));
    CHECK(bytes_of(p.scene / "chars" / "tubes.source.json") == before);

    // Phase J-2: clips of another character in the project, retargeted by the same call.
    r = p.call(R"({"source_path":"chars/tubes.source.json","output_dir":"chars/out","name":"tubes_rt","qa":false,"retarget":[{"source_path":"chars/out/tubes_char.glb","clips":["walk"]}]})");
    if (!r) FAIL(r.error().message << ": " << r.error().detail);
    CHECK(r->find("rt_walk") != std::string::npos);
    CHECK_FALSE(p.call(R"({"source_path":"chars/tubes.source.json","output_dir":"chars/out","retarget":[{"source_path":"../../../outside.glb"}]})"));

    // License gate, option ranges, escaping paths, non-JSON source, missing output_dir.
    p.write_source("bad.source.json", "CC-BY-NC-4.0");
    CHECK_FALSE(p.call(R"({"source_path":"chars/bad.source.json","output_dir":"chars/out"})"));
    CHECK_FALSE(p.call(R"({"source_path":"chars/tubes.source.json","output_dir":"chars/out","max_influences":0})"));
    CHECK_FALSE(p.call(R"({"source_path":"chars/tubes.source.json","output_dir":"chars/out","target_height_m":-1})"));
    CHECK_FALSE(p.call(R"({"source_path":"chars/tubes.source.json","output_dir":"chars/out","base_color":[1,1,1,2]})"));
    CHECK_FALSE(p.call(R"({"source_path":"chars/tubes.source.json","output_dir":"chars/out","name":"../x"})"));
    CHECK_FALSE(p.call(R"({"source_path":"../../../outside.source.json","output_dir":"chars/out"})"));
    CHECK_FALSE(p.call(R"({"source_path":"chars/tubes.source.json","output_dir":"../../../outside"})"));
    CHECK_FALSE(p.call(R"({"source_path":"chars/tubes.glb","output_dir":"chars/out"})"));
    CHECK_FALSE(p.call(R"({"source_path":"chars/tubes.source.json"})"));
}
