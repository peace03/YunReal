// Item 204 (Phase D1-b) experiment: NeDO learned optimizer (Vulkan port) vs the XPBD soft tissue
// solver on the same regions and motion. The public NeDO weights are never in the repository:
// YR_NEDO_WEIGHTS = folder of nedo_weights.bin (docs/experiments/phase_d1b/tools/nedo_extract.py) and
// optionally torch_check.json (tools/nedo_torch_check.py). Without it the cases pass empty.
// Metric lines start with D1BMETRIC nedo (docs/experiments/phase_d1b/LOG.md).

#include "nedo_reference.hpp"
#include "soft_tissue_scenes.hpp"

#include "yunreal/rhi/rhi_device.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>

using namespace soft_test;

namespace {

std::optional<std::string> nedo_dir() {
    const char* d = std::getenv("YR_NEDO_WEIGHTS");
    if (!d || !*d) return std::nullopt;
    return std::string(d);
}

std::vector<f32> load_weights(const std::string& dir) {
    std::ifstream f(dir + "/nedo_weights.bin", std::ios::binary);
    REQUIRE(f.good());
    std::vector<f32> w(render::kNedoWeightCount);
    f.read(reinterpret_cast<char*>(w.data()), static_cast<std::streamsize>(w.size() * sizeof(f32)));
    REQUIRE(f.gcount() == static_cast<std::streamsize>(w.size() * sizeof(f32)));
    return w;
}

struct TorchCheck {
    u32 n = 0;
    std::vector<std::array<u32, 2>> edges;
    std::vector<int> pinned;
    std::vector<f32> gradient, last_gradient, last_update, log_scale, expect_update, expect_log_scale;
    std::string torch;
};

// Same material for every region: soft tissue E = 6 kPa, nu = 0.45, stable Neo-Hookean Lame shift.
render::NedoParams nedo_params(u32 iterations) {
    constexpr f32 E = 6000.0f, nu = 0.45f;
    const f32 mu = E / (2.0f * (1.0f + nu)), lam = E * nu / ((1.0f + nu) * (1.0f - 2.0f * nu));
    const f32 w = 6.2831853f * SoftTissueParams{}.goal_hz;
    return {.iterations = iterations, .dt = Scenario::kDt, .damping = SoftTissueParams{}.damping, .goal_w2 = w * w,
            .core_k = 1e4f, .mu = mu, .lambda = lam + mu};
}

render::NedoRegionDesc region_desc(const SoftTissueMesh& m) {
    return {.rest = m.rest, .tets = m.tets, .edges = m.edges, .pinned = m.pinned, .mass = m.mass};
}

/// Per-step NeDO inputs of one region, built like the XPBD rest state (skinned shape, fibre
/// shortened by the activation, region volume restored toward the bind volume).
struct FrameData {
    std::vector<Vec3> targets, prev, tvel;
    std::vector<std::array<Vec3, 3>> dm;
    std::vector<Vec2> vol;
    Vec3 ca{0.0f}, cb{0.0f};
    f32 cr = 0.0f;
    glm::mat3 rot{1.0f};

