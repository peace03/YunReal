// Item 225 (Phase F2.5): morphed normals against recomputed ones, the elastic / pin mask, the soft
// tissue lattice on the morphed rest shape and the GPU order morph -> skinning -> soft delta. Metric
// lines start with F25METRIC (docs/experiments/phase_f25/LOG.md).

#if defined(YR_F2A_HAS_ANIMATION) && defined(YR_F2A_HAS_RUNTIME)

#include "../anim_vfx/soft_tissue_scenes.hpp"

#include "yunreal/facial/arkit.hpp"
#include "yunreal/facial/blendshapes.hpp"
#include "yunreal/facial/face_shapes.hpp"
#include "yunreal/render/character_skinning.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <algorithm>
#include <cstdio>
#include <set>

using namespace soft_test;
using namespace yr::facial;

namespace {

struct Face {
    BlendshapeSet set;
    FaceRegions regions;
    FaceBuildReport report;
};

const Face& face() {
    static const Face f = [] {
        const auto a = android();
        const auto& mesh = a->rig.meshes[0];
        const i32 head = find_joint(a->rig.skin.joints, "head");
        REQUIRE(head >= 0);
        std::vector<f32> hw(mesh.positions.size(), 0.0f);
        for (usize v = 0; v < hw.size(); ++v) {
            for (u32 q = 0; q < 4; ++q) {
                if (mesh.joints[v][q] == static_cast<u32>(head)) hw[v] += mesh.weights[v][static_cast<glm::length_t>(q)];
            }
        }
        FaceBuildParams p;
        p.head_joint = Vec3(glm::inverse(a->rig.skin.inverse_bind_matrices[static_cast<usize>(head)])[3]);
        Face out;
        auto s = build_arkit_face_shapes(mesh.positions, mesh.normals, mesh.indices, hw, p, &out.report, &out.regions);
        REQUIRE(s.has_value());
        out.set = std::move(*s);
        REQUIRE(build_blendshape_normals(out.set, mesh.positions, mesh.normals, mesh.indices).has_value());
        return out;
    }();
    return f;
}

const SoftTissueMesh& face_region() {
    const auto& regions = android_regions();
    const auto it = std::ranges::find(regions, std::string("face"), &SoftTissueMesh::name);
    REQUIRE(it != regions.end());
    return *it;
}

ArkitWeights weights(std::initializer_list<std::pair<u32, f32>> v) {
    ArkitWeights w{};
    for (const auto& [i, x] : v) w[i] = x;
    return w;
}

f32 angle_deg(const Vec3& a, const Vec3& b) {
    return glm::degrees(std::atan2(glm::length(glm::cross(a, b)), glm::dot(a, b)));
}

} // namespace

