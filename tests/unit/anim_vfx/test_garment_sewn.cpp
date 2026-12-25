// Phase I-1: sewing-pattern garments (pack:garment) on the XPBD solver. The default tests use a
// synthetic two-panel tube on the sample android. With YR_I1_GARMENT=<a.garment.json;...> and
// YR_I1_SHOTS=<dir> it simulates real GarmentCode garments on the walking android and prints
// I1METRIC lines + PPM frames (docs/experiments/phase_i1/LOG.md).

#include "garment_shots.hpp"

#include "yunreal/animation/character_animator.hpp"
#include "yunreal/animation/garment.hpp"

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>

using namespace yr;
using namespace yr::animation;

namespace {

std::shared_ptr<const CharacterAsset> android_asset() {
    auto r = load_character_asset(std::string(YR_SAMPLES_DIR) + "/skyline42/characters/skyline_android.character.json");
    REQUIRE(r.has_value());
    return *r;
}

/// A skirt as two flat panels (front, back) sewn at the sides, as pack:garment writes them.
SewnPattern two_panel_skirt(u32 cols, u32 rows) {
    SewnPattern p;
    p.name = "tube";
    const f32 width = 0.5f, height = 0.45f;
    for (int side = 0; side < 2; ++side) {
        const u32 base = static_cast<u32>(p.positions.size());
        for (u32 r = 0; r <= rows; ++r) {
            for (u32 c = 0; c <= cols; ++c) {
                const f32 u = static_cast<f32>(c) / static_cast<f32>(cols), v = static_cast<f32>(r) / static_cast<f32>(rows);
                const f32 x = (u - 0.5f) * width * (side == 0 ? 1.0f : -1.0f);
                p.positions.push_back({x, 1.05f - v * height, side == 0 ? 0.2f : -0.2f});
                p.pattern_uv.push_back({u * width, -v * height});
            }
        }
        for (u32 r = 0; r < rows; ++r) {
            for (u32 c = 0; c < cols; ++c) {
                const u32 a = base + r * (cols + 1) + c;
                p.quads.push_back({a, a + cols + 1, a + cols + 2, a + 1});
            }
        }
    }
    const u32 back = (rows + 1) * (cols + 1);
    for (u32 r = 0; r <= rows; ++r) {
        p.seams.push_back({r * (cols + 1) + cols, back + r * (cols + 1)});
        p.seams.push_back({r * (cols + 1), back + r * (cols + 1) + cols});
    }
    return p;
}

struct Metrics {
    f64 ms_p50 = 0.0, ms_p99 = 0.0;
    f32 stretch_p99 = 0.0f;
    u32 inside = 0;       ///< nodes inside a capsule on the last frame
    bool finite = true;
};

/// 1 s settle, then `seconds` of walking. Optional frames as PPM.
Metrics walk(const CharacterAsset& a, const SewnGarment& g, f32 seconds, const char* shots, const std::string& tag) {
    CharacterAnimator anim(std::make_shared<const CharacterAsset>(a));
    auto solver = make_xpbd_garment(g.desc);
    constexpr f32 dt = 1.0f / 60.0f;
    const GarmentLayerDesc& layer = g.desc.layers[0];
    std::vector<f64> ms;
    std::vector<f32> stretch;
    std::vector<GarmentCapsule> caps;
    Metrics out;
    Vec3 pos(0.0f);
    const u32 frames = static_cast<u32>((1.0f + seconds) / dt);
    for (u32 f = 0; f < frames; ++f) {
        const f32 t = static_cast<f32>(f) * dt;
        const f32 speed = t < 1.0f ? 0.0f : 1.2f;
        pos.z += speed * dt;
        const Mat4 root = glm::translate(Mat4(1.0f), pos);
        AnimatorInput in{};
        in.speed_mps = speed;
        anim.update(dt, in, root, {});
        const GarmentFrame frame{anim.palette(), anim.model(), root, Vec3(0.0f), dt};
        const GarmentStepStats st = solver->step(frame);
        out.finite = out.finite && !st.non_finite;
        if (t >= 1.0f) ms.push_back(st.ms);
        if (shots && (f == 59 || f == frames - 20 || f == frames - 1)) {
            std::vector<Vec3> body;
            REQUIRE(skin_vertices_lbs(anim.palette(), a.rig.meshes.front(), body));
            const Vec3 at = Vec3(root * Vec4(0.0f, 1.0f, 0.0f, 1.0f));
            for (const auto& [view, eye] : {std::pair{"front", Vec3(1.0f, 1.3f, 2.8f)}, std::pair{"back", Vec3(-1.2f, 1.3f, -2.8f)}}) {
                e2shots::Image img(640, 800, Vec3(root * Vec4(eye, 1.0f)), at);
                img.mesh(body, a.rig.meshes.front().indices, Vec3(0.62f, 0.64f, 0.68f), root);
                img.mesh(solver->nodes(0), layer.mesh_triangles, Vec3(0.25f, 0.45f, 0.85f), root);
                REQUIRE(img.write(std::string(shots) + "/i1_garment_" + tag + "_f" + std::to_string(f) + "_" + view + ".ppm"));
            }
        }
    }
    const auto x = solver->nodes(0);
    for (const GarmentMeshLink& k : layer.mesh_links) {
        if (k.family == 0) stretch.push_back(glm::length(x[k.i] - x[k.j]) / k.rest - 1.0f);
    }
    pose_garment_capsules(g.desc, anim.model(), caps);
    for (const Vec3& p : x) {
        for (const GarmentCapsule& c : caps) {
            const Vec3 ab = c.b - c.a;
            const f32 u = std::clamp(glm::dot(p - c.a, ab) / (std::max)(glm::dot(ab, ab), 1e-9f), 0.0f, 1.0f);
            if (glm::length(p - (c.a + ab * u)) < c.ra + (c.rb - c.ra) * u - 1e-3f) {
                ++out.inside;
                break;
            }
        }
    }
    std::sort(ms.begin(), ms.end());
    std::sort(stretch.begin(), stretch.end());
    out.ms_p50 = ms[ms.size() / 2];
    out.ms_p99 = ms[ms.size() * 99 / 100];
    out.stretch_p99 = stretch[stretch.size() * 99 / 100];
    return out;
}

} // namespace