    void build(const SoftTissueMesh& m, std::span<const Mat4> palette, const Mat4& root, bool first) {
        const usize n = m.rest.size();
        targets.resize(n);
        for (usize i = 0; i < n; ++i) targets[i] = Vec3(root * Vec4(skin_point(palette, m.node_joints[i], m.node_weights[i], m.rest[i]), 1.0f));
        if (first) prev = targets;
        tvel.resize(n);
        for (usize i = 0; i < n; ++i) tvel[i] = (targets[i] - prev[i]) / Scenario::kDt;
        prev = targets;
        rot = glm::mat3(root);
        const f32 a = soft_tissue_auto_activation(m, palette);
        Vec3 fibre = rot * glm::mat3(palette[m.core_joint]) * m.fibre;
        fibre = glm::length(fibre) > 1e-6f ? glm::normalize(fibre) : Vec3(0.0f, 1.0f, 0.0f);
        const f32 s = 1.0f - m.contraction * a;
        f32 skin_total = 0.0f, bind_total = 0.0f;
        for (usize t = 0; t < m.tets.size(); ++t) {
            const auto& tt = m.tets[t];
            const Vec3 x0 = targets[tt[0]];
            skin_total += glm::dot(targets[tt[1]] - x0, glm::cross(targets[tt[2]] - x0, targets[tt[3]] - x0)) / 6.0f;
            bind_total += m.tet_volume[t];
        }
        const f32 vol_scale = skin_total > 0.0f ? bind_total / skin_total : 1.0f;
        dm.resize(m.tets.size());
        vol.resize(m.tets.size());
        for (usize t = 0; t < m.tets.size(); ++t) {
            const auto& tt = m.tets[t];
            std::array<Vec3, 4> X{};
            for (int k = 0; k < 4; ++k) {
                const Vec3 p = targets[tt[static_cast<usize>(k)]];
                X[static_cast<usize>(k)] = p - (1.0f - s) * glm::dot(p, fibre) * fibre;
            }
            glm::mat3 D(X[1] - X[0], X[2] - X[0], X[3] - X[0]);
            f32 det = glm::determinant(D);
            if (std::abs(det) < 1e-12f) { // degenerate skinned tet: bind shape
                D = glm::mat3(m.rest[tt[1]] - m.rest[tt[0]], m.rest[tt[2]] - m.rest[tt[0]], m.rest[tt[3]] - m.rest[tt[0]]);
                det = glm::determinant(D);
            }
            const glm::mat3 inv = glm::inverse(D);
            dm[t] = {inv[0], inv[1], inv[2]};
            vol[t] = {std::abs(det) / 6.0f, vol_scale / s};
        }
        ca = Vec3(root * (palette[m.core_joint] * Vec4(m.core_a, 1.0f)));
        cb = Vec3(root * (palette[m.core_end_joint] * Vec4(m.core_b, 1.0f)));
        cr = m.core_radius;
    }
    render::NedoRegionFrame view() const {
        return {.targets = targets, .target_velocity = tvel, .dm_inv_columns = dm, .volume = vol, .core_a = ca, .core_b = cb,
                .core_radius = cr};
    }
};

f32 percentile(std::vector<f64> v, f64 q) {
    if (v.empty()) return 0.0f;
    std::sort(v.begin(), v.end());
    return static_cast<f32>(v[static_cast<usize>(std::min<f64>(q * static_cast<f64>(v.size() - 1), static_cast<f64>(v.size() - 1)))]);
}

struct SideStats { // one solver over the four regions
    std::vector<f64> ms;
    f32 max_offset = 0.0f, rest_rms = 0.0f;
    u32 explosions = 0, inverted = 0, penetrating = 0, lbs_penetrating = 0, lbs_inverted = 0;
};

u32 inverted_of(const SoftTissueMesh& m, std::span<const Vec3> x) {
    u32 c = 0;
    for (const auto& t : m.tets) c += glm::dot(x[t[1]] - x[t[0]], glm::cross(x[t[2]] - x[t[0]], x[t[3]] - x[t[0]])) <= 0.0f ? 1u : 0u;
    return c;
}

void print_side(const char* name, u32 param, const SideStats& s, const char* extra) {
    std::printf("D1BMETRIC nedo_compare solver=%s param=%u ms_p50=%.4f ms_p99=%.4f ms_max=%.4f max_offset_m=%.4f rest_rms_mps=%.5f "
                "explosions=%u inverted=%u lbs_inverted=%u penetrating_samples=%u lbs_penetrating=%u %s\n",
                name, param, percentile(s.ms, 0.5), percentile(s.ms, 0.99), percentile(s.ms, 1.0), s.max_offset, s.rest_rms,
                s.explosions, s.inverted, s.lbs_inverted, s.penetrating, s.lbs_penetrating, extra);
}

} // namespace

template <>
struct glz::meta<TorchCheck> {
    using T = TorchCheck;
    static constexpr auto value = glz::object("n", &T::n, "edges", &T::edges, "pinned", &T::pinned, "gradient", &T::gradient,
                                              "last_gradient", &T::last_gradient, "last_update", &T::last_update, "log_scale",
                                              &T::log_scale, "expect_update", &T::expect_update, "expect_log_scale",
                                              &T::expect_log_scale, "torch", &T::torch);
};

