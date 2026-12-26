// Phase I-1: sewing-pattern garments (pack:garment) on the XPBD solver. The default tests use a
// synthetic two-panel tube and the sample outfit on the sample android. With YR_I1_GARMENT and
// YR_I1_SHOTS=<dir> it simulates any pack:garment files on the walking android and prints I1BMETRIC
// lines + PPM frames (docs/experiments/phase_i1b/LOG.md).

#include "garment_metrics.hpp"
#include "garment_shots.hpp"

#include "yunreal/animation/character_animator.hpp"
#include "yunreal/animation/garment.hpp"
#include "yunreal/animation/pose_correctives.hpp"

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>

using namespace yr;
using namespace yr::animation;

namespace {

std::shared_ptr<const CharacterAsset> android_asset() {
    const char* other = std::getenv("YR_I1_CHARACTER"); // Phase J-3: metrics of refitted garments on other bodies
    auto r = load_character_asset(other != nullptr ? std::string(other) : std::string(YR_SAMPLES_DIR) + "/skyline42/characters/skyline_android.character.json");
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
    f64 display_ms = 0.0;             ///< refined mesh of every layer, mean
    std::vector<f32> stretch_p99;     ///< per layer: structural links, last frame (I-1 definition)
    std::vector<f32> stretch_all_p99; ///< per layer: structural links, every walk frame
    std::vector<i1b::Penetration> pen; ///< per layer, every walk frame (`measure`)
    bool finite = true;
};

f32 percentile99(std::vector<f32>& v) {
    if (v.empty()) return 0.0f;
    const auto k = v.begin() + static_cast<std::ptrdiff_t>(v.size() * 99 / 100);
    std::nth_element(v.begin(), k, v.end());
    return *k;
}

/// Phase J-2b options of a measured walk. YR_I1_DEFORM: c = pose correctives, b = and the cloth sees that
/// surface, l = joint limits, s = arm self-collision. YR_I1_CLIP: a clip instead of the walk.
struct Deform {
    std::string flags;
    i32 clip = -1;
    std::optional<PoseCorrectives> file;
    std::optional<CorrectedSurface> surface;
    CorrectiveScratch scratch;
    std::vector<Vec3> offsets, normals;
    SkinnedMeshData body;

