// Rig QA (extreme-pose stress test) and skin weight edits on the P2 walker rig: the clean rig
// passes, each of eight injected defects (bleed, spike, twist spread) is detected with the right
// kind and joint, and the suggested weight edits make the re-check pass.

#include "rig_defects.hpp"

#include "yunreal/animation/gltf_rig.hpp"
#include "yunreal/animation/gltf_rig_export.hpp"
#include "yunreal/animation/rig_qa.hpp"
#include "yunreal/animation/skin_weight_edit.hpp"
#include "test_temp.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <string>

using namespace yr;
using namespace yr::animation;

namespace {

GltfRig walker() {
    auto rig = load_gltf_rig(std::string(YR_SAMPLES_DIR) + "/anim/walker.gltf");
    REQUIRE(rig.has_value());
    REQUIRE(rig->meshes.size() == 1u);
    return std::move(*rig);
}

bool has_issue(const RigQaReport& r, const std::string& kind, const std::string& joint) {
    return std::ranges::any_of(r.issues, [&](const RigQaIssue& i) { return i.kind == kind && i.joint == joint; });
}

} // namespace

TEST_CASE("Rig QA: clean walker rig passes with no false positives", "[animation][rig][rig_qa]") {
    const GltfRig rig = walker();
    auto r = analyze_rig(rig.skin.joints, rig.skin.inverse_bind_matrices, rig.meshes[0]);
    REQUIRE(r.has_value());
    INFO("twist loss " << r->max_twist_volume_loss << " drag " << r->max_drag_m << " spike " << r->max_spike);
    for (const auto& i : r->issues) UNSCOPED_INFO(i.kind << " " << i.joint << " " << i.pose << " " << i.value << " v" << i.vertex);
    CHECK(r->passed);
    CHECK(r->issues.empty());
    CHECK(r->suggested_edits.empty());
    CHECK(r->stressed_joints == 18u); // every joint but the root
    CHECK(r->poses == 18u * 9u);      // 8 bends + 1 twist
    CHECK(r->max_twist_volume_loss < RigQaOptions{}.twist_volume_loss_limit);
    WARN("walker rig QA: max twist loss " << r->max_twist_volume_loss << ", max foreign drag " << r->max_drag_m
                                          << " m, max spike " << r->max_spike);
}

TEST_CASE("Rig QA: every injected defect is detected and its patch passes the re-check", "[animation][rig][rig_qa]") {
    const GltfRig rig = walker();
    const auto& joints = rig.skin.joints;
    const auto& ibm = rig.skin.inverse_bind_matrices;
    usize detected = 0, fixed = 0;
    const auto defects = rig_defects::all_defects();
    for (const auto& d : defects) {
        SkinnedMeshData broken = rig.meshes[0];
        const usize changed = d.inject(broken, joints, ibm);
        INFO(d.name << ": " << changed << " vertices changed");
        REQUIRE(changed > 0u);
        auto r = analyze_rig(joints, ibm, broken);
        REQUIRE(r.has_value());
        for (const auto& i : r->issues) UNSCOPED_INFO(i.kind << " " << i.joint << " " << i.pose << " " << i.value << " v" << i.vertex);
        CHECK_FALSE(r->passed);
        const bool hit = has_issue(*r, d.kind, d.joint);
        for (const auto& i : r->issues) {
            if (i.kind == d.kind && i.joint == d.joint) WARN(d.name << ": " << i.kind << " " << i.joint << " " << i.pose << " value " << i.value << " limit " << i.limit);
        }
        CHECK(hit);
        detected += hit ? 1u : 0u;
        REQUIRE_FALSE(r->suggested_edits.empty());
        auto patched = apply_skin_weight_edits(joints, ibm, broken, r->suggested_edits);
        REQUIRE(patched.has_value());
        auto again = analyze_rig(joints, ibm, *patched);
        REQUIRE(again.has_value());
        for (const auto& i : again->issues) UNSCOPED_INFO(d.name << " after patch: " << i.kind << " " << i.joint << " " << i.pose << " " << i.value << " v" << i.vertex << " other " << i.other_bone);
        CHECK(again->passed);
        fixed += again->passed ? 1u : 0u;
    }
    WARN("rig QA on walker: detected " << detected << "/" << defects.size() << ", patched and re-checked " << fixed << "/"
                                       << defects.size());
}

