// Item 204 (Phase D1-b): soft tissue lattice (own tetrahedralizer), XPBD solver stability / cost,
// muscle activation volume and the GPU embedding. Metric lines start with D1BMETRIC
// (docs/experiments/phase_d1b/LOG.md).

#include "soft_tissue_scenes.hpp"

#include "yunreal/render/character_skinning.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>

using namespace soft_test;

namespace {

struct RunStats {
    f64 step_us_mean = 0.0, step_us_max = 0.0;
    f32 walk_offset = 0.0f, shake_offset = 0.0f, flex_offset = 0.0f;
    u32 lbs_penetrating = 0, lbs_inverted = 0;
    f32 max_offset = 0.0f, rest_rms = 0.0f, min_volume = 1e9f, max_volume = 0.0f, max_activation = 0.0f;
    u32 explosions = 0, inverted = 0, core_contacts = 0, penetrating_vertices = 0, frames = 0, sleeping_frames = 0;
};

/// Scenario (walk / shake / flex / rest) on one region with the XPBD solver.
RunStats run_scenario(const SoftTissueMesh& m, const SoftTissueParams& params) {
    Scenario sc;
    auto asset = sc.asset;
    SoftTissueSolver s;
    RunStats out;
    std::vector<Mat4> palette;
    std::vector<Vec3> skinned;
    Mat4 root(1.0f);
    f64 total = 0.0;
    for (u32 f = 0; f < Scenario::kFrames; ++f) {
        sc.frame(f, palette, root);
        constexpr f32 dt = Scenario::kDt;
        if (f == 0) s.reset(m, params, palette, root);
        const auto t0 = std::chrono::steady_clock::now();
        const SoftTissueStepStats st = s.step(dt, palette, root);
        const f64 us = std::chrono::duration<f64, std::micro>(std::chrono::steady_clock::now() - t0).count();
        total += us;
        out.step_us_max = (std::max)(out.step_us_max, us);
        ++out.frames;
        out.explosions += st.exploded ? 1u : 0u;
        out.inverted += st.inverted_tets;
        out.core_contacts += st.core_contacts;
        out.sleeping_frames += st.sleeping ? 1u : 0u;
        out.max_offset = (std::max)(out.max_offset, st.max_offset_m);
        f32& phase = f < 240 ? out.walk_offset : f < 360 ? out.shake_offset : out.flex_offset;
        if (f < 480) phase = (std::max)(phase, st.max_offset_m);
        for (const auto& tt : m.tets) { // inverted tets of the pure LBS target (baseline)
            const auto T = s.targets();
            if (glm::dot(T[tt[1]] - T[tt[0]], glm::cross(T[tt[2]] - T[tt[0]], T[tt[3]] - T[tt[0]])) <= 0.0f) ++out.lbs_inverted;
        }
        out.max_activation = (std::max)(out.max_activation, st.activation);
        if (!st.sleeping) {
            out.min_volume = (std::min)(out.min_volume, st.volume_ratio);
            out.max_volume = (std::max)(out.max_volume, st.volume_ratio);
        }
        if (f >= 600) out.rest_rms = (std::max)(out.rest_rms, st.rms_rel_speed);
        // Surface penetration of the bone core (model space = palette skinning + offsets).
        if (f % 4 == 0) {
            REQUIRE(skin_vertices_lbs(palette, asset->rig.meshes[0], skinned).has_value());
            out.lbs_penetrating += count_core_penetrations(m, palette, skinned);
            apply_soft_offsets(m, s.node_offsets(), skinned);
            out.penetrating_vertices += count_core_penetrations(m, palette, skinned);
        }
    }
    out.step_us_mean = total / out.frames;
    return out;
}

} // namespace