    explicit Deform(const CharacterAsset& a) : body(a.rig.meshes.front()) {
        if (const char* f = std::getenv("YR_I1_DEFORM")) flags = f;
        if (const char* n = std::getenv("YR_I1_CLIP")) {
            for (usize i = 0; i < a.rig.clips.size(); ++i) clip = a.rig.clips[i].name == n ? static_cast<i32>(i) : clip;
            REQUIRE(clip >= 0);
        }
        if (!has('c')) return;
        REQUIRE(a.crig.desc().correctives.has_value());
        auto r = read_pose_correctives((std::filesystem::path(a.path).parent_path() / *a.crig.desc().correctives).string());
        REQUIRE(r.has_value());
        file = std::move(*r);
        surface.emplace(body);
        offsets.resize(file->vertex_count);
    }
    [[nodiscard]] bool has(char f) const { return flags.find(f) != std::string::npos; }
    void update(const SkinnedMeshData& rest, std::span<const Mat4> palette) {
        if (!file) return;
        evaluate_pose_correctives(*file, palette, offsets, scratch);
        surface->update(rest, offsets, 1.0f, body.positions, normals);
    }
};

/// 1 s settle, then `seconds` of walking. Optional frames as PPM.
Metrics walk(const CharacterAsset& a, const SewnGarment& g, f32 seconds, const char* shots, const std::string& tag,
             bool measure = false) {
    CharacterAnimator anim(std::make_shared<const CharacterAsset>(a));
    auto solver = make_xpbd_garment(g.desc);
    constexpr f32 dt = 1.0f / 60.0f;
    const usize layers = g.desc.layers.size();
    const SkinnedMeshData& body = a.rig.meshes.front();
    Metrics out;
    out.pen.resize(layers);
    std::vector<f64> ms;
    std::vector<SewnDisplayFrame> shown(layers);
    std::vector<std::vector<f32>> stretch(layers), stretch_all(layers);
    const auto add_stretch = [&](std::vector<std::vector<f32>>& to) {
        for (usize k = 0; k < layers; ++k) {
            const auto x = solver->nodes(static_cast<u32>(k));
            for (const GarmentMeshLink& c : g.desc.layers[k].mesh_links) {
                if (c.family == 0) to[k].push_back(glm::length(x[c.i] - x[c.j]) / c.rest - 1.0f);
            }
        }
    };
    const auto display = [&] {
        for (usize k = 0; k < layers; ++k) update_sewn_display(g.display[k], *solver, static_cast<u32>(k), shown[k]);
    };
    i1b::BodyRuler body_ruler(a.crig, body);
    const std::vector<Mat4> rest(a.crig.joint_count(), Mat4(1.0f));
    solver->reset({rest, a.crig.rest_model(), Mat4(1.0f), Vec3(0.0f), dt});
    display(); // the drape: rest shape of the rulers' topology
    std::vector<i1b::MeshRuler> cloth_ruler;
    for (usize k = 0; k < layers; ++k) cloth_ruler.emplace_back(shown[k].points, g.display[k].point_triangles);
    std::vector<Vec3> skin;
    Deform deform(a);
    Vec3 pos(0.0f);
    const u32 frames = static_cast<u32>((1.0f + seconds) / dt);
    for (u32 f = 0; f < frames; ++f) {
        const f32 t = static_cast<f32>(f) * dt;
        const f32 speed = t < 1.0f || deform.clip >= 0 ? 0.0f : 1.2f;
        pos.z += speed * dt;
        const Mat4 root = glm::translate(Mat4(1.0f), pos);
        AnimatorInput in{};
        in.speed_mps = speed;
        in.joint_limits = deform.has('l');
        in.self_collision = deform.has('s');
        if (deform.clip >= 0 && t >= 1.0f) {
            in.pose_clip = deform.clip;
            in.pose_time = t - 1.0f;
        }
        anim.update(dt, in, root, {});
        deform.update(body, anim.palette());
        GarmentFrame frame{anim.palette(), anim.model(), root, Vec3(0.0f), dt};
        if (deform.has('b')) frame.body_positions = deform.body.positions;
        if (f == 0) solver->reset(frame);
        const GarmentStepStats st = solver->step(frame);
        out.finite = out.finite && !st.non_finite;
        if (t >= 1.0f) ms.push_back(st.ms);
        const bool shoot = shots && (f == 59 || f == frames - 20 || f == frames - 1);
        if ((measure && t >= 1.0f) || shoot) {
            REQUIRE(skin_vertices_lbs(anim.palette(), deform.body, skin));
            const auto d0 = std::chrono::steady_clock::now();
            display();
            if (t >= 1.0f) out.display_ms += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - d0).count();
        }
        if (measure && t >= 1.0f) {
            body_ruler.pose(skin);
            for (usize k = 0; k < layers; ++k) body_ruler.add(shown[k].points, cloth_ruler[k], out.pen[k]);
            add_stretch(stretch_all);
        }
        if (shoot) {
            const Vec3 at = Vec3(root * Vec4(0.0f, 1.0f, 0.0f, 1.0f));
            for (const auto& [view, eye] : {std::pair{"front", Vec3(1.0f, 1.3f, 2.8f)}, std::pair{"back", Vec3(-1.2f, 1.3f, -2.8f)}}) {
                e2shots::Image img(640, 800, Vec3(root * Vec4(eye, 1.0f)), at);
                img.mesh(skin, body.indices, Vec3(0.62f, 0.64f, 0.68f), root);
                for (usize k = 0; k < layers; ++k) img.mesh(shown[k].points, g.display[k].point_triangles, Vec3(0.25f, 0.45f, 0.85f), root);
                REQUIRE(img.write(std::string(shots) + "/i1b_garment_" + tag + "_f" + std::to_string(f) + "_" + view + ".ppm"));
            }
        }
    }
    add_stretch(stretch);
    if (const char* map = std::getenv("YR_I1_STRAIN"); map != nullptr && measure) { // layer, x, y, z, mean strain walking, strain draped, |vertical| of the link
        std::ofstream csv(std::string(map) + "/strain_" + tag + ".csv");
        for (usize k = 0; k < layers; ++k) {
            const GarmentLayerDesc& l = g.desc.layers[k];
            std::vector<const GarmentMeshLink*> links;
            for (const GarmentMeshLink& c : l.mesh_links) {
                if (c.family == 0) links.push_back(&c);
            }
            for (usize n = 0; n < links.size(); ++n) {
                f64 sum = 0.0;
                for (usize at = n; at < stretch_all[k].size(); at += links.size()) sum += static_cast<f64>(stretch_all[k][at]);
                const Vec3 c = 0.5f * (l.bind[links[n]->i] + l.bind[links[n]->j]), d = l.bind[links[n]->i] - l.bind[links[n]->j];
                csv << k << ',' << c.x << ',' << c.y << ',' << c.z << ',' << sum * static_cast<f64>(links.size()) / static_cast<f64>(stretch_all[k].size()) << ','
                    << glm::length(d) / links[n]->rest - 1.0f << ',' << std::abs(d.y) / glm::length(d) << '\n';
            }
        }
    }
    std::sort(ms.begin(), ms.end());
    out.display_ms /= static_cast<f64>(ms.size());
    out.ms_p50 = ms[ms.size() / 2];
    out.ms_p99 = ms[ms.size() * 99 / 100];
    for (usize k = 0; k < layers; ++k) {
        out.stretch_p99.push_back(percentile99(stretch[k]));
        out.stretch_all_p99.push_back(percentile99(stretch_all[k]));
    }
    return out;
}