TEST_CASE("facial: morphed normals follow the recomputed mesh normals", "[facial][225]") {
    const Face& f = face();
    const auto& mesh = android()->rig.meshes[0];
    const std::vector<Vec3> base_smooth = smooth_mesh_normals(mesh.positions, mesh.indices, mesh.normals);
    struct Pose {
        const char* name;
        ArkitWeights w;
    };
    const Pose poses[] = {
        {"blink", weights({{arkit::eyeBlinkLeft, 1.0f}, {arkit::eyeBlinkRight, 1.0f}})},
        {"blink_half", weights({{arkit::eyeBlinkLeft, 0.5f}, {arkit::eyeBlinkRight, 0.5f}})},
        {"jaw_open", weights({{arkit::jawOpen, 1.0f}})},
        {"smile_jaw_blink", weights({{arkit::mouthSmileLeft, 0.8f}, {arkit::mouthSmileRight, 0.8f}, {arkit::jawOpen, 0.4f},
                                     {arkit::eyeBlinkLeft, 0.7f}, {arkit::eyeBlinkRight, 0.7f}})},
    };
    std::vector<Vec3> n(f.set.union_vertices.size());
    for (const Pose& p : poses) {
        const auto pos = apply_blendshapes_dense(f.set, mesh.positions, p.w);
        const auto truth = smooth_mesh_normals(pos, mesh.indices, mesh.normals);
        (void)accumulate_blendshape_normals(f.set, p.w, mesh.normals, n);
        std::vector<f32> before, after;
        for (usize k = 0; k < n.size(); ++k) {
            const u32 v = f.set.union_vertices[k];
            REQUIRE(std::abs(glm::length(n[k]) - 1.0f) < 1e-4f);
            if (angle_deg(truth[v], base_smooth[v]) < 1.0f) continue; // untouched by this pose
            before.push_back(angle_deg(mesh.normals[v], truth[v]));
            after.push_back(angle_deg(n[k], truth[v]));
        }
        REQUIRE(before.size() > 20);
        std::ranges::sort(before);
        std::ranges::sort(after);
        const auto mean = [](const std::vector<f32>& x) {
            f64 s = 0.0;
            for (const f32 y : x) s += y;
            return s / static_cast<f64>(x.size());
        };
        const usize p95 = before.size() * 95 / 100;
        std::printf("F25METRIC normals pose=%s vertices=%zu before_mean_deg=%.2f before_p95=%.2f after_mean_deg=%.2f after_p95=%.2f\n",
                    p.name, before.size(), mean(before), before[p95], mean(after), after[p95]);
        CHECK(mean(after) < 0.5 * mean(before));
    }
    // Weight 0: exactly the rest normals.
    (void)accumulate_blendshape_normals(f.set, ArkitWeights{}, mesh.normals, n);
    for (usize k = 0; k < n.size(); ++k) REQUIRE(n[k] == mesh.normals[f.set.union_vertices[k]]);
}

TEST_CASE("facial: eyeBlink closes the lids up to the corners", "[facial][225]") {
    const Face& f = face();
    const auto& mesh = android()->rig.meshes[0];
    const auto closed = apply_blendshapes_dense(f.set, mesh.positions, weights({{arkit::eyeBlinkLeft, 1.0f}, {arkit::eyeBlinkRight, 1.0f}}));
    // Opening at 16 stations along each eye: lowest upper minus highest lower margin vertex near the
    // station (upper = the vertices the blink moves down).
    f32 open_max = 0.0f, closed_max = -1.0f;
    for (const Vec3& eye : {f.report.landmarks.eye_left, f.report.landmarks.eye_right}) {
        const f32 hw = f.report.landmarks.eye_half_width;
        for (int i = 0; i < 16; ++i) {
            const f32 x = eye.x + hw * (-0.95f + 1.9f * static_cast<f32>(i) / 15.0f);
            f32 upper[2] = {1e9f, 1e9f}, lower[2] = {-1e9f, -1e9f};
            for (const u32 v : f.regions.pinned_rims) {
                const Vec3& p = mesh.positions[v];
                if (std::abs(p.x - x) > 0.18f * hw || std::abs(p.y - eye.y) > 0.012f) continue;
                for (const u32 k : {0u, 1u}) {
                    const f32 y = k == 0 ? p.y : closed[v].y;
                    if (closed[v].y < p.y) {
                        upper[k] = (std::min)(upper[k], y);
                    } else {
                        lower[k] = (std::max)(lower[k], y);
                    }
                }
            }
            if (upper[0] > 1e8f || lower[0] < -1e8f) continue;
            open_max = (std::max)(open_max, upper[0] - lower[0]);
            closed_max = (std::max)(closed_max, upper[1] - lower[1]);
        }
    }
    std::printf("F25METRIC blink_close open_max_mm=%.2f closed_max_mm=%.2f\n", open_max * 1000.0f, closed_max * 1000.0f);
    CHECK(open_max > 0.007f);
    CHECK(closed_max < 0.0f); // the lids overlap everywhere
}

