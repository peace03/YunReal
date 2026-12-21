// Item 212 (Phase E2): two-layer skirt on the D1-a android, XPBD garment vs the ThreadFit port, same
// input. Scenarios: walk with a turn, 18 m/s side wind, sudden stop from 3 m/s, live cut of the shell.
// Metric lines start with E2METRIC (docs/experiments/phase_e2/LOG.md). The full bench is hidden
// ("[.][garment-bench]", run in Release); a short smoke test stays in the default suite.
// YR_E2_SHOTS=<dir>: writes comparison frames (garment_shots.hpp, PPM).

#include "garment_shots.hpp"

#include "yunreal/animation/character_animator.hpp"
#include "yunreal/animation/garment.hpp"

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>

using namespace yr;
using namespace yr::animation;

namespace {

std::shared_ptr<const CharacterAsset> android() {
    static std::shared_ptr<const CharacterAsset> a = [] {
        auto r = load_character_asset(std::string(YR_SAMPLES_DIR) + "/skyline42/characters/skyline_android.character.json");
        REQUIRE(r.has_value());
        return *r;
    }();
    return a;
}

const GarmentDesc& skirt() {
    static const GarmentDesc d = [] {
        auto a = android();
        SkirtParams sp;
        if (const char* leg = std::getenv("YR_E2_LEG")) sp.leg_follow = static_cast<f32>(std::atof(leg));
        auto g = build_skirt_garment(a->crig, a->rig.meshes.front(), sp);
        REQUIRE(g.has_value());
        if (const char* xd = std::getenv("YR_E2_XPBD_DAMPING")) g->xpbd_damping = static_cast<f32>(std::atof(xd));
        return *g;
    }();
    return d;
}

struct Drive {
    AnimatorInput in{};
    f32 speed = 0.0f;   ///< root speed along its facing (m/s)
    f32 yaw_rate = 0.0f; ///< rad/s
    Vec3 wind{0.0f};
};

struct Scenario {
    const char* name;
    f32 seconds;
    std::function<Drive(f32)> drive;
    f32 cut_at = -1.0f;
};

struct Run {
    std::vector<f64> ms, ms_before_cut, ms_after_cut, fix_ms;
    f64 pen_raw_sum = 0.0, pen_fix_sum = 0.0;
    f32 pen_raw_max = 0.0f, pen_fix_max = 0.0f;
    u32 frames = 0, inversions = 0, inversions_fixed = 0, explosions = 0, nodes_in_body = 0;
    f32 depth_max = 0.0f;
    std::vector<f32> stretch;
    f32 stretch_max = 0.0f;
    f64 rest_sq = 0.0;
    u32 rest_n = 0;
    std::vector<f32> opening; ///< shell hem: distance between the columns next to the cut
};

f32 pct(std::vector<f32> v, f64 p) {
    if (v.empty()) return 0.0f;
    std::sort(v.begin(), v.end());
    return v[static_cast<usize>(p * static_cast<f64>(v.size() - 1))];
}
f64 pct(std::vector<f64> v, f64 p) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    return v[static_cast<usize>(p * static_cast<f64>(v.size() - 1))];
}

