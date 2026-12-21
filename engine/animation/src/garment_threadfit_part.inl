// Item 212 (Phase E2): ThreadFit port, per-layer solve (included by garment_threadfit.cpp).
// Derived from ThreadFit (MIT, Copyright (c) 2026 ThreadFit contributors), commit 86bfe66:
// Dynamics.h System::advance, Contact.inl ContactSet, Flow.cpp Part::solve.

namespace {

class ThreadFitGarment final : public GarmentSolver {
public:
    explicit ThreadFitGarment(const GarmentDesc& desc) : desc_(desc) {
        const GarmentMaterial& m = desc_.material;
        const f32 h = 1.0f / (60.0f * static_cast<f32>(substeps()));
        for (const GarmentLayerDesc& d : desc_.layers) {
            Layer L;
            const u32 R = d.rows, C = d.cols, n = R * C;
            L.p.resize(n);
            L.rim.resize(n);
            for (u32 i = 0; i < n; ++i) {
                const u32 r = i / C, c = i % C;
                const f32 a = static_cast<f32>(r) / static_cast<f32>(R - 1);
                const f32 u = d.pin[i];
                L.p[i] = {m.gsm_kg_m2, m.air, m.tangent, 1.0f, m.return_k * (1.6f - 0.6f * a), m.damping, u * desc_.reach_m,
                          u, u, d.cover, m.friction, (1.0f + (1.0f - a) * 11.0f) * m.preload};
                L.rim[i] = {r * C + (d.closed ? (c + C - 1) % C : (c == 0 ? c : c - 1)),
                            r * C + (d.closed ? (c + 1) % C : (std::min)(c + 1, C - 1)), (r == 0 ? r : r - 1) * C + c,
                            (std::min)(r + 1, R - 1) * C + c};
            }
            for (const GridLink& k : grid_links(d)) {
                const f32 wi = L.p[k.i].invm, wj = L.p[k.j].invm;
                if (wi + wj <= 0.0f) continue;
                const f32 alpha = m.compliance[static_cast<usize>(k.family)] / 57600.0f / (h * h);
                L.links.push_back({k.i, k.j, alpha, wi, wj, 1.0f / (alpha + wi + wj), 0.0f, 0.0f});
                L.meta.push_back(k);
            }
            for (auto* v : {&L.base, &L.x, &L.acc, &L.base_v, &L.ctrl, &L.new_ctrl, &L.speed, &L.new_speed, &L.accel,
                            &L.new_accel, &L.out, &L.out_prev, &L.out_vel}) {
                v->assign(n, Vec3(0.0f));
            }
            L.st.assign(n, {});
            L.contacts.assign(n, {});
            L.prev_planes.assign(n, {});
            L.target.assign(n, {});
            layers_.push_back(std::move(L));
        }
    }

    const char* name() const noexcept override { return "threadfit"; }

    void reset(const GarmentFrame& f) override {
        for (usize l = 0; l < layers_.size(); ++l) {
            Layer& L = layers_[l];
            skin_garment_layer(desc_.layers[l], f.palette, L.new_ctrl);
            L.ctrl = L.new_ctrl;
            L.out = L.out_prev = L.base = L.new_ctrl;
            std::fill(L.speed.begin(), L.speed.end(), Vec3(0.0f));
            std::fill(L.accel.begin(), L.accel.end(), Vec3(0.0f));
            std::fill(L.out_vel.begin(), L.out_vel.end(), Vec3(0.0f));
            L.st.assign(L.st.size(), {});
            L.prepared = false;
            L.tick = 0;
        }
        motion_ = {};
        has_root_ = false;
        caps_from_.clear();
    }