TEST_CASE("Soft tissue: embedded Freudenthal lattice of the four android regions", "[soft][204]") {
    auto asset = android();
    auto descs = default_soft_tissue_regions(asset->crig);
    REQUIRE(descs.has_value());
    REQUIRE(descs->size() == 4u);
    for (const auto& d : *descs) {
        const auto t0 = std::chrono::steady_clock::now();
        auto r = build_soft_tissue(asset->crig, asset->rig.meshes[0], d);
        const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        REQUIRE(r.has_value());
        const SoftTissueMesh& m = *r;
        CHECK(m.tets.size() >= 100u);
        CHECK(m.tets.size() <= 300u);
        CHECK(m.free_nodes > 0u);
        f64 vol = 0.0;
        for (f32 v : m.tet_volume) {
            CHECK(v > 0.0f);
            vol += v;
        }
        // Six Kuhn tets tile each cube exactly.
        CHECK(std::abs(vol - static_cast<f64>(m.tets.size() / 6u) * std::pow(m.cell_m, 3.0)) < 1e-6 * vol + 1e-12);
        // Smooth embedding: non-negative Shepard weights summing to the falloff (<= 1), >= 4 nodes;
        // the weighted node centroid stays within the cell (Shepard is not linear-precise).
        f32 worst_rec = 0.0f, worst_neg = 0.0f, max_sum = 0.0f;
        u32 min_nodes = kSoftEmbedNodes;
        for (usize k = 0; k < m.embed_vertex.size(); ++k) {
            f32 sum = 0.0f;
            u32 used = 0;
            Vec3 rec(0.0f);
            for (u32 c = 0; c < kSoftEmbedNodes; ++c) {
                const f32 w = m.embed_weights[k][c];
                sum += w;
                used += w > 0.0f ? 1u : 0u;
                worst_neg = (std::min)(worst_neg, w);
                rec += w * m.rest[m.embed_nodes[k][c]];
            }
            REQUIRE(sum > 0.0f);
            max_sum = (std::max)(max_sum, sum);
            min_nodes = (std::min)(min_nodes, used);
            worst_rec = (std::max)(worst_rec, glm::length(rec / sum - asset->rig.meshes[0].positions[m.embed_vertex[k]]));
        }
        CHECK(worst_neg >= 0.0f);
        CHECK(max_sum <= 1.0f + 1e-5f);
        CHECK(min_nodes >= 4u);
        CHECK(worst_rec < m.cell_m);
        u32 pinned = 0;
        for (u8 p : m.pinned) pinned += p;
        std::printf("D1BMETRIC lattice region=%s cell_m=%.4f tets=%zu nodes=%zu free=%u pinned=%u edges=%zu embedded=%zu "
                    "core_r_m=%.4f volume_l=%.3f centroid_err_m=%.1e min_nodes=%u build_ms=%.1f\n",
                    m.name.c_str(), m.cell_m, m.tets.size(), m.rest.size(), m.free_nodes, pinned, m.edges.size(),
                    m.embed_vertex.size(), m.core_radius, vol * 1000.0, worst_rec, min_nodes, ms);
    }
    CHECK(parse_soft_tissue_list("all").size() == 4u);
    CHECK(parse_soft_tissue_list(" face, belly ,face").size() == 2u);
    CHECK(parse_soft_tissue_list("").empty());
}

TEST_CASE("Soft tissue: bind pose is a fixed point, a held idle pose settles and sleeps", "[soft][204]") {
    auto asset = android();
    const std::vector<Mat4> bind(asset->crig.joint_count(), Mat4(1.0f));
    std::vector<Mat4> idle;
    flexed_palette(*asset, 0.0f, 0.0f, idle);
    for (const SoftTissueMesh& m : android_regions()) {
        for (int pose = 0; pose < 2; ++pose) {
            const std::vector<Mat4>& palette = pose == 0 ? bind : idle;
            SoftTissueSolver s;
            const Mat4 root = root_matrix({1.0f, 0.0f, 2.0f}, 0.5f);
            s.reset(m, {}, palette, root);
            SoftTissueStepStats st;
            for (int f = 0; f < 180; ++f) st = s.step(1.0f / 60.0f, palette, root);
            f32 worst = 0.0f;
            for (const Vec4& o : s.node_offsets()) worst = (std::max)(worst, glm::length(Vec3(o)));
            if (pose == 0) CHECK(worst < 1e-5f);
            CHECK(st.rms_rel_speed <= 0.01f);
            CHECK(st.sleeping);
            std::printf("D1BMETRIC %s region=%s max_offset_m=%.2e volume_ratio=%.4f lbs_volume_ratio=%.4f\n",
                        pose == 0 ? "bind_rest" : "idle_rest", m.name.c_str(), worst, st.volume_ratio, st.skinned_volume_ratio);
        }
    }
}