SewnPattern read_pattern(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    auto p = parse_sewn_pattern(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
    REQUIRE(p.has_value());
    return *p;
}

} // namespace

TEST_CASE("Sewn garment: seams weld, the top opening is pinned, the walk stays finite", "[garment][i1]") {
    const auto a = android_asset();
    const SewnPattern p = two_panel_skirt(12, 10);
    auto g = build_sewn_garment(a->crig, a->rig.meshes.front(), std::span(&p, 1));
    REQUIRE(g.has_value());
    const GarmentLayerDesc& l = g->desc.layers[0];
    CHECK(l.bind.size() == p.positions.size() - 22); // 11 seam pairs on each side welded
    CHECK(g->node_of[0].size() == p.positions.size());
    CHECK(std::count(l.pin.begin(), l.pin.end(), 0.0f) == 24); // waist ring only, not the hem
    const Metrics m = walk(*a, *g, 1.0f, nullptr, "");
    CHECK(m.finite);
    CHECK(m.stretch_p99[0] < 0.45f); // two flat 0.5 m panels are 10 % too narrow for the hips; unsewn ones read 3+
}

TEST_CASE("Sewn garment: invalid input is rejected", "[garment][i1]") {
    CHECK_FALSE(parse_sewn_pattern("{"));
    CHECK_FALSE(parse_sewn_pattern(R"({"positions":[[0,0,0]],"pattern_uv":[[0,0]],"quads":[[0,1,2,3]]})"));
    CHECK_FALSE(parse_sewn_pattern(R"({"positions":[[0,0,0]],"pattern_uv":[],"quads":[[0,0,0,0]]})"));
    CHECK(parse_sewn_pattern(R"({"name":"q","positions":[[0,0,0]],"pattern_uv":[[0,0]],"quads":[[0,0,0,0]],"extra":1})"));
}

