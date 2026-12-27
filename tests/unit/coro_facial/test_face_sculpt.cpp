// Phase J-4 face presets: the sample preset reaches its proportions, rigs and vertex ids survive, the ARKit shapes work
// on the sculpted mesh, recipes are checked, and the empty preset moves nothing.

#if defined(YR_F2A_HAS_ANIMATION) && defined(YR_F2A_HAS_RUNTIME)

#include "../anim_vfx/soft_tissue_scenes.hpp"

#include "yunreal/animation/hair_groom.hpp"
#include "yunreal/animation/pose_correctives.hpp"
#include "yunreal/animation/skin_look.hpp"
#include "yunreal/facial/arkit.hpp"
#include "yunreal/facial/blendshapes.hpp"
#include "yunreal/facial/face_sculpt.hpp"

#include <catch2/catch_approx.hpp>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>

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

TEST_CASE("Face preset: fairing takes the ridges out of nose, lips and chin", "[facial][j4b]") {
    // Bend across the sharpest twentieth of the edges of a zone (95th percentile, radians).
    const auto bend = [](const SculptedFace& f, const Vec3& at, f32 radius) {
        std::map<std::pair<u32, u32>, Vec3> first;
        std::vector<f32> all;
        for (usize t = 0; t + 2 < f.indices.size(); t += 3) {
            const std::array<u32, 3> v{f.indices[t], f.indices[t + 1], f.indices[t + 2]};
            const Vec3 &a = f.positions[v[0]], &b = f.positions[v[1]], &c = f.positions[v[2]];
            if (glm::length((a + b + c) / 3.0f - at) > radius) continue;
            const Vec3 x = glm::cross(b - a, c - a);
            const f32 l = glm::length(x);
            if (l < 1e-12f) continue;
            for (u32 k = 0; k < 3; ++k) {
                const auto key = std::minmax(v[k], v[(k + 1) % 3]);
                const auto [it, fresh] = first.try_emplace(key, x / l);
                if (fresh) continue;
                all.push_back(std::acos(std::clamp(glm::dot(it->second, x / l), -1.0f, 1.0f)));
            }
        }
        REQUIRE(all.size() > 50u);
        std::ranges::sort(all);
        return all[all.size() * 95 / 100];
    };
    auto r = parse_face_recipe(sample_text("face/ea_youth_natural.face.json"));
    REQUIRE(r.has_value());
    r->mesh.fairing = 0.0f;
    auto rough = sculpt(*r);
    REQUIRE(rough.has_value());
    const SculptedFace& smooth = youth();
    CHECK(smooth.positions.size() == rough->positions.size());
    const f32 top = smooth.after.brow_y, low = smooth.after.chin_y, base = smooth.after.nose_base_y;
    f32 z = -1.0f;
    for (const Vec3& p : smooth.positions) z = p.y > low && p.y < top ? (std::max)(z, p.z) : z;
    const f32 bridge0 = bend(*rough, {0.0f, 0.3f * base + 0.7f * top, z - 0.018f}, 0.018f), bridge1 = bend(smooth, {0.0f, 0.3f * base + 0.7f * top, z - 0.018f}, 0.018f);
    const f32 chin0 = bend(*rough, {0.0f, low + 0.008f, z - 0.03f}, 0.02f), chin1 = bend(smooth, {0.0f, low + 0.008f, z - 0.03f}, 0.02f);
    std::printf("fairing: 95th percentile bend, bridge %.4f -> %.4f rad, chin %.4f -> %.4f rad\n", static_cast<double>(bridge0), static_cast<double>(bridge1),
                static_cast<double>(chin0), static_cast<double>(chin1));
    CHECK(bridge1 < 0.9f * bridge0);
    CHECK(chin1 < 0.85f * chin0);
    CHECK_FALSE(parse_face_recipe(R"({"mesh": {"fairing": 4}})").has_value());
}

TEST_CASE("Face preset: the 52 shapes of the refined face stay those of the source mesh", "[facial][j4b]") {
    const SculptedFace& f = youth();
    const auto& mesh = android()->rig.meshes[0];
    const usize n = mesh.positions.size();
    auto before = build_arkit_face_shapes(mesh.positions, mesh.normals, mesh.indices, source().head, source().params);
    REQUIRE(before.has_value());
    std::vector<f32> weight = source().head;
    for (const auto& k : f.parents) weight.push_back(0.5f * (weight[k[0]] + weight[k[1]]));
    FaceBuildParams p = source().params;
    p.rest_normals = mesh.normals;
    p.rest_indices = mesh.indices;
    p.refined_parents = f.parents;
    p.lid_ball_m = f.lid_ball_m;
    auto after = build_arkit_face_shapes(f.positions, f.normals, f.indices, weight, p);
    REQUIRE(after.has_value());
    f64 all = 0.0;
    f32 worst = 0.0f, worst_between = 0.0f;
    u64 count = 0;
    for (u32 c = 0; c < kArkitCount; ++c) {
        ArkitWeights w{};
        w[c] = 1.0f;
        const auto a = apply_blendshapes_dense(*before, mesh.positions, w), b = apply_blendshapes_dense(*after, f.positions, w);
        f64 sum = 0.0, moved = 0.0;
        f32 far_ = 0.0f, between = 0.0f, size = 0.0f;
        u32 active = 0;
        for (usize v = 0; v < n; ++v) {
            const Vec3 d0 = a[v] - mesh.positions[v], d1 = b[v] - f.positions[v];
            if (glm::length(d0) < 1e-5f && glm::length(d1) < 1e-5f) continue;
            const f32 e = glm::length(d1 - d0);
            sum += static_cast<f64>(e);
            moved += static_cast<f64>(glm::length(d0));
            far_ = (std::max)(far_, e);
            size = (std::max)(size, glm::length(d0));
            ++active;
        }
        for (usize i = 0; i < f.parents.size(); ++i) {
            const auto d = [&](usize v) { return b[v] - f.positions[v]; };
            between = (std::max)(between, glm::length(d(n + i) - 0.5f * (d(f.parents[i][0]) + d(f.parents[i][1]))));
        }
        std::printf("morph %-20s source verts %5u  size %6.2f mm  mean %5.3f  max %5.2f mm  added verts off their parents' mean, max %5.2f mm\n",
                    after->targets[c].name.c_str(), active, static_cast<double>(size * 1000.0f), active ? sum / active * 1000.0 : 0.0,
                    static_cast<double>(far_ * 1000.0f), static_cast<double>(between * 1000.0f));
        all += sum;
        count += active;
        worst = (std::max)(worst, far_);
        worst_between = (std::max)(worst_between, between);
        INFO(after->targets[c].name);
        CHECK((active > 0u) == (size > 0.0f || far_ > 0.0f));
    }
    std::printf("morph transfer: mean %.3f mm, max %.2f mm on source vertices; added vertices max %.2f mm\n", all / static_cast<f64>(count) * 1000.0,
                static_cast<double>(worst * 1000.0f), static_cast<double>(worst_between * 1000.0f));
    CHECK(all / static_cast<f64>(count) < 0.0005);
    CHECK(worst < 0.01f);
}

