// Item 204 (Phase D1-b): CPU reference of the NeDO learned optimizer (zhojyu/nedo nedo/nn/network.py
// LearnedOptimizer width 96 depth 1, solver.py time stepping) on soft tissue tetrahedra, mirroring
// shaders/skin/nedo_solver.slang. Checks the weight layout against torch and the Vulkan port
// against the CPU. Test support only.
#pragma once

#include "yunreal/render/nedo_solver.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

namespace nedo_ref {

using namespace yr;

constexpr u32 W = 96;
constexpr u32 H = 384;

inline f32 silu(f32 x) { return x / (1.0f + std::exp(-x)); }
inline f32 gelu(f32 x) { return 0.5f * x * (1.0f + std::erf(x * 0.70710678118654752f)); }
inline f32 soft_clip(f32 v) { return 10.0f * std::tanh(v / 10.0f); }

struct Net {
    std::span<const f32> w;
    std::array<u32, 24> o = render::nedo_weight_offsets();

    void linear(u32 slot, u32 out, u32 in, const f32* x, f32* y) const {
        const f32* m = w.data() + o[slot];
        const f32* b = w.data() + o[slot + 1];
        for (u32 r = 0; r < out; ++r) {
            f32 a = b[r];
            for (u32 k = 0; k < in; ++k) a += m[r * in + k] * x[k];
            y[r] = a;
        }
    }
    void layer_norm(u32 slot, const f32* x, f32* y) const {
        f32 mean = 0.0f, var = 0.0f;
        for (u32 k = 0; k < W; ++k) mean += x[k];
        mean /= static_cast<f32>(W);
        for (u32 k = 0; k < W; ++k) var += (x[k] - mean) * (x[k] - mean);
        const f32 inv = 1.0f / std::sqrt(var / static_cast<f32>(W) + 1e-5f);
        for (u32 k = 0; k < W; ++k) y[k] = (x[k] - mean) * inv * w[o[slot] + k] + w[o[slot + 1] + k];
    }