    GarmentStepStats step(const GarmentFrame& f) override {
        const auto t_start = std::chrono::steady_clock::now();
        GarmentStepStats st;
        frame_palette_ = f.palette;
        // Root motion in the current local axes (fit_set_root_velocity / fit_set_frame_spin).
        const Quat rot = root_rotation(f.root_world);
        const Vec3 pos(f.root_world[3]);
        Vec3 vel(0.0f), spin(0.0f);
        if (has_root_) {
            vel = glm::inverse(rot) * ((pos - root_pos_) / f.dt);
            const Quat dq = glm::normalize(glm::inverse(root_rot_) * rot);
            const f32 angle = 2.0f * std::atan2(glm::length(Vec3(dq.x, dq.y, dq.z)), std::abs(dq.w));
            const Vec3 axis = glm::length(Vec3(dq.x, dq.y, dq.z)) > 1e-9f ? glm::normalize(Vec3(dq.x, dq.y, dq.z)) * (dq.w < 0.0f ? -1.0f : 1.0f)
                                                                         : Vec3(0.0f);
            spin = axis * (angle / f.dt);
        }
        root_pos_ = pos;
        root_rot_ = rot;
        has_root_ = true;
        load_ = motion_.sample(vel, spin, 1.0f / f.dt);
        const Vec3 air = glm::inverse(rot) * f.wind_world - vel; // motion air mask bit 0
        pose_garment_capsules(desc_, f.model, caps_to_);
        if (caps_from_.size() != caps_to_.size()) caps_from_ = caps_to_;
        for (usize l = 0; l < layers_.size(); ++l) solve_layer(static_cast<u32>(l), f.dt, air, st);
        caps_from_ = caps_to_;
        for (Layer& L : layers_) {
            for (usize i = 0; i < L.out.size(); ++i) {
                if (!std::isfinite(L.out[i].x) || !std::isfinite(L.out[i].y) || !std::isfinite(L.out[i].z)) st.non_finite = true;
                L.out_vel[i] = (L.out[i] - L.out_prev[i]) / f.dt;
                L.out_prev[i] = L.out[i];
            }
            for (usize i = 0; i < L.out.size(); ++i) {
                if (L.p[i].invm > 0.0f) st.max_speed = (std::max)(st.max_speed, glm::length(L.out_vel[i]));
            }
        }
        if (st.non_finite) reset(f);
        st.ms = ms_since(t_start);
        return st;
    }

    std::span<const Vec3> nodes(u32 layer) const override { return layers_[layer].out; }
    std::span<const Vec3> velocities(u32 layer) const override { return layers_[layer].out_vel; }

    u32 cut(u32 layer, const Vec2& a, const Vec2& b) override {
        Layer& L = layers_[layer];
        usize w = 0;
        for (usize k = 0; k < L.links.size(); ++k) {
            if (link_cut(L.meta[k], a, b, desc_.layers[layer])) continue;
            L.links[w] = L.links[k];
            L.meta[w++] = L.meta[k];
        }
        const u32 n = static_cast<u32>(L.links.size() - w);
        L.links.resize(w);
        L.meta.resize(w);
        return n;
    }

    u32 link_count() const noexcept override {
        u32 n = 0;
        for (const auto& L : layers_) n += static_cast<u32>(L.links.size());
        return n;
    }

private:
    struct Layer {
        std::vector<Params> p;
        std::vector<Rim> rim;
        std::vector<Spring> links;
        std::vector<GridLink> meta; ///< grid coordinates of each link (cuts)
        std::vector<State> st;
        std::vector<Vec3> base, x, acc, base_v, ctrl, new_ctrl, speed, new_speed, accel, new_accel, out, out_prev, out_vel;
        std::vector<Plane> contacts, prev_planes, target;
        std::vector<std::pair<u32, u32>> pairs; ///< ContactSet: (node, capsule) near this substep
        bool prepared = false;
        u32 tick = 0;
    };

    [[nodiscard]] u32 substeps() const noexcept { return (std::max)(1u, desc_.threadfit_substeps); }

    void project(Layer& L, usize i, f32 f) const {
        Vec3 d = L.x[i] - L.base[i];
        const Plane& pl = L.contacts[i];
        const Params& r = L.p[i];
        const f32 dn = glm::dot(d, pl.normal) + pl.gap;
        if (dn < 0.0f) {
            d -= pl.normal * dn;
            Vec3 slip = d - L.st[i].prev;
            slip -= pl.normal * glm::dot(slip, pl.normal);
            d -= cap_len(slip, -dn * r.mu * f);
        }
        d = cap_len(d, r.radius);
        d.y = (std::max)(d.y, 0.008f - L.base[i].y);
        L.x[i] = L.base[i] + d;
    }

    static void solve(Layer& L, Spring& e) {
        const Vec3 d = L.x[e.j] - L.x[e.i];
        const f32 l = len(d);
        const f32 dl = (e.rest - l - e.alpha * e.lambda) * e.scale;
        e.lambda += dl;
        const Vec3 b = d * (dl / l);
        L.x[e.i] -= b * e.w1;
        L.x[e.j] += b * e.w2;
    }

    [[nodiscard]] GarmentCapsule capsule_at(usize k, f32 u) const {
        const auto& a = caps_from_[k];
        const auto& b = caps_to_[k];
        return {glm::mix(a.a, b.a, u), a.ra + (b.ra - a.ra) * u, glm::mix(a.b, b.b, u), a.rb + (b.rb - a.rb) * u};
    }

    void contact_prepare(Layer& L, f32 u, f32 skin) {
        L.pairs.clear();
        for (usize k = 0; k < caps_to_.size(); ++k) {
            const GarmentCapsule c = capsule_at(k, u);
            const Vec3 axis = c.b - c.a;
            const f32 inv = 1.0f / (std::max)(glm::dot(axis, axis), 1e-9f);
            const f32 range = (std::max)(c.ra, c.rb) + skin + 0.057f;
            for (usize i = 0; i < L.x.size(); ++i) {
                if (L.p[i].invm == 0.0f) continue;
                const Vec3 v = L.x[i] - c.a;
                const Vec3 d = v - axis * sat(glm::dot(v, axis) * inv);
                if (glm::dot(d, d) <= range * range) L.pairs.push_back({static_cast<u32>(i), static_cast<u32>(k)});
            }
        }
    }