TEST_CASE("NeDO: CPU reference network matches upstream torch on a random graph", "[soft][204][d1b-nedo]") {
    const auto dir = nedo_dir();
    if (!dir) {
        SUCCEED("YR_NEDO_WEIGHTS not set");
        return;
    }
    std::ifstream f(*dir + "/torch_check.json");
    if (!f.good()) {
        SUCCEED("torch_check.json missing");
        return;
    }
    const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    TorchCheck tc;
    REQUIRE_FALSE(glz::read_json(tc, text));
    const std::vector<f32> w = load_weights(*dir);
    const nedo_ref::Net net{.w = w};
    std::vector<std::vector<u32>> nbr(tc.n);
    for (const auto& e : tc.edges) {
        nbr[e[0]].push_back(e[1]);
        nbr[e[1]].push_back(e[0]);
    }
    for (u32 i = 0; i < tc.n; ++i) nbr[i].push_back(i);
    std::vector<u8> pinned(tc.n);
    std::vector<Vec3> raw(tc.n), lg(tc.n), lu(tc.n);
    for (u32 i = 0; i < tc.n; ++i) {
        pinned[i] = static_cast<u8>(tc.pinned[i]);
        for (int c = 0; c < 3; ++c) {
            raw[i][c] = pinned[i] ? 0.0f : tc.gradient[i * 3 + static_cast<u32>(c)];
            lg[i][c] = tc.last_gradient[i * 3 + static_cast<u32>(c)];
            lu[i][c] = tc.last_update[i * 3 + static_cast<u32>(c)];
        }
    }
    const Vec3 ls(tc.log_scale[0], tc.log_scale[1], tc.log_scale[2]);
    std::vector<f32> feat, dir_out;
    std::array<f32, 3> ctrl{};
    nedo_ref::features(raw, lg, lu, pinned, ls, feat);
    net.forward(feat, nbr, dir_out, ctrl);
    f32 worst_ls = 0.0f, worst = 0.0f, peak = 0.0f;
    for (int c = 0; c < 3; ++c) {
        const f32 l = (std::max)(ls[c] + ctrl[static_cast<usize>(c)], -20.0f);
        worst_ls = (std::max)(worst_ls, std::abs(l - tc.expect_log_scale[static_cast<usize>(c)]));
        for (u32 i = 0; i < tc.n; ++i) {
            const f32 u = std::exp(l) * dir_out[i * 3 + static_cast<u32>(c)];
            worst = (std::max)(worst, std::abs(u - tc.expect_update[i * 3 + static_cast<u32>(c)]));
            peak = (std::max)(peak, std::abs(tc.expect_update[i * 3 + static_cast<u32>(c)]));
        }
    }
    std::printf("D1BMETRIC nedo_torch_check torch=%s nodes=%u log_scale_err=%.2e update_err=%.2e update_peak=%.2e\n", tc.torch.c_str(),
                tc.n, worst_ls, worst, peak);
    CHECK(worst_ls < 1e-4f);
    CHECK(worst < 1e-4f * peak + 1e-9f);
}

TEST_CASE("NeDO: Vulkan port matches the CPU reference step", "[soft][204][d1b-nedo][gpu]") {
    const auto dir = nedo_dir();
    if (!dir) {
        SUCCEED("YR_NEDO_WEIGHTS not set");
        return;
    }
    auto dev = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!dev) {
        SUCCEED("Headless Vulkan unavailable");
        return;
    }
    auto& device = **dev;
    const std::vector<f32> w = load_weights(*dir);
    const nedo_ref::Net net{.w = w};
    const auto& regions = android_regions();
    render::NedoSolver gpu;
    REQUIRE(gpu.initialize(device, w).has_value());
    std::vector<nedo_ref::Region> cpu, twin; // twin: targets nudged by 1 um (float sensitivity of the optimizer)
    for (const SoftTissueMesh& m : regions) {
        REQUIRE(gpu.add_region(region_desc(m)).has_value());
        cpu.emplace_back(region_desc(m));
        twin.emplace_back(region_desc(m));
    }
    REQUIRE(gpu.finalize().has_value());
    Scenario sc;
    std::vector<Mat4> palette;
    Mat4 root(1.0f);
    std::vector<FrameData> fd(regions.size());
    const render::NedoParams p = nedo_params(15);
    for (u32 f = 0; f < 8; ++f) {
        sc.frame(f, palette, root);
        for (usize r = 0; r < regions.size(); ++r) {
            fd[r].build(regions[r], palette, root, f == 0);
            REQUIRE(gpu.set_frame(static_cast<u32>(r), fd[r].view(), f == 0).has_value());
            cpu[r].set_frame(fd[r].view(), f == 0);
            cpu[r].step(net, p);
            FrameData nudged = fd[r];
            for (Vec3& t : nudged.targets) t += Vec3(1e-6f, -1e-6f, 1e-6f);
            twin[r].set_frame(nudged.view(), f == 0);
            twin[r].step(net, p);
        }
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        REQUIRE(gpu.record(**cmd, p).has_value());
        (*cmd)->end();
        REQUIRE(device.submit(**cmd).has_value());
        f32 worst = 0.0f, moved = 0.0f, twin_err = 0.0f;
        for (usize r = 0; r < regions.size(); ++r) {
            auto x = gpu.read_positions(static_cast<u32>(r));
            REQUIRE(x.has_value());
            for (usize i = 0; i < x->size(); ++i) {
                worst = (std::max)(worst, glm::length((*x)[i] - cpu[r].x[i]));
                moved = (std::max)(moved, glm::length(cpu[r].x[i] - fd[r].targets[i]));
                twin_err = (std::max)(twin_err, glm::length(twin[r].x[i] - cpu[r].x[i]));
            }
        }
        std::printf("D1BMETRIC nedo_gpu_vs_cpu frame=%u max_err_m=%.2e cpu_twin_1um_err_m=%.2e cpu_max_offset_m=%.4f\n", f, worst, twin_err, moved);
        // First step from rest: exact port. Later steps: the learned optimizer amplifies float noise
        // (a 1 um nudge of the targets grows to mm), so the port must stay within that envelope.
        if (f == 0) CHECK(worst < 1e-5f);
        CHECK(worst < 1e-4f + 3.0f * twin_err);
    }
    gpu.destroy();
}