TEST_CASE("Sewn garment: the sample outfit stays on the walking body", "[garment][i1b]") {
    const auto a = android_asset();
    const std::string dir = std::string(YR_SAMPLES_DIR) + "/skyline42/garments/";
    const std::vector<SewnPattern> worn{read_pattern(dir + "pants.garment.json"), read_pattern(dir + "tshirt.garment.json")};
#ifdef NDEBUG
    const auto g = build_sewn_garment(a->crig, a->rig.meshes.front(), worn);
#else // unoptimized the full drape takes minutes: the debug run checks the build path and that it stays finite
    const auto g = build_sewn_garment(a->crig, a->rig.meshes.front(), worn, {.sew_iterations = 30, .drape_seconds = 0.05f});
#endif
    REQUIRE(g.has_value());
    CHECK(g->desc.layers[1].inner == 0);
    for (usize k = 0; k < 2; ++k) { // render mesh: valid topology with the pattern's own uvs
        const SewnDisplay& d = g->display[k];
        CHECK(d.uvs.size() == d.point_of.size());
        CHECK(*std::max_element(d.indices.begin(), d.indices.end()) < d.point_of.size());
        CHECK(*std::max_element(d.point_of.begin(), d.point_of.end()) + 1 < d.point_first.size());
    }
#ifndef NDEBUG
    auto solver = make_xpbd_garment(g->desc);
    CharacterAnimator anim(a);
    for (int f = 0; f < 5; ++f) {
        anim.update(1.0f / 60.0f, {.speed_mps = 1.2f}, Mat4(1.0f), {});
        CHECK_FALSE(solver->step({anim.palette(), anim.model(), Mat4(1.0f), Vec3(0.0f), 1.0f / 60.0f}).non_finite);
    }
    return;
#else
    const Metrics m = walk(*a, *g, 0.5f, nullptr, "", true);
    CHECK(m.finite);
    for (usize k = 0; k < 2; ++k) {
        INFO("layer " << k);
        CHECK(m.stretch_all_p99[k] < 0.12f);
        CHECK(m.pen[k].cloth_max < 0.01);
        for (const i1b::Region r : {i1b::Chest, i1b::Thigh, i1b::Knee}) CHECK(m.pen[k].poke_max[r] < 0.015);
    }
#endif
}

TEST_CASE("Sewn garment: pack:garment files on the walking android", "[.][i1-garment]") {
    // YR_I1_GARMENT = outfits separated by ';', each one or more files joined by '+', innermost first.
    const char* list = std::getenv("YR_I1_GARMENT");
    if (!list) SKIP("YR_I1_GARMENT not set");
    const char* shots = std::getenv("YR_I1_SHOTS");
    const auto a = android_asset();
    std::stringstream ss(list);
    for (std::string outfit; std::getline(ss, outfit, ';');) {
        if (outfit.empty()) continue;
        std::vector<SewnPattern> worn;
        std::string tag;
        std::stringstream files(outfit);
        for (std::string path; std::getline(files, path, '+');) {
            worn.push_back(read_pattern(path));
            tag += (tag.empty() ? "" : "+") + worn.back().name;
        }
        const auto b0 = std::chrono::steady_clock::now();
        const auto g = build_sewn_garment(a->crig, a->rig.meshes.front(), worn);
        REQUIRE(g.has_value());
        const f64 build_s = std::chrono::duration<f64>(std::chrono::steady_clock::now() - b0).count();
        const Metrics m = walk(*a, *g, 4.0f, shots, tag, true);
        std::printf("I1BMETRIC outfit=%s build_s=%.2f step_ms_p50=%.3f step_ms_p99=%.3f display_ms=%.3f finite=%d\n", tag.c_str(), build_s,
                    m.ms_p50, m.ms_p99, m.display_ms, m.finite ? 1 : 0);
        for (usize k = 0; k < worn.size(); ++k) {
            const i1b::Penetration& q = m.pen[k];
            std::printf("I1BMETRIC   let_out=%.4f ", static_cast<double>(g->let_out[k]));
            std::printf("garment=%s nodes=%zu links=%zu frames=%u stretch_p99=%.3f stretch_all_p99=%.3f cloth_in_pct=%.2f/%.2f "
                        "cloth_crease_pct=%.2f/%.2f depth_mm=%.1f",
                        worn[k].name.c_str(), g->desc.layers[k].bind.size(), g->desc.layers[k].mesh_links.size(), q.frames,
                        static_cast<double>(m.stretch_p99[k]), static_cast<double>(m.stretch_all_p99[k]), q.cloth_mean * 100.0, q.cloth_max * 100.0,
                        q.cloth_crease_mean * 100.0, q.cloth_crease_max * 100.0, static_cast<double>(q.depth_max_m) * 1000.0);
            for (usize r = 0; r < i1b::RegionCount; ++r) std::printf(" poke_%s_pct=%.2f/%.2f", i1b::kRegionNames[r], q.poke_mean[r] * 100.0, q.poke_max[r] * 100.0);
            std::printf("\n");
        }
        CHECK(m.finite);
    }
}