TEST_CASE("facial: the elastic mask pins eyelids and lips and frees cheeks and jaw", "[facial][225]") {
    const Face& f = face();
    const SoftTissueMesh& m = face_region();
    REQUIRE(f.regions.pinned_rims.size() > 40);
    for (const u32 v : f.regions.pinned_rims) REQUIRE(f.regions.elastic[v] == 0.0f);
    u32 free = 0, pinned = 0;
    for (const u32 v : m.embed_vertex) {
        free += f.regions.elastic[v] > 0.5f ? 1u : 0u;
        pinned += f.regions.elastic[v] == 0.0f ? 1u : 0u;
    }
    std::printf("F25METRIC elastic embed=%zu free=%u pinned=%u rims=%zu\n", m.embed_vertex.size(), free, pinned, f.regions.pinned_rims.size());
    CHECK(free > 30u);
    CHECK(pinned > 30u);
}

TEST_CASE("facial: soft tissue swings about the morphed rest shape", "[facial][soft][225]") {
    const Face& f = face();
    const SoftTissueMesh& m = face_region();
    const NodeBasis basis = build_node_basis(f.set, static_cast<u32>(m.rest.size()), m.embed_vertex, m.embed_nodes, m.embed_weights);
    const ArkitWeights w = weights({{arkit::jawOpen, 0.8f}, {arkit::mouthSmileLeft, 0.7f}, {arkit::mouthSmileRight, 0.7f}, {arkit::cheekPuff, 0.5f}});
    std::vector<Vec3> delta(m.rest.size());
    accumulate_node_basis(basis, w, delta);
    f32 max_node = 0.0f;
    for (const Vec3& d : delta) max_node = (std::max)(max_node, glm::length(d));
    REQUIRE(max_node > 0.002f);
    std::vector<Mat4> palette;
    flexed_palette(*android(), 0.0f, 0.0f, palette);
    const Mat4 still = root_matrix({}, 0.0f);

    // Held expression: the tissue rests on the morphed shape. A lattice that ignores the morph
    // (rest X0, targets morphed by hand) is what the old embedding could not even express.
    SoftTissueSolver s;
    s.reset(m, {}, palette, still, delta);
    SoftTissueStepStats st{};
    for (u32 i = 0; i < 180; ++i) st = s.step(1.0f / 60.0f, palette, still, 0.0f, delta);
    f32 held = 0.0f;
    for (const Vec4& o : s.node_offsets()) held = (std::max)(held, glm::length(Vec3(o)));
    CHECK(!st.exploded);

    // Talking (3 Hz jaw) while the head shakes at 3 Hz: stable, elastic part moves.
    f32 swing = 0.0f, min_vol = 1e9f, max_vol = 0.0f;
    u32 explosions = 0, inverted = 0;
    f32 pin_error = 0.0f, surface = 0.0f;
    for (u32 i = 0; i < 360; ++i) {
        const f32 t = static_cast<f32>(i) / 60.0f;
        ArkitWeights ww = w;
        ww[arkit::jawOpen] = 0.4f + 0.4f * std::sin(6.2832f * 3.0f * t);
        accumulate_node_basis(basis, ww, delta);
        const Mat4 root = root_matrix({0.04f * std::sin(6.2832f * 3.0f * t), 0.02f * std::sin(6.2832f * 6.0f * t), 0.0f}, 0.0f);
        st = s.step(1.0f / 60.0f, palette, root, 0.0f, delta);
        explosions += st.exploded ? 1u : 0u;
        inverted += st.inverted_tets;
        swing = (std::max)(swing, st.max_offset_m);
        min_vol = (std::min)(min_vol, st.volume_ratio);
        max_vol = (std::max)(max_vol, st.volume_ratio);
        for (usize k = 0; k < m.embed_vertex.size(); ++k) { // surface offset with the mask of the runtime
            Vec3 o(0.0f);
            for (u32 q = 0; q < kSoftEmbedNodes; ++q) o += m.embed_weights[k][q] * Vec3(s.node_offsets()[m.embed_nodes[k][q]]);
            const f32 e = f.regions.elastic[m.embed_vertex[k]];
            surface = (std::max)(surface, glm::length(o * e));
            if (std::ranges::binary_search(f.regions.pinned_rims, m.embed_vertex[k])) pin_error = (std::max)(pin_error, glm::length(o * e));
        }
    }
    std::printf("F25METRIC soft_morph node_delta_mm=%.2f held_offset_mm=%.3f swing_mm=%.2f surface_mm=%.2f pin_error_mm=%.4f explosions=%u "
                "inverted=%u volume=[%.3f,%.3f]\n",
                max_node * 1000.0f, held * 1000.0f, swing * 1000.0f, surface * 1000.0f, pin_error * 1000.0f, explosions, inverted, min_vol, max_vol);
    CHECK(explosions == 0u);
    CHECK(held < 0.0015f);
    CHECK(surface > 0.0005f);
    CHECK(pin_error == 0.0f);

    // Without a rest delta the solver is the item 204 one, bit for bit.
    SoftTissueSolver a, b;
    std::vector<Vec3> none;
    a.reset(m, {}, palette, still);
    b.reset(m, {}, palette, still, none);
    for (u32 i = 0; i < 60; ++i) {
        const Mat4 root = root_matrix({0.03f * std::sin(0.3f * static_cast<f32>(i)), 0.0f, 0.0f}, 0.0f);
        (void)a.step(1.0f / 60.0f, palette, root);
        (void)b.step(1.0f / 60.0f, palette, root, -1.0f, none);
    }
    REQUIRE(std::ranges::equal(a.node_offsets(), b.node_offsets()));
}