    void contact_apply(Layer& L, f32 u, f32 u0, f32 h, f32 pad) {
        for (const auto& [i, k] : L.pairs) {
            const GarmentCapsule c = capsule_at(k, u);
            const Vec3 ab = c.b - c.a;
            const f32 t = sat(glm::dot(L.x[i] - c.a, ab) / (std::max)(1e-9f, glm::dot(ab, ab)));
            const Vec3 centre = glm::mix(c.a, c.b, t), v = L.x[i] - centre;
            const f32 r = c.ra + (c.rb - c.ra) * t + pad;
            const f32 d2 = glm::dot(v, v);
            if (d2 >= r * r) continue;
            const f32 d = std::sqrt(d2 + 1e-19f);
            const Vec3 q = L.base[i] + L.st[i].prev - L.base_v[i] * h;
            const GarmentCapsule prev = capsule_at(k, u0);
            const Vec3 relative = q - glm::mix(prev.a, prev.b, t);
            const Vec3 normal = d2 > 1e-13f ? v * (1.0f / d) : unit(relative);
            Vec3 slip = v - relative;
            slip -= normal * glm::dot(slip, normal);
            L.x[i] = centre + normal * r - cap_len(slip, (r - d) * L.p[i].mu * 0.38f);
        }
    }

    void solve_layer(u32 li, f32 dt, const Vec3& air, GarmentStepStats& st) {
        Layer& L = layers_[li];
        const GarmentLayerDesc& D = desc_.layers[li];
        const usize n = L.x.size();
        const f32 h = dt / static_cast<f32>(substeps());
        const f32 pad = desc_.material.free_gap_m;
        skin_garment_layer(D, frame_palette_, L.new_ctrl);
        if (!L.prepared) {
            L.ctrl = L.new_ctrl;
            L.base = L.new_ctrl;
        }
        for (usize i = 0; i < n; ++i) {
            L.new_speed[i] = cap_len((L.new_ctrl[i] - L.ctrl[i]) * (1.0f / dt), 14.0f);
            L.new_accel[i] = cap_len((L.new_speed[i] - L.speed[i]) * (1.0f / dt), 95.0f);
        }
        // Planes: the outer layer rests on the inner one (support = the inner node's displacement).
        for (usize i = 0; i < n; ++i) {
            Plane q{};
            if (D.inner >= 0) {
                const Layer& I = layers_[static_cast<usize>(D.inner)];
                q.normal = grid_normal(D, L.new_ctrl, static_cast<u32>(i));
                const f32 gap = glm::dot(L.new_ctrl[i] - I.new_ctrl[i], q.normal) - desc_.thickness_m;
                const Vec3 support = I.out[i] - I.new_ctrl[i];
                q.gap = std::clamp(gap - glm::dot(q.normal, support), -0.92f * L.p[i].radius, 0.30f);
            }
            L.target[i] = q;
            if (!L.prepared) L.prev_planes[i] = q;
        }
        for (u32 j = 0; j < substeps(); ++j) {
            const f32 u = static_cast<f32>(j + 1) / static_cast<f32>(substeps());
            const f32 u0 = static_cast<f32>(j) / static_cast<f32>(substeps());
            advance(L, h, u, u0, air, pad);
            for (usize k = 0; k < caps_to_.size(); ++k) {
                const GarmentCapsule a = capsule_at(k, u0), b = capsule_at(k, u);
                const SweepBox box(a, b, pad);
                for (usize i = 0; i < n; ++i) {
                    if (L.p[i].invm == 0.0f) continue;
                    State& s = L.st[i];
                    Vec3 x = L.base[i] + s.delta;
                    const Vec3 last = L.base[i] + s.prev - L.base_v[i] * h;
                    if (box.possible(x, last) && collide(x, last, a, b, pad, L.p[i].mu)) {
                        s.delta = x - L.base[i];
                        s.v = cap_len((s.delta - s.prev) * (1.0f / h), 7.0f);
                        ++st.capsule_hits;
                    }
                }
            }
        }
        L.ctrl = L.new_ctrl;
        L.speed = L.new_speed;
        L.accel = L.new_accel;
        L.prev_planes = L.target;
        L.prepared = true;
        for (usize i = 0; i < n; ++i) L.out[i] = L.base[i] + L.st[i].delta;
    }