TEST_CASE("Teeth: two closed rows behind the lips, mirrored, normals outwards", "[facial][j4b]") {
    const Vec3 mouth(0.0f, 1.55f, 0.1f);
    const animation::TeethMesh t = animation::make_teeth(mouth, 0.25f);
    for (const animation::EyeMesh* m : {&t.upper, &t.lower}) {
        REQUIRE(m->positions.size() == m->normals.size());
        REQUIRE(m->indices.size() % 3 == 0u);
        Vec3 lo(1e9f), hi(-1e9f);
        bool unit = true;
        for (usize i = 0; i < m->positions.size(); ++i) {
            lo = glm::min(lo, m->positions[i]);
            hi = glm::max(hi, m->positions[i]);
            unit &= std::abs(glm::length(m->normals[i]) - 1.0f) < 1e-3f;
        }
        CHECK(unit);
        CHECK(hi.z < mouth.z - 0.003f);          // room for the lips
        CHECK(std::abs(lo.x + hi.x) < 5e-4f);
        CHECK(hi.x - lo.x < 0.07f);
        u32 inwards = 0;
        for (usize i = 0; i + 2 < m->indices.size(); i += 3) {
            const u32 a = m->indices[i], b = m->indices[i + 1], c = m->indices[i + 2];
            const Vec3 x = glm::cross(m->positions[b] - m->positions[a], m->positions[c] - m->positions[a]);
            inwards += glm::dot(x, m->normals[a] + m->normals[b] + m->normals[c]) < -1e-12f ? 1u : 0u;
        }
        CHECK(inwards < m->indices.size() / 3u / 50u);
    }
    CHECK(animation::SkinPortraitRecipe{}.teeth == false);
}

TEST_CASE("Fringe wisps: off by default, on they gather the hair of the forehead", "[facial][hair][j4b]") {
    const animation::HairStyleRecipe off;
    CHECK(off.bangs_wisps == 0u);
    CHECK(off.bangs_curve_m == 0.0f);
    CHECK(off.parting_jitter_m == 0.0f);
    CHECK(off.crown_flat == 0.0f);
    const auto a = android();
    const SkinnedMeshData mesh = a->rig.meshes[0];
    auto r = animation::parse_hair_recipe(sample_text("hair/j4_layered_bob.hair.json"));
    REQUIRE(r.has_value());
    REQUIRE(r->style.bangs_wisps > 4u);
    r->scalp.strands = 12000;
    // Spread of the fringe tips inside a wisp against the spread of their roots.
    auto g = animation::build_hair_groom(a->crig.joints(), a->crig.inverse_bind(), mesh, *r);
    REQUIRE(g.has_value());
    std::map<u32, std::vector<usize>> wisps;
    f32 front = -1.0f;
    for (usize i = 0; i < g->strands.size(); ++i) front = (std::max)(front, g->positions[i * g->points].z);
    for (usize i = 0; i < g->strands.size(); ++i) {
        const Vec3 root = g->positions[i * g->points], tip = g->positions[(i + 1) * g->points - 1];
        if (root.z > front - 0.012f && std::abs(root.x) < 0.04f && tip.z > front - 0.02f && root.y - tip.y > 0.03f) wisps[g->strands[i].clump].push_back(i);
    }
    f64 at_root = 0.0, at_tip = 0.0;
    u32 used = 0;
    for (const auto& [k, ids] : wisps) {
        if (ids.size() < 8u) continue;
        std::vector<f32> x0, x1;
        for (const usize i : ids) {
            x0.push_back(g->positions[i * g->points].x);
            x1.push_back(g->positions[(i + 1) * g->points - 1].x);
        }
        const auto spread = [](std::vector<f32>& x) { // middle half: a few loose hairs are wanted
            std::ranges::sort(x);
            return static_cast<f64>(x[x.size() * 3 / 4] - x[x.size() / 4]);
        };
        at_root += spread(x0);
        at_tip += spread(x1);
        ++used;
    }
    CHECK(used >= 5u);
    CHECK(at_tip < 0.75 * at_root);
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