TEST_CASE("Rig QA: reported drag equals the LBS displacement of the stress palette", "[animation][rig][rig_qa]") {
    const GltfRig rig = walker();
    const auto& joints = rig.skin.joints;
    const auto& ibm = rig.skin.inverse_bind_matrices;
    SkinnedMeshData broken = rig.meshes[0];
    REQUIRE(rig_defects::all_defects()[0].inject(broken, joints, ibm) > 0u);
    auto r = analyze_rig(joints, ibm, broken);
    REQUIRE(r.has_value());
    const auto it = std::ranges::find_if(r->issues, [](const RigQaIssue& i) { return i.kind == "limb_drag"; });
    REQUIRE(it != r->issues.end());
    auto palette = rig_stress_palette(joints, ibm, broken, it->joint, it->pose);
    REQUIRE(palette.has_value());
    std::vector<Vec3> posed;
    REQUIRE(skin_vertices_lbs(*palette, broken, posed).has_value());
    const f32 moved = glm::length(posed[it->vertex] - broken.positions[it->vertex]);
    CHECK(std::abs(moved - static_cast<f32>(it->value)) < 1e-5f);
    // The root and unknown names are refused.
    CHECK_FALSE(rig_stress_palette(joints, ibm, broken, "nope", "twist+90").has_value());
    CHECK_FALSE(rig_stress_palette(joints, ibm, broken, "shin_l", "spin+90").has_value());
}

TEST_CASE("Weight edits: smooth, isolate and falloff keep four normalized influences", "[animation][rig][weight_edit]") {
    const GltfRig rig = walker();
    const auto& joints = rig.skin.joints;
    const auto& ibm = rig.skin.inverse_bind_matrices;
    SkinnedMeshData m = rig.meshes[0];
    const u32 v = rig_defects::nearest_vertex(m, joints, "forearm_l", Vec3(0.18f, 1.0f, 0.0f));
    const SkinnedMeshData clean = m;
    rig_defects::spike(m, joints, v, "head");
    auto fixed = apply_skin_weight_edits(joints, ibm, m, std::vector<SkinWeightEditOp>{{.op = "smooth", .vertices = {v}, .passes = 1}});
    REQUIRE(fixed.has_value());
    CHECK(rig_defects::dominant(*fixed, v) == static_cast<u32>(find_joint(joints, "forearm_l")));
    for (const auto& w : fixed->weights) CHECK(std::abs(w.x + w.y + w.z + w.w - 1.0f) < 1e-5f);
    // Region form.
    auto region = apply_skin_weight_edits(
        joints, ibm, m,
        std::vector<SkinWeightEditOp>{{.op = "smooth", .center = std::array<f32, 3>{m.positions[v].x, m.positions[v].y, m.positions[v].z},
                                       .radius = 1e-4f, .passes = 2}});
    REQUIRE(region.has_value());
    CHECK(rig_defects::dominant(*region, v) == static_cast<u32>(find_joint(joints, "forearm_l")));
    // Falloff with a tiny width makes the blend (almost) a step at the joint.
    auto step = apply_skin_weight_edits(joints, ibm, clean, std::vector<SkinWeightEditOp>{{.op = "falloff", .bone = "shin_l", .width = 1e-3f}});
    REQUIRE(step.has_value());
    const auto knee_blend = [&](const SkinnedMeshData& mesh) {
        const u32 shin = static_cast<u32>(find_joint(joints, "shin_l"));
        const u32 thigh = static_cast<u32>(find_joint(joints, "thigh_l"));
        usize count = 0;
        for (usize i = 0; i < mesh.positions.size(); ++i) {
            f32 ws = 0.0f, wt = 0.0f;
            for (int k = 0; k < 4; ++k) {
                if (mesh.joints[i][static_cast<usize>(k)] == shin) ws += mesh.weights[i][k];
                if (mesh.joints[i][static_cast<usize>(k)] == thigh) wt += mesh.weights[i][k];
            }
            count += ws > 0.01f && wt > 0.01f ? 1u : 0u;
        }
        return count;
    };
    INFO("knee blend vertices before " << knee_blend(clean) << ", after " << knee_blend(*step));
    CHECK(knee_blend(clean) >= 40u);
    CHECK(knee_blend(*step) <= 22u); // only the rings at the joint (t ~ 0) stay blended

    // Invalid edits are rejected atomically.
    using Ops = std::vector<SkinWeightEditOp>;
    CHECK_FALSE(apply_skin_weight_edits(joints, ibm, m, Ops{{.op = "blur"}}).has_value());
    CHECK_FALSE(apply_skin_weight_edits(joints, ibm, m, Ops{{.op = "isolate", .bone = "pelvis"}}).has_value());
    CHECK_FALSE(apply_skin_weight_edits(joints, ibm, m, Ops{{.op = "isolate", .bone = "nope"}}).has_value());
    CHECK_FALSE(apply_skin_weight_edits(joints, ibm, m, Ops{{.op = "smooth", .vertices = {0xFFFFFFFFu}}}).has_value());
    CHECK_FALSE(apply_skin_weight_edits(joints, ibm, m, Ops{{.op = "smooth", .vertices = {1}, .passes = 17}}).has_value());
    CHECK_FALSE(apply_skin_weight_edits(joints, ibm, m, Ops{{.op = "smooth"}}).has_value());
    CHECK_FALSE(apply_skin_weight_edits(joints, ibm, m,
                                        Ops{{.op = "falloff", .bone = "shin_l", .width = std::numeric_limits<f32>::quiet_NaN()}})
                    .has_value());
    CHECK_FALSE(apply_skin_weight_edits(joints, ibm, m, Ops(65, SkinWeightEditOp{.op = "smooth", .vertices = {1}})).has_value());
}