void shot(const char* tag, const CharacterAnimator& anim, const Mat4& root, std::span<GarmentSolver* const> solvers) {
    const char* dir = std::getenv("YR_E2_SHOTS");
    if (!dir) return;
    const auto a = android();
    std::vector<Vec3> body;
    REQUIRE(skin_vertices_lbs(anim.palette(), a->rig.meshes.front(), body));
    const Vec3 at = Vec3(root * Vec4(0.0f, 0.75f, 0.0f, 1.0f));
    for (usize si = 0; si < solvers.size() && si < 2; ++si) {
        GarmentSolver* s = solvers[si];
        for (const auto& [view, eye_local] : {std::pair{"front", Vec3(0.9f, 1.1f, 2.6f)}, std::pair{"side", Vec3(2.7f, 1.0f, 0.4f)}}) {
            e2shots::Image img(640, 720, Vec3(root * Vec4(eye_local, 1.0f)), at);
            img.mesh(body, a->rig.meshes.front().indices, Vec3(0.62f, 0.64f, 0.68f), root);
            const Vec3 colors[2] = {Vec3(0.25f, 0.45f, 0.85f), Vec3(0.92f, 0.55f, 0.22f)};
            for (u32 l = 0; l < skirt().layers.size(); ++l) {
                GarmentDisplay d;
                build_garment_display(skirt().layers[l], s->nodes(l), d);
                img.mesh(d.positions, d.indices, colors[l], root);
            }
            REQUIRE(img.write(std::string(dir) + "/e2_" + tag + "_" + view + "_" + s->name() + ".ppm"));
        }
    }
}