    /// features n x 9, nbr per node (self loop included) -> direction n x 3 (tanh), scale controller.
    void forward(std::span<const f32> feat, const std::vector<std::vector<u32>>& nbr, std::vector<f32>& dir,
                 std::array<f32, 3>& ctrl) const {
        const usize n = nbr.size();
        std::vector<f32> h0(n * W), n1(n * W), hn(n * W);
        std::array<f32, W> t{}, u{};
        std::array<f32, H> hh{};
        for (usize i = 0; i < n; ++i) {
            linear(0, W, 9, &feat[i * 9], t.data());
            for (f32& v : t) v = silu(v);
            linear(2, W, W, t.data(), &h0[i * W]);
            layer_norm(4, &h0[i * W], &n1[i * W]);
        }
        dir.assign(n * 3, 0.0f);
        std::array<f32, W> pooled{};
        for (usize i = 0; i < n; ++i) {
            std::array<f32, W> mean{};
            for (u32 j : nbr[i]) {
                for (u32 k = 0; k < W; ++k) mean[k] += n1[j * W + k];
            }
            for (f32& v : mean) v /= static_cast<f32>((std::max)(nbr[i].size(), usize{1}));
            std::array<f32, W> x{};
            linear(6, W, W, mean.data(), x.data());
            for (u32 k = 0; k < W; ++k) x[k] += h0[i * W + k];
            layer_norm(8, x.data(), t.data());
            linear(10, H, W, t.data(), hh.data());
            for (f32& v : hh) v = gelu(v);
            linear(12, W, H, hh.data(), u.data());
            for (u32 k = 0; k < W; ++k) x[k] += u[k];
            layer_norm(14, x.data(), &hn[i * W]);
            for (u32 k = 0; k < W; ++k) pooled[k] += hn[i * W + k];
            linear(16, W, W, &hn[i * W], t.data());
            for (f32& v : t) v = silu(v);
            linear(18, 3, W, t.data(), &dir[i * 3]);
            for (u32 c = 0; c < 3; ++c) dir[i * 3 + c] = std::tanh(dir[i * 3 + c]);
        }
        for (f32& v : pooled) v /= static_cast<f32>((std::max)(n, usize{1}));
        linear(20, W, W, pooled.data(), t.data());
        for (f32& v : t) v = silu(v);
        linear(22, 3, W, t.data(), ctrl.data());
        for (f32& v : ctrl) v = 2.0f * std::tanh(v / 2.0f) - 1.0f;
    }
};

/// network.free_rms over the masked gradient (one scalar for all axes).
inline f32 free_rms(std::span<const Vec3> g, std::span<const u8> pinned) {
    constexpr f32 tiny = 1.1754943508222875e-38f;
    f32 peak = 0.0f, sq = 0.0f, free = 0.0f;
    for (const Vec3& v : g) peak = (std::max)({peak, std::abs(v.x), std::abs(v.y), std::abs(v.z)});
    const f32 d = peak > 0.0f ? peak : 1.0f;
    for (usize i = 0; i < g.size(); ++i) {
        sq += glm::dot(g[i] / d, g[i] / d);
        free += pinned[i] ? 0.0f : 1.0f;
    }
    return (std::max)(peak * std::sqrt((std::max)(sq / (std::max)(free * 3.0f, 1.0f), tiny)), tiny);
}

/// 9 features of every node (network.node_features); raw already masked.
inline void features(std::span<const Vec3> raw, std::span<const Vec3> last_g, std::span<const Vec3> last_u,
                     std::span<const u8> pinned, const Vec3& log_scale, std::vector<f32>& out) {
    const f32 rms = free_rms(raw, pinned);
    out.assign(raw.size() * 9, 0.0f);
    for (usize i = 0; i < raw.size(); ++i) {
        for (int c = 0; c < 3; ++c) {
            out[i * 9 + c] = soft_clip(raw[i][c] / rms);
            out[i * 9 + 3 + c] = pinned[i] ? 0.0f : soft_clip(last_g[i][c] / rms);
            out[i * 9 + 6 + c] = pinned[i] ? 0.0f : soft_clip(last_u[i][c] / (std::max)(std::exp(log_scale[c]), 1.1754943508222875e-38f));
        }
    }
}

/// One region solved on the CPU exactly like the shader (same energy, same iteration order).
struct Region {
    render::NedoRegionDesc d;
    std::vector<std::vector<u32>> nbr;
    std::vector<Vec3> x, v, y, inert, raw, last_g, last_u, target, tvel;
    std::vector<std::array<Vec3, 3>> dm_inv;
    std::vector<Vec2> vol;
    Vec3 ca{0.0f}, cb{0.0f};
    f32 cr = 0.0f;
    Vec3 log_scale{std::log(1e-4f)};

