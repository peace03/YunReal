// Humanoid auto rigging on the T / A pose sample meshes, measured against the hand placed
// reference skeletons (docs/experiments/exp_ff_rig/REPORT.md section 4).

#include "rig_samples.hpp"

#include "yunreal/animation/auto_rig.hpp"
#include "yunreal/animation/gltf_rig.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <sstream>
#include <string>

using namespace yr;
using namespace yr::animation;

namespace {

struct JointError {
    f32 mean = 0.0f;
    f32 max = 0.0f;
    std::string worst;
    std::string table;
};

JointError joint_error(const AutoRigResult& rig, const test::RigReference& ref) {
    JointError e;
    std::ostringstream os;
    for (usize i = 0; i < kHumanoidRoles.size(); ++i) {
        const std::string role(kHumanoidRoles[i]);
        const Vec3 want = test::to_vec3(ref.joints.at(role));
        const Vec3 got = rig.positions[i];
        const f32 d = glm::length(got - want) / ref.height;
        e.mean += d;
        if (d > e.max) {
            e.max = d;
            e.worst = role;
        }
        os << role << " (" << got.x << ", " << got.y << ", " << got.z << ") err " << d * 100.0f << "%\n";
    }
    e.mean /= static_cast<f32>(kHumanoidRoles.size());
    e.table = os.str();
    return e;
}

} // namespace

TEST_CASE("Auto rig: humanoid skeleton from T and A pose meshes matches the reference", "[rig][autorig]") {
    const std::string name = GENERATE(std::string("humanoid_t"), std::string("humanoid_a"));
    auto ref = test::load_rig_reference(name);
    REQUIRE(ref.has_value());
    auto mesh = load_gltf_static_mesh(test::rig_sample_path(name, ".glb"));
    REQUIRE(mesh.has_value());
    REQUIRE(mesh->positions.size() == ref->vertex_parts.size());

    auto rig = auto_rig_humanoid(mesh->positions, mesh->indices);
    if (!rig) FAIL(name << ": " << describe(rig.error()));
    REQUIRE(rig->joints.size() == 19u);
    for (usize i = 0; i < rig->joints.size(); ++i) {
        CHECK(rig->joints[i].name == kHumanoidRoles[i]);
        CHECK(rig->joints[i].parent == kHumanoidParents[i]);
    }
    const JointError e = joint_error(*rig, *ref);
    INFO(name << "\n" << e.table);
    WARN(name << ": joint error mean " << e.mean * 100.0f << "% max " << e.max * 100.0f << "% (" << e.worst
              << ") of height, symmetry " << rig->symmetry_score << ", voxel " << rig->voxel_size << " m, solid "
              << rig->solid_voxels);
    CHECK(rig->forward[2] > 0.99f);
    CHECK(rig->lateral[0] > 0.99f);
    CHECK(e.mean <= 0.025f);
    CHECK(e.max <= 0.05f);
}

TEST_CASE("Auto rig: landmarks override joints and the derived joints follow", "[rig][autorig]") {
    auto mesh = load_gltf_static_mesh(test::rig_sample_path("humanoid_t", ".glb"));
    REQUIRE(mesh.has_value());
    AutoRigOptions opt;
    opt.landmarks.push_back({"upperarm_l", {0.22f, 1.45f, -0.01f}});
    opt.landmarks.push_back({"head", {0.0f, 1.60f, 0.0f}});
    auto rig = auto_rig_humanoid(mesh->positions, mesh->indices, opt);
    REQUIRE(rig.has_value());
    const auto at = [&](std::string_view role) { return rig->positions[static_cast<usize>(find_joint(rig->joints, role))]; };
    CHECK(glm::length(at("upperarm_l") - Vec3(0.22f, 1.45f, -0.01f)) < 1e-6f);
    CHECK(glm::length(at("upperarm_r") - Vec3(-0.22f, 1.45f, -0.01f)) < 0.01f); // mirrored onto the right
    CHECK(glm::length(at("head") - Vec3(0.0f, 1.60f, 0.0f)) < 1e-6f);
    CHECK(rig->landmarks_applied.size() == 2u);
    // The elbow is re-placed from the new shoulder: still on the arm, further out than without it.
    auto plain = auto_rig_humanoid(mesh->positions, mesh->indices);
    REQUIRE(plain.has_value());
    CHECK(at("forearm_l").x > plain->positions[14].x);

    AutoRigOptions bad;
    bad.landmarks.push_back({"tail", {0.0f, 0.0f, 0.0f}});
    CHECK_FALSE(auto_rig_humanoid(mesh->positions, mesh->indices, bad).has_value());
    bad.landmarks = {{"head", {0.0f, std::nanf(""), 0.0f}}};
    CHECK_FALSE(auto_rig_humanoid(mesh->positions, mesh->indices, bad).has_value());
}

TEST_CASE("Auto rig: input limits are checked before allocation", "[rig][autorig]") {
    const std::vector<Vec3> tri{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    const std::vector<u32> idx{0, 1, 2};
    CHECK_FALSE(auto_rig_humanoid(tri, idx, {.voxel_resolution = 16}).has_value());
    CHECK_FALSE(auto_rig_humanoid(tri, idx, {.voxel_resolution = 1024}).has_value());
    CHECK_FALSE(auto_rig_humanoid(tri, std::vector<u32>{0, 1, 5}).has_value());
    CHECK_FALSE(auto_rig_humanoid(tri, std::vector<u32>{0, 1}).has_value());
    const std::vector<Vec3> nan{{0, 0, 0}, {std::nanf(""), 0, 0}, {0, 1, 0}};
    CHECK_FALSE(auto_rig_humanoid(nan, idx).has_value());
    // A single triangle has no humanoid interior.
    CHECK_FALSE(auto_rig_humanoid(tri, idx).has_value());
}