TEST_CASE("NeDO vs XPBD: walk / shake / flex / rest scenario cost and penetration", "[soft][204][d1b-nedo][gpu]") {
    const auto dir = nedo_dir();
    if (!dir) {
        SUCCEED("YR_NEDO_WEIGHTS not set");
        return;
    }
    auto dev = rhi::create_rhi_device({.headless = true, .enable_validation = false});
    if (!dev) {
        SUCCEED("Headless Vulkan unavailable");
        return;
    }
    auto& device = **dev;
    const std::vector<f32> w = load_weights(*dir);
    const auto& regions = android_regions();
    const usize rc = regions.size();
    for (u32 iters : {5u, 10u, 15u}) {
        render::NedoSolver gpu;
        REQUIRE(gpu.initialize(device, w).has_value());
        for (const SoftTissueMesh& m : regions) REQUIRE(gpu.add_region(region_desc(m)).has_value());
        REQUIRE(gpu.finalize().has_value());
        const render::NedoParams p = nedo_params(iters);
        std::vector<SoftTissueSolver> xpbd(rc);
        Scenario sc;
        std::vector<Mat4> palette;
        std::vector<Vec3> skinned, nedo_skin;
        Mat4 root(1.0f);
        std::vector<FrameData> fd(rc);
        std::vector<std::vector<Vec3>> prev_x(rc);
        std::vector<std::vector<Vec4>> offs(rc);
        SideStats ns, xs;
        std::vector<f64> gpu_ms, prep_ms;
        std::map<std::string, f64> kernel_ms; // mean per frame
        for (u32 f = 0; f < Scenario::kFrames; ++f) {
            sc.frame(f, palette, root);
            // XPBD (CPU, four regions).
            auto t0 = std::chrono::steady_clock::now();
            for (usize r = 0; r < rc; ++r) {
                if (f == 0) xpbd[r].reset(regions[r], {}, palette, root);
                const SoftTissueStepStats st = xpbd[r].step(Scenario::kDt, palette, root);
                xs.explosions += st.exploded ? 1u : 0u;
                xs.inverted += st.inverted_tets;
                xs.max_offset = (std::max)(xs.max_offset, st.max_offset_m);
                if (f >= 600) xs.rest_rms = (std::max)(xs.rest_rms, st.rms_rel_speed);
            }
            if (f >= 10) xs.ms.push_back(std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count());
            // NeDO (GPU, four regions in one batch).
            t0 = std::chrono::steady_clock::now();
            for (usize r = 0; r < rc; ++r) {
                fd[r].build(regions[r], palette, root, f == 0);
                REQUIRE(gpu.set_frame(static_cast<u32>(r), fd[r].view(), f == 0).has_value());
            }
            const auto t1 = std::chrono::steady_clock::now();
            auto cmd = device.create_command_list();
            REQUIRE(cmd.has_value());
            (*cmd)->begin();
            REQUIRE(gpu.record(**cmd, p).has_value());
            (*cmd)->end();
            REQUIRE(device.submit(**cmd).has_value());
            f64 sum = 0.0;
            for (const auto& t : device.last_pass_timings()) {
                if (!t.pass_name.starts_with("nedo_")) continue;
                sum += t.gpu_time_ms;
                if (f >= 10) kernel_ms[t.pass_name] += t.gpu_time_ms / static_cast<f64>(Scenario::kFrames - 10u);
            }
            if (f >= 10) {
                ns.ms.push_back(std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t1).count());
                gpu_ms.push_back(sum);
                prep_ms.push_back(std::chrono::duration<f64, std::milli>(t1 - t0).count());
            }
            for (usize r = 0; r < rc; ++r) {
                const SoftTissueMesh& m = regions[r];
                auto x = gpu.read_positions(static_cast<u32>(r));
                REQUIRE(x.has_value());
                bool bad = false;
                f32 rms = 0.0f;
                u32 nf = 0;
                offs[r].assign(m.rest.size(), Vec4(0.0f));
                for (usize i = 0; i < x->size(); ++i) {
                    const Vec3 o = (*x)[i] - fd[r].targets[i];
                    bad = bad || !std::isfinite(o.x + o.y + o.z) || glm::length(o) > 0.1f;
                    ns.max_offset = (std::max)(ns.max_offset, std::isfinite(glm::length(o)) ? glm::length(o) : 0.0f);
                    offs[r][i] = Vec4(glm::transpose(fd[r].rot) * o, 0.0f);
                    if (!m.pinned[i] && !prev_x[r].empty()) {
                        const Vec3 rel = ((*x)[i] - prev_x[r][i]) / Scenario::kDt - fd[r].tvel[i];
                        rms += glm::dot(rel, rel);
                        ++nf;
                    }
                }
                if (bad) { // reset like the XPBD explosion guard
                    ++ns.explosions;
                    REQUIRE(gpu.set_frame(static_cast<u32>(r), fd[r].view(), true).has_value());
                    *x = fd[r].targets;
                    std::fill(offs[r].begin(), offs[r].end(), Vec4(0.0f));
                }
                if (f >= 600 && nf > 0) ns.rest_rms = (std::max)(ns.rest_rms, std::sqrt(rms / static_cast<f32>(nf)));
                ns.inverted += inverted_of(m, *x);
                const u32 lbs_inv = inverted_of(m, fd[r].targets);
                ns.lbs_inverted += lbs_inv;
                xs.lbs_inverted += lbs_inv;
                prev_x[r] = std::move(*x);
            }
            if (f % 4 == 0) { // core penetration of the embedded surface samples (model space)
                REQUIRE(skin_vertices_lbs(palette, sc.asset->rig.meshes[0], skinned).has_value());
                for (usize r = 0; r < rc; ++r) {
                    const u32 lbs = count_core_penetrations(regions[r], palette, skinned);
                    ns.lbs_penetrating += lbs;
                    xs.lbs_penetrating += lbs;
                    nedo_skin = skinned;
                    apply_soft_offsets(regions[r], offs[r], nedo_skin);
                    ns.penetrating += count_core_penetrations(regions[r], palette, nedo_skin);
                    nedo_skin = skinned;
                    apply_soft_offsets(regions[r], xpbd[r].node_offsets(), nedo_skin);
                    xs.penetrating += count_core_penetrations(regions[r], palette, nedo_skin);
                }
            }
        }
        char extra[512];
        std::snprintf(extra, sizeof(extra),
                      "gpu_ms_p50=%.4f gpu_ms_p99=%.4f prep_ms_p50=%.4f dispatches=%u regions=%zu begin/grad/encode/block_ms=%.4f/%.4f/%.4f/%.4f",
                      percentile(gpu_ms, 0.5), percentile(gpu_ms, 0.99), percentile(prep_ms, 0.5), gpu.dispatches_per_step(p), rc,
                      kernel_ms["nedo_begin"], kernel_ms["nedo_grad"], kernel_ms["nedo_encode"], kernel_ms["nedo_block"]);
        print_side("nedo", iters, ns, extra);
        if (iters == 15u) print_side("xpbd", 4u, xs, "cpu_four_regions=1");
        CHECK(xs.explosions == 0u);
        gpu.destroy();
    }
}