    explicit Region(render::NedoRegionDesc desc) : d(std::move(desc)) {
        const usize n = d.rest.size();
        nbr.assign(n, {});
        for (const auto& e : d.edges) {
            nbr[e[0]].push_back(e[1]);
            nbr[e[1]].push_back(e[0]);
        }
        for (usize i = 0; i < n; ++i) nbr[i].push_back(static_cast<u32>(i));
        x = d.rest;
        y = d.rest;
        for (auto* b : {&v, &inert, &raw, &last_g, &last_u, &target, &tvel}) b->assign(n, Vec3(0.0f));
    }
    void set_frame(const render::NedoRegionFrame& f, bool reset) {
        target.assign(f.targets.begin(), f.targets.end());
        tvel.assign(f.target_velocity.begin(), f.target_velocity.end());
        dm_inv.assign(f.dm_inv_columns.begin(), f.dm_inv_columns.end());
        vol.assign(f.volume.begin(), f.volume.end());
        ca = f.core_a;
        cb = f.core_b;
        cr = f.core_radius;
        if (reset) {
            x = target;
            v = tvel;
            std::fill(last_g.begin(), last_g.end(), Vec3(0.0f));
            std::fill(last_u.begin(), last_u.end(), Vec3(0.0f));
        }
    }
    void gradient(const render::NedoParams& p) {
        const usize n = d.rest.size();
        for (usize i = 0; i < n; ++i) {
            raw[i] = d.mass[i] * (y[i] - inert[i]) / (p.dt * p.dt) + d.mass[i] * p.goal_w2 * (y[i] - target[i]);
            const Vec3 ab = cb - ca;
            const f32 len2 = glm::dot(ab, ab);
            const f32 s = len2 > 0.0f ? std::clamp(glm::dot(y[i] - ca, ab) / len2, 0.0f, 1.0f) : 0.0f;
            const Vec3 dd = y[i] - (ca + s * ab);
            const f32 dl = glm::length(dd);
            if (dl < cr && dl > 1e-9f) raw[i] -= p.core_k * (cr - dl) * (dd / dl);
        }
        for (usize t = 0; t < d.tets.size(); ++t) {
            const auto& tt = d.tets[t];
            const auto& c = dm_inv[t];
            const Vec3 e1 = y[tt[1]] - y[tt[0]], e2 = y[tt[2]] - y[tt[0]], e3 = y[tt[3]] - y[tt[0]];
            const Vec3 f0 = e1 * c[0].x + e2 * c[0].y + e3 * c[0].z;
            const Vec3 f1 = e1 * c[1].x + e2 * c[1].y + e3 * c[1].z;
            const Vec3 f2 = e1 * c[2].x + e2 * c[2].y + e3 * c[2].z;
            const Vec3 c0 = glm::cross(f1, f2), c1 = glm::cross(f2, f0), c2 = glm::cross(f0, f1);
            const f32 pressure = p.lambda * (glm::dot(f0, c0) - vol[t].y - p.mu / p.lambda);
            const Vec3 p0 = p.mu * f0 + pressure * c0, p1 = p.mu * f1 + pressure * c1, p2 = p.mu * f2 + pressure * c2;
            const Vec3 gj = vol[t].x * (p0 * c[0].x + p1 * c[1].x + p2 * c[2].x);
            const Vec3 gk = vol[t].x * (p0 * c[0].y + p1 * c[1].y + p2 * c[2].y);
            const Vec3 gl = vol[t].x * (p0 * c[0].z + p1 * c[1].z + p2 * c[2].z);
            raw[tt[0]] -= gj + gk + gl;
            raw[tt[1]] += gj;
            raw[tt[2]] += gk;
            raw[tt[3]] += gl;
        }
        for (usize i = 0; i < n; ++i) {
            if (d.pinned[i]) raw[i] = Vec3(0.0f);
        }
    }
    void step(const Net& net, const render::NedoParams& p) {
        const usize n = d.rest.size();
        const f32 damp = std::exp(-p.damping * p.dt);
        for (usize i = 0; i < n; ++i) {
            inert[i] = d.pinned[i] ? target[i] : x[i] + p.dt * (tvel[i] + damp * (v[i] - tvel[i]));
            y[i] = inert[i];
        }
        std::vector<f32> feat, dir;
        std::array<f32, 3> ctrl{};
        for (u32 it = 0; it < p.iterations; ++it) {
            gradient(p);
            features(raw, last_g, last_u, d.pinned, log_scale, feat);
            net.forward(feat, nbr, dir, ctrl);
            for (int c = 0; c < 3; ++c) log_scale[c] = (std::min)((std::max)(log_scale[c] + ctrl[static_cast<usize>(c)], -20.0f), p.max_log_scale);
            for (usize i = 0; i < n; ++i) {
                Vec3 q = y[i] + Vec3(std::exp(log_scale.x), std::exp(log_scale.y), std::exp(log_scale.z)) *
                                    Vec3(dir[i * 3], dir[i * 3 + 1], dir[i * 3 + 2]);
                if (d.pinned[i]) q = target[i];
                last_g[i] = raw[i];
                last_u[i] = q - y[i];
                y[i] = q;
            }
        }
        for (usize i = 0; i < n; ++i) {
            v[i] = (y[i] - x[i]) / p.dt;
            x[i] = y[i];
        }
    }
};

} // namespace nedo_ref