TEST_CASE("Sewn garment: links strained beyond the limit of the cloth are let out", "[garment][j3b]") {
    const auto a = android_asset();
    const SkinnedMeshData& body = a->rig.meshes.front();
    std::vector<SewnPattern> plain{two_panel_skirt(16, 10)}, limited = plain;
    limited[0].strain_limit = {0.015f, 0.02f, 0.03f};
    const auto before = build_sewn_garment(a->crig, body, plain), after = build_sewn_garment(a->crig, body, limited);
    REQUIRE((before.has_value() && after.has_value()));
    CHECK(before->let_out[0] == 0.0f);
    CHECK(after->let_out[0] >= 0.0f);
    CHECK(after->let_out[0] < SewnGarmentParams{}.relax_max);
    const auto &from = before->desc.layers[0].mesh_links, &to = after->desc.layers[0].mesh_links;
    REQUIRE(from.size() == to.size());
    for (usize i = 0; i < from.size(); ++i) {
        CHECK(to[i].rest >= from[i].rest * 0.9999f); // only ever longer
        CHECK(to[i].rest <= from[i].rest * (1.001f + SewnGarmentParams{}.relax_max));
        if (to[i].family != 3) CHECK((to[i].strain_limit >= 0.015f && to[i].strain_limit <= 0.0301f)); // bend links follow
        CHECK(from[i].strain_limit == 0.0f);
    }
    CHECK_FALSE(parse_sewn_pattern(R"({"positions":[[0,0,0]],"pattern_uv":[[0,0]],"quads":[[0,0,0,0]],"strain_limit":[2,0,0]})").has_value());
}

TEST_CASE("Sewn garment: the cloth follows a body surface given per frame", "[garment][j3b]") {
    const auto a = android_asset();
    const SkinnedMeshData& body = a->rig.meshes.front();
    const std::vector<SewnPattern> worn{two_panel_skirt(16, 10)};
    const auto g = build_sewn_garment(a->crig, body, worn);
    REQUIRE(g.has_value());
    const std::vector<Mat4> rest(a->crig.joint_count(), Mat4(1.0f));
    std::vector<Vec3> wide = body.positions;
    for (Vec3& p : wide) p += Vec3(p.x, 0.0f, p.z) * 0.1f; // a body 10 % wider
    const auto run = [&](std::span<const Vec3> surface) {
        auto solver = make_xpbd_garment(g->desc);
        const GarmentFrame f{.palette = rest, .model = a->crig.rest_model(), .body_positions = surface};
        solver->reset(f);
        for (int i = 0; i < 60; ++i) solver->step(f);
        const auto x = solver->nodes(0);
        return std::vector<Vec3>(x.begin(), x.end());
    };
    const auto radius = [](const std::vector<Vec3>& x) {
        f32 r = 0.0f;
        for (const Vec3& p : x) r += std::sqrt(p.x * p.x + p.z * p.z);
        return r / static_cast<f32>(x.size());
    };
    const auto built = run({}), same = run(body.positions), wider = run(wide), wrong = run(std::span(wide).first(3));
    CHECK(built == same);
    CHECK(built == wrong); // another size is ignored
    CHECK(radius(wider) > radius(built) + 0.002f);
}