/// Steps every solver on the same animator output; returns one Run per solver.
std::vector<Run> simulate(const Scenario& sc, std::span<GarmentSolver* const> solvers, std::span<const bool> cut,
                          std::span<const f32> shot_times = {}, std::vector<f32>* guide_stretch = nullptr) {
    auto a = android();
    const GarmentDesc& g = skirt();
    CharacterAnimator anim(a);
    std::vector<Run> runs(solvers.size());
    constexpr f32 dt = 1.0f / 60.0f;
    Vec3 pos(0.0f);
    f32 yaw = 0.0f;
    std::vector<GarmentCapsule> caps;
    std::vector<GarmentDisplay> disp(g.layers.size()), fixed(g.layers.size());
    std::vector<std::vector<Vec3>> skinned(g.layers.size());
    const u32 frames = static_cast<u32>(sc.seconds / dt);
    bool first = true;
    for (u32 f = 0; f < frames; ++f) {
        const f32 t = static_cast<f32>(f) * dt;
        const Drive dr = sc.drive(t);
        yaw += dr.yaw_rate * dt;
        pos += Vec3(std::sin(yaw), 0.0f, std::cos(yaw)) * (dr.speed * dt);
        const Mat4 root = glm::rotate(glm::translate(Mat4(1.0f), pos), yaw, Vec3(0.0f, 1.0f, 0.0f));
        AnimatorInput in = dr.in;
        in.facing_yaw = in.travel_yaw = yaw;
        anim.update(dt, in, root, {});
        const GarmentFrame frame{anim.palette(), anim.model(), root, dr.wind, dt};
        pose_garment_capsules(g, anim.model(), caps);
        for (u32 l = 0; l < g.layers.size(); ++l) {
            skinned[l].resize(g.layers[l].bind.size());
            skin_garment_layer(g.layers[l], anim.palette(), skinned[l]);
        }
        if (guide_stretch && t >= 0.5f) {
            const std::span<const Vec3> gn[2] = {skinned[0], skinned[1]};
            const GarmentQuality gq = measure_garment(g, {}, gn, caps);
            guide_stretch->push_back(pct(gq.stretch, 0.99));
            guide_stretch->push_back(-gq.max_stretch); // negative entries: per-frame max
        }
        const bool cut_now = sc.cut_at >= 0.0f && std::abs(t - sc.cut_at) < 0.5f * dt;
        for (usize s = 0; s < solvers.size(); ++s) {
            GarmentSolver& solver = *solvers[s];
            Run& r = runs[s];
            if (first) solver.reset(frame);
            if (cut_now && cut[s]) {
                const f32 R = static_cast<f32>(g.layers[1].rows);
                REQUIRE(solver.cut(1, Vec2(R * 0.5f - 0.5f, 0.5f), Vec2(R + 0.5f, 0.5f)) > 0);
            }
            const GarmentStepStats st = solver.step(frame);
            r.ms.push_back(st.ms);
            if (sc.cut_at >= 0.0f && t >= sc.cut_at - 1.0f && t < sc.cut_at) r.ms_before_cut.push_back(st.ms);
            if (sc.cut_at >= 0.0f && t >= sc.cut_at && t < sc.cut_at + 1.0f) r.ms_after_cut.push_back(st.ms);
            bool exploded = st.non_finite;
            std::vector<std::span<const Vec3>> nodes;
            for (u32 l = 0; l < g.layers.size(); ++l) {
                nodes.push_back(solver.nodes(l));
                for (usize i = 0; i < nodes[l].size(); ++i) exploded |= glm::length(nodes[l][i] - skinned[l][i]) > 1.0f;
                build_garment_display(g.layers[l], nodes[l], disp[l]);
            }
            // Display fix-up (capsules, then layer order, inner first); its cost is part of the frame.
            const auto tf0 = std::chrono::steady_clock::now();
            for (u32 l = 0; l < g.layers.size(); ++l) {
                fixed[l] = disp[l];
                push_out_of_capsules(fixed[l].positions, caps, g.material.free_gap_m);
                update_display_normals(g.layers[l], fixed[l]);
                if (g.layers[l].inner >= 0) {
                    push_out_of_layer(fixed[l].positions, fixed[static_cast<usize>(g.layers[l].inner)], g.thickness_m);
                    update_display_normals(g.layers[l], fixed[l]);
                }
            }
            r.fix_ms.push_back(std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - tf0).count());
            r.explosions += exploded ? 1u : 0u;
            if (t < 0.5f) continue; // settle from the bind snap
            const GarmentQuality q = measure_garment(g, disp, nodes, caps);
            const GarmentQuality qf = measure_garment(g, fixed, nodes, caps);
            const f32 raw = static_cast<f32>(q.in_body + q.in_inner) / static_cast<f32>(q.vertices);
            const f32 fix = static_cast<f32>(qf.in_body + qf.in_inner) / static_cast<f32>(qf.vertices);
            r.pen_raw_sum += raw;
            r.pen_fix_sum += fix;
            r.pen_raw_max = std::max(r.pen_raw_max, raw);
            r.pen_fix_max = std::max(r.pen_fix_max, fix);
            r.inversions += q.in_inner;
            r.inversions_fixed += qf.in_inner;
            r.nodes_in_body += q.nodes_in_body;
            r.depth_max = std::max(r.depth_max, q.max_depth_m);
            r.stretch_max = std::max(r.stretch_max, q.max_stretch);
            r.stretch.push_back(pct(q.stretch, 0.99));
            ++r.frames;
            if (t >= sc.seconds - 0.5f) {
                for (u32 l = 0; l < g.layers.size(); ++l) {
                    const auto v = solver.velocities(l);
                    for (usize i = 0; i < v.size(); ++i) {
                        if (g.layers[l].pin[i] <= 0.0f) continue;
                        r.rest_sq += glm::dot(v[i], v[i]);
                        ++r.rest_n;
                    }
                }
            }
            const auto shell = solver.nodes(1);
            const u32 C = g.layers[1].cols, Rr = g.layers[1].rows;
            r.opening.push_back(glm::length(shell[(Rr - 1) * C + 1] - shell[(Rr - 1) * C + 0]));
        }
        for (const f32 st : shot_times) {
            if (std::abs(t - st) < 0.5f * dt) {
                char tag[64];
                std::snprintf(tag, sizeof(tag), "%s_t%.1f", sc.name, st);
                shot(tag, anim, root, solvers);
            }
        }
        first = false;
    }
    return runs;
}