TEST_CASE("facial: GPU morph, skinning and soft tissue compose in order", "[facial][soft][225][gpu]") {
    auto dev = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!dev) SKIP("Headless Vulkan unavailable: " << dev.error().message);
    auto& device = **dev;
    const Face& f = face();
    const SoftTissueMesh& m = face_region();
    const auto asset = android();
    const SkinnedMeshData& mesh = asset->rig.meshes[0];
    render::CharacterSkinning skin;
    REQUIRE(skin.initialize(device).has_value());
    auto mesh_id = skin.add_mesh({.positions = mesh.positions, .normals = mesh.normals, .joints = mesh.joints, .weights = mesh.weights,
                                  .indices = mesh.indices},
                                 asset->crig.joint_count());
    REQUIRE(mesh_id.has_value());
    auto id = skin.add_instance(*mesh_id);
    REQUIRE(id.has_value());
    const usize n = f.set.union_vertices.size();
    // Bad input is rejected.
    const render::CharacterFaceVertex out_of_range{.vertex = static_cast<u32>(mesh.positions.size())};
    CHECK_FALSE(skin.set_face_vertices(*id, {&out_of_range, 1}).has_value());
    CHECK_FALSE(skin.set_face_frame(*id, std::vector<render::CharacterFaceFrame>(3), true).has_value());
    std::vector<render::CharacterFaceVertex> verts(n);
    for (usize k = 0; k < n; ++k) verts[k].vertex = f.set.union_vertices[k];
    REQUIRE(skin.set_face_vertices(*id, verts).has_value());
    std::vector<render::CharacterSoftEmbed> embed;
    for (usize k = 0; k < m.embed_vertex.size(); ++k) {
        const f32 e = f.regions.elastic[m.embed_vertex[k]];
        if (e <= 0.0f) continue;
        render::CharacterSoftEmbed x{.vertex = m.embed_vertex[k], .nodes = m.embed_nodes[k], .weights = m.embed_weights[k]};
        for (f32& w : x.weights) w *= e;
        embed.push_back(x);
    }
    REQUIRE(skin.set_soft_embedding(*id, embed, static_cast<u32>(m.rest.size())).has_value());

    std::vector<Mat4> palette;
    flexed_palette(*asset, 0.4f, 0.0f, palette);
    const ArkitWeights w = weights({{arkit::jawOpen, 0.6f}, {arkit::eyeBlinkLeft, 1.0f}, {arkit::eyeBlinkRight, 1.0f}, {arkit::mouthSmileLeft, 0.5f}});
    std::vector<Vec3> delta(n), normals(n);
    std::vector<Vec4> off(n);
    (void)accumulate_blendshapes(f.set, w, delta);
    (void)accumulate_blendshape_normals(f.set, w, mesh.normals, normals);
    skin_morph_offsets(f.set.union_vertices, delta, mesh.joints, mesh.weights, palette, off);
    std::vector<render::CharacterFaceFrame> frame(n);
    for (usize k = 0; k < n; ++k) frame[k] = {.offset = Vec4(Vec3(off[k]), 0.9f), .normal = Vec4(normals[k], 0.1f), .shadow = Vec4(0.0f)};
    std::vector<Vec4> nodes(m.rest.size());
    for (usize i = 0; i < nodes.size(); ++i) nodes[i] = Vec4(0.002f * std::sin(static_cast<f32>(i)), 0.001f, -0.0015f, 0.0f);

    const auto submit = [&] {
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        REQUIRE(skin.record(**cmd).has_value());
        (*cmd)->end();
        REQUIRE(device.submit(**cmd).has_value());
    };
    REQUIRE(skin.set_palette(*id, palette).has_value());
    REQUIRE(skin.set_face_frame(*id, frame, true).has_value());
    REQUIRE(skin.set_soft_offsets(*id, nodes).has_value());
    CHECK(skin.view(*id).face_shade.is_valid());
    submit();
    CHECK(skin.stats().face_dispatches_last_record == 1u);
    CHECK(skin.stats().soft_dispatches_last_record == 1u);

    // Reference: morph in bind space, then LBS, then the soft delta.
    SkinnedMeshData morphed = mesh;
    morphed.positions = apply_blendshapes_dense(f.set, mesh.positions, w);
    std::vector<Vec3> cpu;
    REQUIRE(skin_vertices_lbs(palette, morphed, cpu).has_value());
    const std::vector<Vec3> before_soft = cpu;
    for (const auto& e : embed) {
        for (u32 q = 0; q < kSoftEmbedNodes; ++q) cpu[e.vertex] += e.weights[q] * Vec3(nodes[e.nodes[q]]);
    }
    auto gpu = skin.read_positions(*id);
    auto frames = skin.read_tangent_frames(*id);
    REQUIRE((gpu.has_value() && frames.has_value()));
    f32 worst = 0.0f, pin = 0.0f, worst_n = 0.0f, worst_t = 0.0f;
    for (usize i = 0; i < cpu.size(); ++i) worst = (std::max)(worst, glm::length((*gpu)[i] - cpu[i]));
    for (const u32 v : f.regions.pinned_rims) pin = (std::max)(pin, glm::length((*gpu)[v] - before_soft[v]));
    for (usize k = 0; k < n; ++k) {
        const auto& [gn, gt] = (*frames)[f.set.union_vertices[k]];
        worst_n = (std::max)(worst_n, glm::length(gn - normals[k]));
        worst_t = (std::max)(worst_t, (std::max)(std::abs(glm::dot(gn, gt)), std::abs(glm::length(gt) - 1.0f)));
    }
    std::printf("F25METRIC gpu_face vertices=%zu position_err_m=%.2e pin_err_m=%.2e normal_err=%.2e tangent_err=%.2e\n", n, worst, pin, worst_n, worst_t);
    CHECK(worst < 1e-4f);
    CHECK(pin < 1e-5f);
    CHECK(worst_n < 1e-5f);
    CHECK(worst_t < 1e-5f);

    // Skinned without a face frame (forensic scrub): plain skin, no shading record.
    REQUIRE(skin.set_palette(*id, palette).has_value());
    CHECK_FALSE(skin.view(*id).face_shade.is_valid());
    submit();
    CHECK(skin.stats().face_dispatches_last_record == 0u);
    CHECK_FALSE(skin.view(*id).face_shade.is_valid());
    REQUIRE(skin_vertices_lbs(palette, mesh, cpu).has_value());
    gpu = skin.read_positions(*id);
    REQUIRE(gpu.has_value());
    worst = 0.0f;
    for (usize i = 0; i < cpu.size(); ++i) worst = (std::max)(worst, glm::length((*gpu)[i] - cpu[i]));
    CHECK(worst < 1e-4f);
    // Cleared: frames are refused, the buffers are gone.
    REQUIRE(skin.set_face_vertices(*id, {}).has_value());
    CHECK_FALSE(skin.set_face_frame(*id, frame, true).has_value());
    skin.destroy();
}

#endif