TEST_CASE("Soft tissue: XPBD walk / shake / flex / rest scenario, stable and within budget", "[soft][204]") {
    for (u32 subs : {2u, 4u, 8u}) {
        for (const SoftTissueMesh& m : android_regions()) {
            SoftTissueParams p{};
            p.substeps = subs;
            const RunStats r = run_scenario(m, p);
            std::printf("D1BMETRIC xpbd region=%s substeps=%u tets=%zu step_us_mean=%.1f step_us_max=%.1f max_offset_m=%.4f "
                        "walk/shake/flex_offset_m=%.4f/%.4f/%.4f rest_rms_mps=%.5f volume=[%.3f,%.3f] activation_max=%.2f "
                        "explosions=%u inverted=%u lbs_inverted=%u core_contacts=%u penetrating_samples=%u lbs_penetrating=%u "
                        "embedded=%zu sleeping_frames=%u\n",
                        m.name.c_str(), subs, m.tets.size(), r.step_us_mean, r.step_us_max, r.max_offset, r.walk_offset,
                        r.shake_offset, r.flex_offset, r.rest_rms, r.min_volume, r.max_volume, r.max_activation, r.explosions,
                        r.inverted, r.lbs_inverted, r.core_contacts, r.penetrating_vertices, r.lbs_penetrating,
                        m.embed_vertex.size(), r.sleeping_frames);
            CHECK(r.explosions == 0u);
            CHECK(r.rest_rms <= 0.01f);
            if (subs == 4u) CHECK(r.max_offset > 1e-3f); // visible secondary motion
        }
    }
}

TEST_CASE("Soft tissue: muscle activation keeps the bind volume while the fibre shortens", "[soft][204]") {
    auto asset = android();
    const SoftTissueMesh& biceps = android_regions()[1];
    REQUIRE(biceps.name == "biceps_l");
    std::vector<Mat4> palette;
    flexed_palette(*asset, 0.0f, 100.0f, palette);
    CHECK(soft_tissue_auto_activation(biceps, palette) > 0.5f);
    std::vector<Mat4> rest;
    flexed_palette(*asset, 0.0f, 0.0f, rest);
    CHECK(soft_tissue_auto_activation(biceps, rest) < 0.05f);
    std::vector<Vec3> relaxed;
    for (f32 act : {0.0f, 1.0f}) {
        SoftTissueSolver s;
        s.reset(biceps, {}, palette, Mat4(1.0f));
        SoftTissueStepStats st;
        for (int f = 0; f < 180; ++f) st = s.step(1.0f / 60.0f, palette, Mat4(1.0f), act);
        f32 worst = 0.0f, moved = 0.0f;
        for (const Vec4& o : s.node_offsets()) worst = (std::max)(worst, glm::length(Vec3(o)));
        if (act == 0.0f) relaxed.assign(s.positions().begin(), s.positions().end());
        for (usize i = 0; i < relaxed.size(); ++i) moved = (std::max)(moved, glm::length(s.positions()[i] - relaxed[i]));
        std::printf("D1BMETRIC activation a=%.1f flex_deg=100 volume_ratio=%.4f lbs_volume_ratio=%.4f max_offset_m=%.4f "
                    "moved_by_activation_m=%.4f\n", act, st.volume_ratio, st.skinned_volume_ratio, worst, moved);
        // LBS loses ~18 % of the region volume at 100 deg; the volume constraint puts most of it back.
        CHECK(st.volume_ratio > st.skinned_volume_ratio + 0.08f);
        if (act > 0.0f) CHECK(moved > 2e-3f);
    }
}