TEST_CASE("Sewn garment: seams weld, the top opening is pinned, the walk stays finite", "[garment][i1]") {
    const auto a = android_asset();
    const SewnPattern p = two_panel_skirt(12, 10);
    auto g = build_sewn_garment(a->crig, a->rig.meshes.front(), p);
    REQUIRE(g.has_value());
    const GarmentLayerDesc& l = g->desc.layers[0];
    CHECK(l.bind.size() == p.positions.size() - 22); // 11 seam pairs on each side welded
    CHECK(g->node_of.size() == p.positions.size());
    CHECK(std::count(l.pin.begin(), l.pin.end(), 0.0f) == 24); // waist ring only, not the hem
    CHECK(g->desc.capsules.size() >= 10);
    const Metrics m = walk(*a, *g, 1.0f, nullptr, "");
    CHECK(m.finite);
    CHECK(m.stretch_p99 < 1.0f); // unsewn panels read 3+; capsules around the waist still stretch ~0.6
}

TEST_CASE("Sewn garment: invalid input is rejected", "[garment][i1]") {
    CHECK_FALSE(parse_sewn_pattern("{"));
    CHECK_FALSE(parse_sewn_pattern(R"({"positions":[[0,0,0]],"pattern_uv":[[0,0]],"quads":[[0,1,2,3]]})"));
    CHECK_FALSE(parse_sewn_pattern(R"({"positions":[[0,0,0]],"pattern_uv":[],"quads":[[0,0,0,0]]})"));
    CHECK(parse_sewn_pattern(R"({"name":"q","positions":[[0,0,0]],"pattern_uv":[[0,0]],"quads":[[0,0,0,0]],"extra":1})"));
}

TEST_CASE("Sewn garment: pack:garment files on the walking android", "[.][i1-garment]") {
    const char* list = std::getenv("YR_I1_GARMENT");
    if (!list) SKIP("YR_I1_GARMENT not set");
    const char* shots = std::getenv("YR_I1_SHOTS");
    const auto a = android_asset();
    std::stringstream ss(list);
    for (std::string path; std::getline(ss, path, ';');) {
        if (path.empty()) continue;
        std::ifstream in(path, std::ios::binary);
        REQUIRE(in.good());
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto p = parse_sewn_pattern(text);
        REQUIRE(p.has_value());
        auto g = build_sewn_garment(a->crig, a->rig.meshes.front(), *p);
        REQUIRE(g.has_value());
        const Metrics m = walk(*a, *g, 4.0f, shots, p->name);
        std::printf("I1METRIC garment=%s nodes=%zu links=%zu quads=%zu ms_p50=%.3f ms_p99=%.3f stretch_p99=%.3f "
                    "nodes_in_capsule=%u finite=%d\n",
                    p->name.c_str(), g->desc.layers[0].bind.size(), g->desc.layers[0].mesh_links.size(), p->quads.size(),
                    m.ms_p50, m.ms_p99, static_cast<double>(m.stretch_p99), m.inside, m.finite ? 1 : 0);
        CHECK(m.finite);
    }
}