    void advance(Layer& L, f32 h, f32 q, f32 u0, const Vec3& air, f32 pad) {
        const usize n = L.x.size();
        for (usize i = 0; i < n; ++i) { // prepare
            L.base[i] = glm::mix(L.ctrl[i], L.new_ctrl[i], q);
            State& s = L.st[i];
            s.prev = s.delta;
            L.x[i] = L.base[i] + s.delta;
            L.contacts[i] = {unit(glm::mix(L.prev_planes[i].normal, L.target[i].normal, q)),
                             L.prev_planes[i].gap + (L.target[i].gap - L.prev_planes[i].gap) * q};
            if (L.p[i].invm == 0.0f) {
                L.acc[i] = Vec3(0.0f);
                continue;
            }
            L.base_v[i] = glm::mix(L.speed[i], L.new_speed[i], q);
            L.acc[i] = -cap_len(glm::mix(L.accel[i], L.new_accel[i], q), 95.0f) * L.p[i].mobility;
        }
        for (usize i = 0; i < n; ++i) { // forces
            const Params& r = L.p[i];
            if (r.invm == 0.0f) continue;
            const Rim a = L.rim[i];
            const State& s = L.st[i];
            L.acc[i] += load_.acceleration(L.x[i], L.base_v[i] + s.v) * r.mobility;
            const Vec3 normal = unit(glm::cross(L.x[a.r] - L.x[a.l], L.x[a.d] - L.x[a.u])) * r.cover;
            const Vec3 wind = air - L.base_v[i] - s.v;
            const f32 sn = glm::dot(wind, normal);
            const Vec3 tang = wind - normal * sn;
            const f32 c = sat(0.5f + 0.5f * glm::dot(air - L.base_v[i], normal) / (0.7f + 0.25f * len(air - L.base_v[i])));
            const f32 expose = r.air * (1.0f + c * (r.lee - 1.0f));
            const Vec3 force = normal * (1.06f * sn * std::abs(sn)) + tang * (r.tangent * len(tang));
            L.acc[i] += cap_len(force * (0.5f * 1.2f * expose / r.rho), kMaxAcc);
            if (r.preload > 0.0f && a.u != i) {
                const Vec3 tension = (unit(L.x[a.u] - L.x[i]) - unit(L.base[a.u] - L.base[i])) * (9.81f * r.preload);
                L.acc[i] += tension;
                L.acc[a.u] -= tension * (L.p[a.u].invm / (std::max)(0.001f, r.invm));
            }
        }
        for (usize i = 0; i < n; ++i) { // integrate
            const Params& r = L.p[i];
            if (r.invm == 0.0f) continue;
            State& s = L.st[i];
            const Rim a = L.rim[i];
            const Vec3 dd = (L.st[a.l].delta + L.st[a.r].delta + L.st[a.u].delta + L.st[a.d].delta) * 0.25f - s.delta;
            const Vec3 vs = (L.st[a.l].v + L.st[a.r].v + L.st[a.u].v + L.st[a.d].v) * 0.25f - s.v;
            const Vec3 t = L.acc[i] - s.delta * r.k + dd * 520.0f + vs * 24.0f;
            L.x[i] += cap_len((s.v + t * h) * (h / (1.0f + r.damping * h)), h * 6.0f);
            project(L, i, 1.0f);
        }
        for (Spring& e : L.links) {
            e.lambda = 0.0f;
            e.rest = glm::length(L.base[e.j] - L.base[e.i]);
        }
        const bool obstacles = !caps_to_.empty();
        if (obstacles) contact_prepare(L, q, pad);
        for (u32 j = 0; j < (std::max)(1u, desc_.threadfit_passes); ++j) {
            if (((L.tick + j) & 1u) != 0u) {
                for (Spring& e : L.links) solve(L, e);
            } else {
                for (usize k = L.links.size(); k-- > 0;) solve(L, L.links[k]);
            }
            for (usize i = 0; i < n; ++i) {
                if (L.p[i].invm != 0.0f) project(L, i, 0.35f);
            }
            if (obstacles) contact_apply(L, q, u0, h, pad);
        }
        L.tick = (L.tick & 1u) != 0u ? 2u : 1u;
        for (usize i = 0; i < n; ++i) {
            State& s = L.st[i];
            if (L.p[i].invm == 0.0f) continue;
            s.delta = L.x[i] - L.base[i];
            s.v = cap_len((s.delta - s.prev) * (1.0f / h), 6.0f);
        }
    }

    GarmentDesc desc_;
    std::vector<Layer> layers_;
    std::vector<GarmentCapsule> caps_from_, caps_to_;
    FrameMotion motion_;
    FrameLoad load_;
    Vec3 root_pos_{0.0f};
    Quat root_rot_{1.0f, 0.0f, 0.0f, 0.0f};
    bool has_root_ = false;
    std::span<const Mat4> frame_palette_;
};

} // namespace