TEST_CASE("Soft tissue: GPU embedding after skinning matches the CPU reference", "[soft][204][gpu]") {
    auto dev = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!dev) SKIP("Headless Vulkan unavailable: " << dev.error().message);
    auto& device = **dev;
    auto asset = android();
    const SkinnedMeshData& mesh = asset->rig.meshes[0];
    const auto& regions = android_regions();
    render::CharacterSkinning skin;
    REQUIRE(skin.initialize(device).has_value());
    auto mesh_id = skin.add_mesh({.positions = mesh.positions, .normals = mesh.normals, .joints = mesh.joints,
                                  .weights = mesh.weights, .indices = mesh.indices},
                                 asset->crig.joint_count());
    REQUIRE(mesh_id.has_value());
    auto soft = skin.add_instance(*mesh_id);
    auto plain = skin.add_instance(*mesh_id);
    REQUIRE((soft.has_value() && plain.has_value()));
    // Concatenated embedding of the four regions (node offsets back to back).
    std::vector<render::CharacterSoftEmbed> embed;
    u32 base = 0;
    for (const SoftTissueMesh& m : regions) {
        for (usize k = 0; k < m.embed_vertex.size(); ++k) {
            render::CharacterSoftEmbed e{.vertex = m.embed_vertex[k], .weights = m.embed_weights[k]};
            for (u32 c = 0; c < kSoftEmbedNodes; ++c) e.nodes[c] = m.embed_nodes[k][c] + base;
            embed.push_back(e);
        }
        base += static_cast<u32>(m.rest.size());
    }
    REQUIRE(skin.set_soft_embedding(*soft, embed, base).has_value());
    CharacterAnimator anim(asset);
    std::vector<SoftTissueSolver> solvers(regions.size());
    const GroundProbe probe = flat_probe();
    f32 worst = 0.0f, worst_plain = 0.0f, max_off = 0.0f;
    for (u32 f = 0; f < 20; ++f) {
        const Mat4 root = root_matrix({0.0f, 0.0f, 0.02f * static_cast<f32>(f)}, 0.0f);
        anim.update(1.0f / 60.0f, {.speed_mps = 1.2f}, root, probe);
        std::vector<Vec4> offsets;
        for (usize r = 0; r < regions.size(); ++r) {
            if (f == 0) solvers[r].reset(regions[r], {}, anim.palette(), root);
            (void)solvers[r].step(1.0f / 60.0f, anim.palette(), root);
            offsets.insert(offsets.end(), solvers[r].node_offsets().begin(), solvers[r].node_offsets().end());
        }
        REQUIRE(skin.set_palette(*soft, anim.palette()).has_value());
        REQUIRE(skin.set_palette(*plain, anim.palette()).has_value());
        REQUIRE(skin.set_soft_offsets(*soft, offsets).has_value());
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        REQUIRE(skin.record(**cmd).has_value());
        (*cmd)->end();
        REQUIRE(device.submit(**cmd).has_value());
        CHECK(skin.stats().soft_dispatches_last_record == 1u);
        auto gpu = skin.read_positions(*soft);
        auto gpu_plain = skin.read_positions(*plain);
        REQUIRE((gpu.has_value() && gpu_plain.has_value()));
        std::vector<Vec3> cpu;
        REQUIRE(skin_vertices_lbs(anim.palette(), mesh, cpu).has_value());
        for (usize i = 0; i < cpu.size(); ++i) worst_plain = (std::max)(worst_plain, glm::length((*gpu_plain)[i] - cpu[i]));
        const std::vector<Vec3> lbs = cpu;
        usize off_base = 0;
        for (usize r = 0; r < regions.size(); ++r) {
            apply_soft_offsets(regions[r], std::span<const Vec4>(offsets).subspan(off_base, regions[r].rest.size()), cpu);
            off_base += regions[r].rest.size();
        }
        for (usize i = 0; i < cpu.size(); ++i) {
            worst = (std::max)(worst, glm::length((*gpu)[i] - cpu[i]));
            max_off = (std::max)(max_off, glm::length(cpu[i] - lbs[i]));
        }
    }
    std::printf("D1BMETRIC gpu_embed entries=%zu nodes=%u max_err_m=%.2e plain_err_m=%.2e max_vertex_offset_m=%.4f\n",
                embed.size(), base, worst, worst_plain, max_off);
    CHECK(worst < 1e-4f);
    CHECK(worst_plain < 1e-4f);
    CHECK(max_off > 1e-4f);
    // Offsets without this frame's skinning are dropped (never accumulate on last frame's vertices).
    std::vector<Vec4> zeros(base, Vec4(0.0f));
    REQUIRE(skin.set_soft_offsets(*soft, zeros).has_value());
    auto cmd = device.create_command_list();
    REQUIRE(cmd.has_value());
    (*cmd)->begin();
    REQUIRE(skin.record(**cmd).has_value());
    (*cmd)->end();
    REQUIRE(device.submit(**cmd).has_value());
    CHECK(skin.stats().soft_dispatches_last_record == 0u);
    CHECK(device.validation_error_count() == 0u);
    skin.destroy();
}
