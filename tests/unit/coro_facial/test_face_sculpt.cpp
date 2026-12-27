// Phase J-4 face presets: the sample preset reaches its proportions, rigs and vertex ids survive, the ARKit shapes work
// on the sculpted mesh, recipes are checked, and the empty preset moves nothing.

#if defined(YR_F2A_HAS_ANIMATION) && defined(YR_F2A_HAS_RUNTIME)

#include "../anim_vfx/soft_tissue_scenes.hpp"

#include "yunreal/animation/hair_groom.hpp"
#include "yunreal/animation/pose_correctives.hpp"
#include "yunreal/facial/arkit.hpp"
#include "yunreal/facial/blendshapes.hpp"
#include "yunreal/facial/face_sculpt.hpp"

#include <catch2/catch_approx.hpp>

#include <cstring>
#include <fstream>
#include <iterator>

using namespace soft_test;
using namespace yr::facial;

namespace {

std::string sample_text(const std::string& path) {
    std::ifstream in(std::string(YR_SAMPLES_DIR) + "/skyline42/" + path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

struct Source {
    std::vector<f32> head;
    FaceBuildParams params;
};
const Source& source() {
    static const Source s = [] {
        const auto a = android();
        const auto& mesh = a->rig.meshes[0];
        const i32 head = find_joint(a->rig.skin.joints, "head");
        REQUIRE(head >= 0);
        Source out;
        out.head.assign(mesh.positions.size(), 0.0f);
        for (usize v = 0; v < out.head.size(); ++v) {
            for (u32 q = 0; q < 4; ++q) {
                if (mesh.joints[v][q] == static_cast<u32>(head)) out.head[v] += mesh.weights[v][static_cast<glm::length_t>(q)];
            }
        }
        out.params.head_joint = Vec3(glm::inverse(a->rig.skin.inverse_bind_matrices[static_cast<usize>(head)])[3]);
        return out;
    }();
    return s;
}

Result<SculptedFace> sculpt(const FaceSculptRecipe& r) {
    const auto& mesh = android()->rig.meshes[0];
    return sculpt_face(mesh.positions, mesh.normals, mesh.indices, source().head, source().params, r);
}

const SculptedFace& youth() {
    static const SculptedFace f = [] {
        auto r = parse_face_recipe(sample_text("face/ea_youth_natural.face.json"));
        REQUIRE(r.has_value());
        auto s = sculpt(*r);
        REQUIRE(s.has_value());
        return std::move(*s);
    }();
    return f;
}

} // namespace

TEST_CASE("Face preset: recipes are checked", "[facial][j4]") {
    CHECK(parse_face_recipe("{}").has_value());
    CHECK_FALSE(parse_face_recipe(R"({"version": 2})").has_value());
    CHECK_FALSE(parse_face_recipe(R"({"eyes": {"widht_mm": 30}})").has_value());
    CHECK_FALSE(parse_face_recipe(R"({"proportions": {"chin_raise_mm": 99}})").has_value());
}

TEST_CASE("Face preset: an empty preset keeps the mesh", "[facial][j4]") {
    const auto& mesh = android()->rig.meshes[0];
    auto s = sculpt({});
    REQUIRE(s.has_value());
    REQUIRE(s->positions.size() == mesh.positions.size());
    CHECK(s->parents.empty());
    CHECK(s->max_move_m < 1e-6f);
}

TEST_CASE("Face preset: ea_youth_natural reaches its proportions", "[facial][j4]") {
    const SculptedFace& f = youth();
    const FaceMeasures &a = f.before, &b = f.after;
    CHECK(b.eye_gap / b.eye_width == Catch::Approx(1.0f).margin(0.1f)); // eyes one eye width apart
    CHECK(b.eye_width > 1.15f * a.eye_width);
    CHECK(b.lower_third / b.middle_third == Catch::Approx(0.85f / 0.95f).margin(0.03f));
    const f32 upper = (b.hairline_y - b.brow_y) * 1000.0f;
    CHECK(b.middle_third / upper == Catch::Approx(0.95f).margin(0.03f));
    CHECK(b.jaw_width < 0.92f * a.jaw_width);
    CHECK(b.jaw_width / b.cheek_width < a.jaw_width / a.cheek_width); // tapers to the chin
    CHECK(f.max_move_m < 0.04f);
}

TEST_CASE("Face preset: source vertices keep their ids, new ones lie between two older ones", "[facial][j4]") {
    const SculptedFace& f = youth();
    const auto& mesh = android()->rig.meshes[0];
    const usize n = mesh.positions.size();
    REQUIRE(f.positions.size() == n + f.parents.size());
    REQUIRE(f.normals.size() == f.positions.size());
    bool older = true, finite = true, in_range = true;
    for (usize i = 0; i < f.parents.size(); ++i) older &= f.parents[i][0] < n + i && f.parents[i][1] < n + i;
    for (const Vec3& p : f.positions) finite &= std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
    for (const u32 i : f.indices) in_range &= i < f.positions.size();
    CHECK(older);
    CHECK(finite);
    CHECK(in_range);
    // The body does not move.
    f32 body = 0.0f;
    for (usize v = 0; v < n; ++v) {
        if (mesh.positions[v].y < source().params.head_joint.y - 0.25f) body = (std::max)(body, glm::length(f.positions[v] - mesh.positions[v]));
    }
    CHECK(body == 0.0f);
}

TEST_CASE("Pose correctives of a refined mesh: added vertices move with the mean of their parents", "[facial][j4]") {
    animation::PoseCorrectives c;
    c.vertex_count = 3;
    c.entry_begin = {0, 2, 3}; // two units
    c.entry_vertex = {0, 1, 2};
    c.entry_offset = {Vec3(0.02f, 0.0f, 0.0f), Vec3(0.0f, 0.04f, 0.0f), Vec3(0.0f, 0.0f, 0.01f)};
    const std::array<std::array<u32, 2>, 2> parents{{{0, 1}, {3, 2}}}; // the second new vertex hangs on the first
    animation::append_vertex_blends(c, parents);
    CHECK(c.vertex_count == 5u);
    REQUIRE(c.entry_begin == std::vector<u32>{0, 4, 6});
    CHECK(c.entry_vertex == std::vector<u32>{0, 1, 3, 4, 2, 4});
    CHECK(glm::length(c.entry_offset[2] - Vec3(0.01f, 0.02f, 0.0f)) < 1e-7f);
    CHECK(glm::length(c.entry_offset[3] - Vec3(0.005f, 0.01f, 0.0f)) < 1e-7f);
    CHECK(glm::length(c.entry_offset[5] - Vec3(0.0f, 0.0f, 0.005f)) < 1e-7f);
}

TEST_CASE("Face preset: ARKit shapes build on the sculpted face and the blink closes over the eyeball", "[facial][j4]") {
    const SculptedFace& f = youth();
    const auto& mesh = android()->rig.meshes[0];
    std::vector<f32> weight = source().head;
    for (const auto& k : f.parents) weight.push_back(0.5f * (weight[k[0]] + weight[k[1]]));
    FaceBuildParams p = source().params;
    p.rest_normals = mesh.normals;
    p.rest_indices = mesh.indices;
    p.refined_parents = f.parents;
    p.lid_ball_m = f.lid_ball_m;
    FaceBuildReport report;
    FaceRegions regions;
    auto set = build_arkit_face_shapes(f.positions, f.normals, f.indices, weight, p, &report, &regions);
    REQUIRE(set.has_value());
    ArkitWeights w{};
    w[arkit::eyeBlinkLeft] = 1.0f;
    const auto closed = apply_blendshapes_dense(*set, f.positions, w);
    f32 lid_drop = 0.0f, others = 0.0f;
    const Vec3 eye = report.landmarks.eye_left;
    for (usize v = 0; v < f.positions.size(); ++v) {
        const f32 drop = f.positions[v].y - closed[v].y;
        if (glm::length(f.positions[v] - eye) < 0.02f) lid_drop = (std::max)(lid_drop, drop);
        else if (glm::length(f.positions[v] - eye) > 0.045f) others = (std::max)(others, std::abs(drop));
    }
    CHECK(lid_drop > 0.0055f);
    CHECK(others < 0.0005f);
    REQUIRE(set->targets.size() == 52u);
    for (const BlendshapeTarget& target : set->targets) { // every shape stays finite and within a hand's width
        f32 far_ = 0.0f;
        bool finite = true;
        for (const Vec3& d : target.deltas) {
            finite &= std::isfinite(d.x) && std::isfinite(d.y) && std::isfinite(d.z);
            far_ = (std::max)(far_, glm::length(d));
        }
        INFO(target.name);
        CHECK(finite);
        CHECK(far_ < 0.05f);
    }
}

TEST_CASE("Layered bob: hair falls down from its root, nothing springs up over the ears", "[facial][hair][j4]") {
    const auto a = android();
    SkinnedMeshData mesh = a->rig.meshes[0];
    auto r = animation::parse_hair_recipe(sample_text("hair/j4_layered_bob.hair.json"));
    REQUIRE(r.has_value());
    CHECK(animation::HairStyleRecipe{}.bangs_length_m == 0.0f); // off by default
    CHECK_FALSE(animation::HairStyleRecipe{}.over_ears);
    r->scalp.strands = 6000;
    r->frizz.flyaways = 0.0f;
    auto g = animation::build_hair_groom(a->crig.joints(), a->crig.inverse_bind(), mesh, *r);
    REQUIRE(g.has_value());
    CHECK(g->qa.passed);
    CHECK(g->qa.inside_body_pct < 1.0f);
    u32 rising = 0;
    for (usize i = 0; i < g->strands.size(); ++i) {
        const Vec3 root = g->positions[i * g->points];
        f32 top = root.y;
        for (u32 k = 1; k < g->points; ++k) top = (std::max)(top, g->positions[i * g->points + k].y);
        rising += top > root.y + 0.03f ? 1u : 0u;
    }
    CHECK(rising < g->strands.size() / 200u);
}

#endif
