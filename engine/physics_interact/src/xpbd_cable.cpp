#include "yunreal/physics_interact/xpbd_cable.hpp"

#include <algorithm>
#include <cmath>

namespace yr::physics_interact {

namespace {

[[nodiscard]] bool finite(const Vec3& v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

/// XPBD distance link (fresh multiplier each substep, so delta-lambda = -C / (w + alpha~)).
void solve_link(Vec3& a, Vec3& b, f32 wa, f32 wb, f32 rest, f32 alpha_tilde) noexcept {
    const f32 w = wa + wb;
    if (w <= 0.0f) return;
    const Vec3 d = b - a;
    const f32 len = glm::length(d);
    if (len < 1e-7f) return;
    const f32 c = len - rest;
    const f32 dl = -c / (w + alpha_tilde);
    const Vec3 n = d / len;
    a -= n * (dl * wa);
    b += n * (dl * wb);
}

} // namespace

void XpbdCable::reset(const XpbdCableDesc& desc, const Vec3& start, const Vec3& end) {
    desc_ = desc;
    desc_.segments = std::clamp(desc.segments, 1u, 128u);
    desc_.substeps = std::clamp(desc.substeps, 1u, 32u);
    desc_.length_m = (std::max)(desc.length_m, 0.01f);
    const u32 n = desc_.segments + 1;
    rest_ = desc_.length_m / static_cast<f32>(desc_.segments);
    x_.assign(n, start);
    v_.assign(n, Vec3(0.0f));
    w_.assign(n, 0.0f);
    const f32 span = glm::length(end - start);
    // Sag of a parabola with the rest length (arc ~ span + 8 s^2 / (3 span)): s = sqrt(3 span (L - span) / 8).
    const f32 sag = span > 1e-4f && desc_.length_m > span ? std::sqrt(3.0f * span * (desc_.length_m - span) / 8.0f)
                                                         : (span <= 1e-4f ? desc_.length_m * 0.5f : 0.0f);
    const f32 particle_mass = (std::max)(desc_.mass_per_m * rest_, 1e-4f);
    // Particles at equal arc length along the parabola (equal x spacing would start the steep
    // end links ~25 % stretched).
    constexpr u32 kSamples = 512;
    const auto curve = [&](f32 t) { return start + (end - start) * t + Vec3(0.0f, -4.0f * sag * t * (1.0f - t), 0.0f); };
    std::vector<f32> arc(kSamples + 1, 0.0f);
    for (u32 k = 1; k <= kSamples; ++k) {
        arc[k] = arc[k - 1] + glm::length(curve(static_cast<f32>(k) / kSamples) - curve(static_cast<f32>(k - 1) / kSamples));
    }
    u32 k = 0;
    for (u32 i = 0; i < n; ++i) {
        const f32 target = arc[kSamples] * static_cast<f32>(i) / static_cast<f32>(n - 1);
        while (k + 1 < kSamples && arc[k + 1] < target) ++k;
        const f32 seg = arc[k + 1] - arc[k];
        const f32 f = seg > 1e-9f ? std::clamp((target - arc[k]) / seg, 0.0f, 1.0f) : 0.0f;
        x_[i] = curve((static_cast<f32>(k) + f) / kSamples);
        w_[i] = (i == 0 || i == n - 1) ? 0.0f : 1.0f / particle_mass;
    }
    x_[0] = start;
    x_[n - 1] = end;
    prev_ = x_;
    start_ = start;
    end_ = end;
    calm_steps_ = 0;
    last_ = {};
}

u32 XpbdCable::drape(const CableCollider& collider) {
    if (x_.size() < 3 || !collider) return 0;
    u32 hits = 0;
    const u32 n = static_cast<u32>(x_.size());
    for (u32 i = 1; i + 1 < n; ++i) {
        // Sweep from the taut line down to the sagging layout: rest on whatever is in between.
        const Vec3 from = start_ + (end_ - start_) * (static_cast<f32>(i) / static_cast<f32>(n - 1));
        Vec3 p, nrm;
        if (collider(from, x_[i], desc_.radius_m, p, nrm)) {
            x_[i] = p;
            ++hits;
        }
    }
    prev_ = x_;
    return hits;
}

XpbdCableStats XpbdCable::step(f32 dt, const Vec3& start, const Vec3& end, const CableCollider& collider) {
    XpbdCableStats st;
    if (x_.empty() || !(dt > 0.0f)) return st;
    const u32 n = static_cast<u32>(x_.size());
    constexpr f32 kAnchorStill = 1e-4f;
    const bool anchors_still = glm::length(start - start_) < kAnchorStill && glm::length(end - end_) < kAnchorStill;
    if (!anchors_still) calm_steps_ = 0;
    if (sleeping()) {
        XpbdCableStats slept = last_;
        slept.contacts = 0;
        slept.max_speed = 0.0f;
        slept.rms_speed = 0.0f;
        slept.sleeping = true;
        return slept;
    }
    const u32 subs = desc_.substeps;
    const f32 h = dt / static_cast<f32>(subs);
    const f32 alpha_stretch = desc_.stretch_compliance / (h * h);
    const f32 alpha_bend = desc_.bend_compliance / (h * h);
    const f32 damp = std::clamp(1.0f - desc_.damping * h, 0.0f, 1.0f);
    const Vec3 s0 = start_;
    const Vec3 e0 = end_;
    for (u32 sub = 0; sub < subs; ++sub) {
        const f32 t = static_cast<f32>(sub + 1) / static_cast<f32>(subs);
        for (u32 i = 0; i < n; ++i) {
            prev_[i] = x_[i];
            if (w_[i] > 0.0f) {
                v_[i] = (v_[i] + desc_.gravity * h) * damp;
                x_[i] += v_[i] * h;
            }
        }
        x_[0] = s0 + (start - s0) * t;
        x_[n - 1] = e0 + (end - e0) * t;
        for (u32 i = 0; i + 1 < n; ++i) solve_link(x_[i], x_[i + 1], w_[i], w_[i + 1], rest_, alpha_stretch);
        if (desc_.bend_compliance >= 0.0f) {
            for (u32 i = 0; i + 2 < n; ++i) solve_link(x_[i], x_[i + 2], w_[i], w_[i + 2], 2.0f * rest_, alpha_bend);
        }
        contact_.assign(n, Vec3(0.0f));
        if (collider) {
            // CCD per substep: sweep each free particle's substep motion against the world. A ray
            // is thin: a particle sliding along the ground never reaches it with its motion ray and
            // sinks by its radius, so a miss is followed by a support probe along gravity from two
            // radii above the centre down to the bottom of the particle (a resting particle's
            // surface sits at 2r of 3r, inside the probe even with float slack).
            const f32 g_len = glm::length(desc_.gravity);
            const Vec3 up = g_len > 1e-6f ? -desc_.gravity / g_len : Vec3(0.0f);
            const f32 mu = std::clamp(desc_.friction, 0.0f, 1.0f);
            for (u32 i = 1; i + 1 < n; ++i) {
                Vec3 p, nrm;
                const bool hit =
                    collider(prev_[i], x_[i], desc_.radius_m, p, nrm) ||
                    (g_len > 1e-6f && collider(x_[i] + up * (2.0f * desc_.radius_m), x_[i], desc_.radius_m, p, nrm));
                if (hit) {
                    // Coulomb friction on positions (Mueller et al. 2020): the slide since the last
                    // substep sticks while it is under mu x the push-out depth, else it is cut by it.
                    const f32 depth = (std::max)(glm::dot(p - x_[i], nrm), 0.0f);
                    Vec3 q = p;
                    const Vec3 slide = q - prev_[i];
                    const Vec3 tangent = slide - nrm * glm::dot(slide, nrm);
                    const f32 tl = glm::length(tangent);
                    if (tl < mu * depth) {
                        q -= tangent; // static: stay where the last substep left it (along the surface)
                    } else if (tl > 1e-9f) {
                        q -= tangent * (mu * depth / tl);
                    }
                    x_[i] = q;
                    contact_[i] = nrm;
                    ++st.contacts;
                }
            }
        }
        for (u32 i = 0; i < n; ++i) {
            if (w_[i] <= 0.0f) continue;
            v_[i] = (x_[i] - prev_[i]) / h;
            // The push out of a surface is a position fix, not a bounce.
            if (const f32 vn = glm::dot(v_[i], contact_[i]); vn > 0.0f) v_[i] -= contact_[i] * vn;
        }
    }
    start_ = start;
    end_ = end;
    for (u32 i = 0; i + 1 < n; ++i) {
        const f32 l = glm::length(x_[i + 1] - x_[i]);
        st.total_length += l;
        st.max_stretch = (std::max)(st.max_stretch, l / rest_ - 1.0f);
    }
    for (const Vec3& p : x_) {
        if (!finite(p)) st.non_finite = true;
    }
    f32 sum2 = 0.0f;
    u32 free_count = 0;
    for (u32 i = 0; i < n; ++i) {
        if (w_[i] <= 0.0f) continue;
        const f32 sp = glm::length(v_[i]);
        st.max_speed = (std::max)(st.max_speed, sp);
        sum2 += sp * sp;
        ++free_count;
    }
    st.rms_speed = free_count > 0 ? std::sqrt(sum2 / static_cast<f32>(free_count)) : 0.0f;
    calm_steps_ = (anchors_still && st.max_speed < desc_.sleep_speed) ? calm_steps_ + 1 : 0;
    if (calm_steps_ >= desc_.sleep_steps && desc_.sleep_steps > 0) {
        for (Vec3& v : v_) v = Vec3(0.0f); // settle exactly: no residual creep while asleep
    }
    if (st.non_finite) reset(desc_, start, end); // never let a NaN chain survive
    last_ = st;
    return st;
}

} // namespace yr::physics_interact
