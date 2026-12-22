// Item 204 (Phase D1-b): small-steps XPBD solver of one soft tissue region (soft_tissue.hpp).
// World space, so root motion produces inertia. Per substep (one Gauss-Seidel pass, multipliers
// reset): goal springs, tet edges, tet volumes, then the core capsule projection. Velocities are
// damped relative to the skinned motion only.

#include "yunreal/animation/soft_tissue.hpp"

#include <algorithm>
#include <cmath>

namespace yr::animation {

namespace {

constexpr f32 kTwoPi = 6.28318530718f;

[[nodiscard]] f32 tet_volume_of(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d) noexcept {
    return glm::dot(b - a, glm::cross(c - a, d - a)) / 6.0f;
}

[[nodiscard]] Vec3 closest_on_segment(const Vec3& p, const Vec3& a, const Vec3& b) noexcept {
    const Vec3 ab = b - a;
    const f32 len2 = glm::dot(ab, ab);
    const f32 t = len2 > 0.0f ? std::clamp(glm::dot(p - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
    return a + t * ab;
}

[[nodiscard]] bool finite3(const Vec3& v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

[[nodiscard]] Vec3 core_end_bind_point(const SoftTissueMesh& m) noexcept { return m.core_b; }

} // namespace

f32 soft_tissue_auto_activation(const SoftTissueMesh& m, std::span<const Mat4> palette) noexcept {
    if (m.flex[0] < 0) return 0.0f;
    std::array<Vec3, 3> p{};
    for (usize k = 0; k < 3; ++k) {
        const usize j = static_cast<usize>(m.flex[k]);
        if (j >= palette.size()) return 0.0f;
        p[k] = Vec3(palette[j] * Vec4(m.flex_bind[k], 1.0f));
    }
    const Vec3 u = p[1] - p[0], w = p[2] - p[1];
    if (glm::length(u) < 1e-6f || glm::length(w) < 1e-6f) return 0.0f;
    const f32 deg = glm::degrees(std::acos(std::clamp(glm::dot(glm::normalize(u), glm::normalize(w)), -1.0f, 1.0f)));
    return std::clamp((deg - m.flex_rest_deg - 10.0f) / 80.0f, 0.0f, 1.0f);
}

void SoftTissueSolver::skin_targets(std::span<const Mat4> palette, const Mat4& root_world, std::span<const Vec3> rest_delta,
                                    std::vector<Vec3>& out) const {
    const SoftTissueMesh& m = *mesh_;
    const bool morph = rest_delta.size() == m.rest.size();
    for (usize i = 0; i < m.rest.size(); ++i) {
        const Vec3 rest = morph ? m.rest[i] + rest_delta[i] : m.rest[i];
        out[i] = Vec3(root_world * Vec4(skin_point(palette, m.node_joints[i], m.node_weights[i], rest), 1.0f));
    }
}

void SoftTissueSolver::reset(const SoftTissueMesh& mesh, const SoftTissueParams& params, std::span<const Mat4> palette,
                             const Mat4& root_world, std::span<const Vec3> rest_delta) {
    mesh_ = &mesh;
    params_ = params;
    params_.substeps = std::clamp(params_.substeps, 1u, 32u);
    const usize n = mesh.rest.size();
    for (auto* v : {&x_, &v_, &target_, &target_prev_, &sub_target_, &sub_prev_, &p_}) v->assign(n, Vec3(0.0f));
    w_.assign(n, 0.0f);
    offsets_.assign(n, Vec4(0.0f));
    edge_rest_.assign(mesh.edges.size(), 0.0f);
    vol_rest_.assign(mesh.tets.size(), 0.0f);
    last_ = {};
    skin_targets(palette, root_world, rest_delta, target_);
    x_ = target_;
    target_prev_ = target_;
    f32 mass_sum = 0.0f;
    u32 free = 0;
    const f32 dens = params_.density / 1000.0f;
    for (usize i = 0; i < n; ++i) {
        const f32 mass = (std::max)(mesh.mass[i] * dens, 1e-6f);
        if (!mesh.pinned[i]) {
            w_[i] = 1.0f / mass;
            mass_sum += mass;
            ++free;
        }
    }
    const f32 mbar = free > 0 ? mass_sum / static_cast<f32>(free) : 1.0f;
    alpha_goal_ = params_.goal_hz > 0.0f ? 1.0f / (mbar * (kTwoPi * params_.goal_hz) * (kTwoPi * params_.goal_hz)) : -1.0f;
    alpha_edge_ = params_.edge_hz > 0.0f ? 1.0f / (mbar * (kTwoPi * params_.edge_hz) * (kTwoPi * params_.edge_hz)) : -1.0f;
    calm_steps_ = 0;
}

SoftTissueStepStats SoftTissueSolver::step(f32 dt, std::span<const Mat4> palette, const Mat4& root_world, f32 activation,
                                           std::span<const Vec3> rest_delta) {
    SoftTissueStepStats st{};
    if (!mesh_) return st;
    const SoftTissueMesh& m = *mesh_;
    const usize n = m.rest.size();
    dt = std::clamp(dt, 0.0f, params_.max_dt);
    std::swap(target_prev_, target_);
    skin_targets(palette, root_world, rest_delta, target_);
    const glm::mat3 rot(root_world);
    if (dt <= 0.0f) { // paused: follow the skin, keep the offsets
        for (usize i = 0; i < n; ++i) x_[i] += target_[i] - target_prev_[i];
        st = last_;
        st.sleeping = true;
        return st;
    }
    f32 motion = 0.0f;
    for (usize i = 0; i < n; ++i) motion = (std::max)(motion, glm::length(target_[i] - target_prev_[i]));
    if (params_.sleep_speed > 0.0f && calm_steps_ >= params_.sleep_steps && motion < 1e-5f) {
        for (usize i = 0; i < n; ++i) x_[i] += target_[i] - target_prev_[i];
        st = last_;
        st.sleeping = true;
        st.core_contacts = 0;
        return st;
    }

    // Per-frame rest state: edge lengths of the skinned shape, shortened along the fibre.
    const f32 a = activation < 0.0f ? soft_tissue_auto_activation(m, palette) : std::clamp(activation, 0.0f, 1.0f);
    st.activation = a;
    Vec3 fibre = rot * glm::mat3(palette[m.core_joint]) * m.fibre;
    fibre = glm::length(fibre) > 1e-6f ? glm::normalize(fibre) : Vec3(0.0f, 1.0f, 0.0f);
    for (usize e = 0; e < m.edges.size(); ++e) {
        const Vec3 d = target_[m.edges[e][0]] - target_[m.edges[e][1]];
        const f32 len = glm::length(d);
        const f32 c = len > 1e-9f ? glm::dot(d / len, fibre) : 0.0f;
        edge_rest_[e] = len * (1.0f - m.contraction * a * c * c);
    }
    // Bind volume of the current rest shape (the morph opens / closes volume on purpose).
    const bool morph = rest_delta.size() == n;
    const auto bind_volume = [&](usize t) {
        if (!morph) return m.tet_volume[t];
        const auto& tt = m.tets[t];
        return tet_volume_of(m.rest[tt[0]] + rest_delta[tt[0]], m.rest[tt[1]] + rest_delta[tt[1]],
                             m.rest[tt[2]] + rest_delta[tt[2]], m.rest[tt[3]] + rest_delta[tt[3]]);
    };
    f32 skin_total = 0.0f, bind_total = 0.0f;
    for (usize t = 0; t < m.tets.size(); ++t) {
        const auto& tt = m.tets[t];
        vol_rest_[t] = tet_volume_of(target_[tt[0]], target_[tt[1]], target_[tt[2]], target_[tt[3]]);
        skin_total += vol_rest_[t];
        bind_total += bind_volume(t);
    }
    const f32 vol_scale = skin_total > 0.0f ? 1.0f + params_.volume_restore * (bind_total / skin_total - 1.0f) : 1.0f;
    for (f32& v : vol_rest_) v *= vol_scale;
    const Vec3 ca = Vec3(root_world * (palette[m.core_joint] * Vec4(m.core_a, 1.0f)));
    const Vec3 cb = Vec3(root_world * (palette[m.core_end_joint] * Vec4(core_end_bind_point(m), 1.0f)));
    const f32 r_core = m.core_radius;

    const u32 subs = std::clamp(static_cast<u32>(std::lround(static_cast<f32>(params_.substeps) * dt * 60.0f)), 1u,
                                4u * params_.substeps);
    st.substeps = subs;
    const f32 h = dt / static_cast<f32>(subs);
    const f32 inv_h2 = 1.0f / (h * h);
    const Vec3 g(0.0f, -9.81f * params_.gravity_scale, 0.0f);
    const f32 damp = std::exp(-params_.damping * h);
    const f32 ag = alpha_goal_ >= 0.0f ? alpha_goal_ * inv_h2 : -1.0f;
    const f32 ae = alpha_edge_ >= 0.0f ? alpha_edge_ * inv_h2 : -1.0f;
    const f32 av = params_.volume_compliance * inv_h2;
    for (u32 s = 1; s <= subs; ++s) {
        const f32 t1 = static_cast<f32>(s) / static_cast<f32>(subs), t0 = static_cast<f32>(s - 1u) / static_cast<f32>(subs);
        for (usize i = 0; i < n; ++i) {
            sub_target_[i] = glm::mix(target_prev_[i], target_[i], t1);
            sub_prev_[i] = glm::mix(target_prev_[i], target_[i], t0);
            if (w_[i] == 0.0f) {
                p_[i] = sub_target_[i];
            } else {
                v_[i] += g * h;
                p_[i] = x_[i] + v_[i] * h;
            }
        }
        if (ag >= 0.0f) {
            for (usize i = 0; i < n; ++i) {
                if (w_[i] == 0.0f) continue;
                const Vec3 d = p_[i] - sub_target_[i];
                const f32 len = glm::length(d);
                if (len < 1e-9f) continue;
                p_[i] -= (w_[i] * len / (w_[i] + ag)) * (d / len);
            }
        }
        if (ae >= 0.0f) {
            for (usize e = 0; e < m.edges.size(); ++e) {
                const u32 i = m.edges[e][0], j = m.edges[e][1];
                const f32 ws = w_[i] + w_[j];
                if (ws == 0.0f) continue;
                const Vec3 d = p_[i] - p_[j];
                const f32 len = glm::length(d);
                if (len < 1e-9f) continue;
                const f32 dl = -(len - edge_rest_[e]) / (ws + ae);
                const Vec3 nrm = d / len;
                p_[i] += w_[i] * dl * nrm;
                p_[j] -= w_[j] * dl * nrm;
            }
        }
        for (usize t = 0; t < m.tets.size(); ++t) {
            const auto& tt = m.tets[t];
            const f32 w0 = w_[tt[0]], w1 = w_[tt[1]], w2 = w_[tt[2]], w3 = w_[tt[3]];
            if (w0 + w1 + w2 + w3 == 0.0f) continue;
            const Vec3 p0 = p_[tt[0]], e1 = p_[tt[1]] - p0, e2 = p_[tt[2]] - p0, e3 = p_[tt[3]] - p0;
            const Vec3 g1 = glm::cross(e2, e3) / 6.0f, g2 = glm::cross(e3, e1) / 6.0f, g3 = glm::cross(e1, e2) / 6.0f;
            const Vec3 g0 = -(g1 + g2 + g3);
            const f32 c = glm::dot(e1, glm::cross(e2, e3)) / 6.0f - vol_rest_[t];
            const f32 den = w0 * glm::dot(g0, g0) + w1 * glm::dot(g1, g1) + w2 * glm::dot(g2, g2) + w3 * glm::dot(g3, g3) + av;
            if (den < 1e-30f) continue;
            const f32 dl = -c / den;
            p_[tt[0]] += w0 * dl * g0;
            p_[tt[1]] += w1 * dl * g1;
            p_[tt[2]] += w2 * dl * g2;
            p_[tt[3]] += w3 * dl * g3;
        }
        if (r_core > 0.0f) {
            for (usize i = 0; i < n; ++i) {
                if (w_[i] == 0.0f) continue;
                const Vec3 q = closest_on_segment(p_[i], ca, cb);
                const Vec3 d = p_[i] - q;
                const f32 len = glm::length(d);
                if (len >= r_core) continue;
                p_[i] = q + (len > 1e-9f ? d / len : glm::normalize(sub_target_[i] - q + Vec3(0.0f, 1e-6f, 0.0f))) * r_core;
                ++st.core_contacts;
            }
        }
        f32 sum2 = 0.0f;
        f32 vmax = 0.0f;
        for (usize i = 0; i < n; ++i) {
            const Vec3 vt = (sub_target_[i] - sub_prev_[i]) / h;
            if (w_[i] == 0.0f) {
                x_[i] = p_[i];
                v_[i] = vt;
                continue;
            }
            const Vec3 rel = ((p_[i] - x_[i]) / h - vt) * damp;
            v_[i] = vt + rel;
            x_[i] = p_[i];
            if (s == subs) {
                const f32 r2 = glm::dot(rel, rel);
                sum2 += r2;
                vmax = (std::max)(vmax, std::sqrt(r2));
            }
        }
        if (s == subs) {
            st.rms_rel_speed = m.free_nodes > 0 ? std::sqrt(sum2 / static_cast<f32>(m.free_nodes)) : 0.0f;
            st.max_rel_speed = vmax;
        }
    }

    bool bad = false;
    for (usize i = 0; i < n && !bad; ++i) {
        const f32 off = glm::length(x_[i] - target_[i]);
        bad = !finite3(x_[i]) || !finite3(v_[i]) || !(off <= params_.explode_offset_m);
        st.max_offset_m = (std::max)(st.max_offset_m, std::isfinite(off) ? off : 0.0f);
    }
    if (bad) {
        for (usize i = 0; i < n; ++i) {
            x_[i] = target_[i];
            v_[i] = (target_[i] - target_prev_[i]) / dt;
        }
        st.exploded = true;
        st.max_offset_m = 0.0f;
        calm_steps_ = 0;
    }
    f32 vol = 0.0f, vol_skin = 0.0f, vol_bind = 0.0f;
    for (usize t = 0; t < m.tets.size(); ++t) {
        const auto& tt = m.tets[t];
        const f32 v = tet_volume_of(x_[tt[0]], x_[tt[1]], x_[tt[2]], x_[tt[3]]);
        vol += v;
        vol_skin += tet_volume_of(target_[tt[0]], target_[tt[1]], target_[tt[2]], target_[tt[3]]);
        vol_bind += bind_volume(t);
        if (v <= 0.0f) ++st.inverted_tets;
    }
    st.volume_ratio = vol_bind > 0.0f ? vol / vol_bind : 1.0f;
    st.skinned_volume_ratio = vol_bind > 0.0f ? vol_skin / vol_bind : 1.0f;
    const glm::mat3 inv_rot = glm::transpose(rot);
    for (usize i = 0; i < n; ++i) offsets_[i] = Vec4(inv_rot * (x_[i] - target_[i]), 0.0f);
    calm_steps_ = (st.rms_rel_speed < params_.sleep_speed && motion < 1e-5f) ? calm_steps_ + 1u : 0u;
    last_ = st;
    return st;
}

void apply_soft_offsets(const SoftTissueMesh& m, std::span<const Vec4> node_offsets, std::span<Vec3> positions) noexcept {
    for (usize k = 0; k < m.embed_vertex.size(); ++k) {
        const u32 v = m.embed_vertex[k];
        if (v >= positions.size()) continue;
        Vec3 off(0.0f);
        for (u32 c = 0; c < kSoftEmbedNodes; ++c) {
            const u32 nd = m.embed_nodes[k][c];
            if (nd < node_offsets.size()) off += m.embed_weights[k][c] * Vec3(node_offsets[nd]);
        }
        positions[v] += off;
    }
}

u32 count_core_penetrations(const SoftTissueMesh& m, std::span<const Mat4> palette, std::span<const Vec3> positions) noexcept {
    if (m.core_joint >= palette.size() || m.core_end_joint >= palette.size()) return 0;
    const Vec3 a = Vec3(palette[m.core_joint] * Vec4(m.core_a, 1.0f));
    const Vec3 b = Vec3(palette[m.core_end_joint] * Vec4(core_end_bind_point(m), 1.0f));
    u32 count = 0;
    for (u32 v : m.embed_vertex) {
        if (v < positions.size() && glm::length(positions[v] - closest_on_segment(positions[v], a, b)) < m.core_radius) ++count;
    }
    return count;
}

} // namespace yr::animation