void report(const char* scenario, const char* solver, const Run& r) {
    std::printf("E2METRIC garment scenario=%s solver=%s frames=%u ms_p50=%.4f ms_p99=%.4f ms_max=%.4f "
                "pen_raw_mean=%.5f pen_raw_max=%.5f pen_fix_mean=%.5f pen_fix_max=%.5f nodes_in_body=%u depth_max_m=%.4f "
                "inversions=%u inversions_fixed=%u stretch_max=%.4f stretch_p99_p50=%.4f stretch_p99_max=%.4f explosions=%u "
                "rest_rms_mps=%.5f fixup_ms_p50=%.4f fixup_ms_p99=%.4f\n",
                scenario, solver, r.frames, pct(r.ms, 0.5), pct(r.ms, 0.99), pct(r.ms, 1.0),
                r.frames ? r.pen_raw_sum / r.frames : 0.0, r.pen_raw_max, r.frames ? r.pen_fix_sum / r.frames : 0.0,
                r.pen_fix_max, r.nodes_in_body, r.depth_max, r.inversions, r.inversions_fixed, r.stretch_max,
                pct(r.stretch, 0.5), pct(r.stretch, 1.0), r.explosions,
                r.rest_n ? std::sqrt(r.rest_sq / r.rest_n) : 0.0, pct(r.fix_ms, 0.5), pct(r.fix_ms, 0.99));
}

const std::vector<Scenario>& scenarios() {
    static const std::vector<Scenario> s = {
        {"walk", 6.0f,
         [](f32 t) {
             Drive d;
             d.speed = t < 1.0f ? 0.0f : 1.4f;
             d.yaw_rate = t > 3.0f && t < 4.0f ? 0.8f : 0.0f;
             d.in.speed_mps = d.speed;
             return d;
         }},
        {"wind18", 5.0f,
         [](f32 t) {
             Drive d;
             d.wind = t > 1.0f ? Vec3(18.0f, 0.0f, 0.0f) : Vec3(0.0f);
             d.speed = t > 4.0f ? 1.4f : 0.0f;
             d.in.speed_mps = d.speed;
             return d;
         }},
        {"stop", 6.0f,
         [](f32 t) {
             Drive d;
             d.speed = t > 0.5f && t < 2.5f ? 3.0f : 0.0f;
             d.in.speed_mps = d.speed;
             return d;
         }},
        {"cut", 5.0f,
         [](f32 t) {
             Drive d;
             d.speed = t > 0.5f ? 1.4f : 0.0f;
             d.in.speed_mps = d.speed;
             d.wind = Vec3(5.0f, 0.0f, -4.0f);
             return d;
         },
         2.0f},
    };
    return s;
}

} // namespace

TEST_CASE("Garment: skirt builds and both solvers stay finite for one second", "[garment][212]") {
    const GarmentDesc& g = skirt();
    REQUIRE(g.layers.size() == 2);
    REQUIRE(g.layers[0].bind.size() + g.layers[1].bind.size() == 400);
    auto x = make_xpbd_garment(g);
    auto t = make_threadfit_garment(g);
    GarmentSolver* s[2] = {x.get(), t.get()};
    const bool cut[2] = {false, false};
    const Scenario walk{"smoke", 1.0f, scenarios()[0].drive};
    const auto runs = simulate(walk, s, cut);
    for (const Run& r : runs) CHECK(r.explosions == 0);
}

GarmentDesc with_passes(u32 passes) {
    GarmentDesc d = skirt();
    d.threadfit_passes = passes;
    return d;
}