TEST_CASE("Rig QA input limits and validation", "[animation][rig][rig_qa]") {
    const GltfRig rig = walker();
    const auto& joints = rig.skin.joints;
    const auto& ibm = rig.skin.inverse_bind_matrices;
    const SkinnedMeshData& m = rig.meshes[0];
    CHECK_FALSE(analyze_rig(joints, ibm, m, {.bend_deg = {200.0f}}).has_value());
    CHECK_FALSE(analyze_rig(joints, ibm, m, {.twist_deg = std::numeric_limits<f32>::infinity()}).has_value());
    CHECK_FALSE(analyze_rig(joints, ibm, m, {.joints = {"nope"}}).has_value());
    CHECK_FALSE(analyze_rig(joints, ibm, m, {.drag_limit_ratio = 0.0f}).has_value());
    SkinnedMeshData bad = m;
    bad.weights[3] = Vec4(std::numeric_limits<f32>::quiet_NaN(), 0, 0, 0);
    CHECK_FALSE(analyze_rig(joints, ibm, bad).has_value());
    bad = m;
    bad.joints[3] = {4000, 0, 0, 0};
    CHECK_FALSE(analyze_rig(joints, ibm, bad).has_value());
    bad = m;
    bad.indices.push_back(0);
    CHECK_FALSE(analyze_rig(joints, ibm, bad).has_value());
    // 1025 joints (sizes consistent) are refused before any per-joint work.
    std::vector<JointDesc> many(1025);
    for (usize i = 1; i < many.size(); ++i) many[i].parent = 0;
    CHECK_FALSE(analyze_rig(many, {}, m).has_value());
    // Cycles and bad parents.
    std::vector<JointDesc> cyc = joints;
    cyc[0].parent = 5;
    CHECK_FALSE(analyze_rig(cyc, ibm, m).has_value());
    // Singular inverse bind.
    std::vector<Mat4> sing = ibm;
    sing[2] = Mat4(0.0f);
    CHECK_FALSE(analyze_rig(joints, sing, m).has_value());
    // A subset of joints is honoured; the root is skipped with a note.
    auto sub = analyze_rig(joints, ibm, m, {.joints = {"pelvis", "shin_l"}});
    REQUIRE(sub.has_value());
    CHECK(sub->stressed_joints == 1u);
    CHECK_FALSE(sub->notes.empty());
}

TEST_CASE("glTF rig export round-trips through load_gltf_rig", "[animation][rig][gltf_export]") {
    const GltfRig rig = walker();
    const auto dir = yr::test::unique_temp_path("yr_rig_export_test");
    std::filesystem::create_directories(dir);
    for (const char* ext : {".glb", ".gltf"}) {
        const std::string path = (dir / (std::string("walker_copy") + ext)).string();
        GltfRigExport ex{.name = "walker_copy", .joints = rig.skin.joints, .inverse_bind = rig.skin.inverse_bind_matrices,
                         .mesh = rig.meshes[0], .clips = rig.clips};
        REQUIRE(write_gltf_rig(path, ex).has_value());
        auto back = load_gltf_rig(path);
        REQUIRE(back.has_value());
        REQUIRE(back->skin.joints.size() == rig.skin.joints.size());
        CHECK(back->skin.joints[6].name == rig.skin.joints[6].name);
        CHECK(back->skin.joints[6].parent == rig.skin.joints[6].parent);
        REQUIRE(back->meshes.size() == 1u);
        CHECK(back->meshes[0].positions == rig.meshes[0].positions);
        CHECK(back->meshes[0].indices == rig.meshes[0].indices);
        f32 wd = 0.0f;
        for (usize i = 0; i < rig.meshes[0].weights.size(); ++i) {
            wd = (std::max)(wd, glm::length(back->meshes[0].weights[i] - rig.meshes[0].weights[i]));
            CHECK(back->meshes[0].joints[i] == rig.meshes[0].joints[i]);
        }
        CHECK(wd < 1e-6f);
        CHECK(back->skin.inverse_bind_matrices == rig.skin.inverse_bind_matrices);
        REQUIRE(back->clips.size() == 2u);
        CHECK(back->clips[0].name == "walk");
        CHECK(back->clips[0].tracks[6].rotations.size() == rig.clips[0].tracks[6].rotations.size());
    }
    // Invalid input is refused.
    GltfRigExport bad{.joints = rig.skin.joints, .mesh = rig.meshes[0]};
    bad.mesh.joints[0] = {19, 0, 0, 0};
    CHECK_FALSE(encode_gltf_rig(bad, true).has_value());
    bad = {.joints = rig.skin.joints, .mesh = rig.meshes[0]};
    bad.joints[3].parent = -1; // two roots
    CHECK_FALSE(encode_gltf_rig(bad, true).has_value());
    std::filesystem::remove_all(dir);
}