TEST_CASE("Garment bench: XPBD vs ThreadFit port on the android", "[.][garment-bench][212]") {
    const GarmentDesc& g = skirt();
    std::printf("E2METRIC garment_desc nodes=%zu capsules=%zu links=%u", g.layers[0].bind.size() + g.layers[1].bind.size(),
                g.capsules.size(), make_xpbd_garment(g)->link_count());
    for (const auto& c : g.capsules) std::printf(" r=%.3f/%.3f", c.radius_a, c.radius_b);
    std::printf("\n");
    const char* labels[3] = {"xpbd", "threadfit", "threadfit_p2"};
    for (const Scenario& sc : scenarios()) {
        const bool is_cut = sc.cut_at >= 0.0f;
        std::vector<std::unique_ptr<GarmentSolver>> own;
        for (u32 rep = 0; rep < (is_cut ? 2u : 1u); ++rep) {
            own.push_back(make_xpbd_garment(g));
            own.push_back(make_threadfit_garment(g));
            own.push_back(make_threadfit_garment(with_passes(2)));
        }
        std::vector<GarmentSolver*> s;
        bool flags[6] = {};
        for (usize i = 0; i < own.size(); ++i) {
            s.push_back(own[i].get());
            flags[i] = is_cut && i < 3;
        }
        std::vector<f32> shots;
        if (std::string(sc.name) == "walk") shots = {2.0f, 3.6f};
        if (std::string(sc.name) == "wind18") shots = {2.5f};
        if (is_cut) shots = {3.0f};
        std::vector<f32> guide;
        const auto runs = simulate(sc, s, std::span<const bool>(flags, s.size()), shots, &guide);
        std::vector<f32> gp99, gmax;
        for (const f32 v : guide) (v >= 0.0f ? gp99 : gmax).push_back(std::abs(v));
        std::printf("E2METRIC garment_guide scenario=%s stretch_p99_p50=%.4f stretch_p99_max=%.4f stretch_max=%.4f\n", sc.name,
                    pct(gp99, 0.5), pct(gp99, 1.0), pct(gmax, 1.0));
        for (usize k = 0; k < 3; ++k) report(sc.name, labels[k], runs[k]);
        if (is_cut) {
            const u32 cut_frame = static_cast<u32>((sc.cut_at - 0.5f) * 60.0f + 0.5f);
            for (usize k = 0; k < 3; ++k) {
                i32 react = -1;
                f32 open_1s = 0.0f;
                for (usize f = cut_frame; f < runs[k].opening.size(); ++f) {
                    const f32 dlt = runs[k].opening[f] - runs[k + 3].opening[f];
                    if (react < 0 && std::abs(dlt) > 0.001f) react = static_cast<i32>(f - cut_frame);
                    if (f == cut_frame + 60) open_1s = dlt;
                }
                std::printf("E2METRIC garment_cut solver=%s reaction_frames=%d opening_after_1s_m=%.4f ms_before_p50=%.4f "
                            "ms_after_p50=%.4f cost_change=%.3f\n",
                            labels[k], react, open_1s, pct(runs[k].ms_before_cut, 0.5), pct(runs[k].ms_after_cut, 0.5),
                            pct(runs[k].ms_after_cut, 0.5) / std::max(1e-9, pct(runs[k].ms_before_cut, 0.5)) - 1.0);
            }
        }
    }
    // Cost alone: one solver per run (no other solver's cache traffic), all scenarios, 3 runs.
    for (u32 k = 0; k < 3; ++k) {
        std::vector<f64> p50, p99, pmax;
        for (u32 rep = 0; rep < 3; ++rep) {
            std::vector<f64> ms;
            for (const Scenario& sc : scenarios()) {
                auto solver = k == 0 ? make_xpbd_garment(g) : make_threadfit_garment(with_passes(k == 1 ? 8u : 2u));
                GarmentSolver* one[1] = {solver.get()};
                const bool no[1] = {false};
                const auto r = simulate(sc, one, no);
                ms.insert(ms.end(), r[0].ms.begin(), r[0].ms.end());
            }
            p50.push_back(pct(ms, 0.5));
            p99.push_back(pct(ms, 0.99));
            pmax.push_back(pct(ms, 1.0));
        }
        std::printf("E2METRIC garment_cost solver=%s runs=3 ms_p50=%.4f ms_p99=%.4f ms_max=%.4f (median of runs; p50 range %.4f..%.4f)\n",
                    labels[k], pct(p50, 0.5), pct(p99, 0.5), pct(pmax, 0.5), pct(p50, 0.0), pct(p50, 1.0));
    }
}
