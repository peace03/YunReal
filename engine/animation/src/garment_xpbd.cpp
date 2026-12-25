// Item 212 (Phase E2): baseline XPBD garment (see garment.hpp). World-space particles, "small steps"
// (one constraint iteration per substep, Lagrange multipliers reset every substep) as in the C2
// cable and the D1-b soft tissue solvers.

#include "garment_internal.hpp"
#include "garment_sewn_solver.hpp"

#include <cmath>

namespace yr::animation {

namespace {

using namespace garment_detail;

constexpr f32 kMaxAcc = 95.0f;          ///< wind acceleration cap (ThreadFit limit)

class XpbdGarment final : public GarmentSolver {
public:
    explicit XpbdGarment(const GarmentDesc& desc) : desc_(desc) {
        for (const GarmentLayerDesc& l : desc_.layers) {
            Layer L;
            const usize n = l.bind.size();
            L.x.resize(n);
            L.v.resize(n);
            L.prev.resize(n);
            L.t0.resize(n);
            L.t1.resize(n);
            L.local.resize(n);
            L.local_prev.resize(n);
            L.local_vel.resize(n);
            L.normal.resize(n);
            L.w.resize(n);
            // Node mass = areal density x grid cell area at bind (pinned nodes: infinite).
            const bool mesh = !l.mesh_links.empty();
            const f32 cell = mesh ? mesh_area(l) : cell_area(l);
            for (usize i = 0; i < n; ++i) L.w[i] = l.pin[i] <= 0.0f ? 0.0f : 1.0f / (desc_.material.gsm_kg_m2 * cell);
            for (const GarmentMeshLink& k : l.mesh_links) {
                L.links.push_back({k.i, k.j, k.rest, desc_.material.compliance[k.family & 3u]});
            }
            for (const GridLink& k : mesh ? std::vector<GridLink>{} : grid_links(l)) {
                const f32 rest = glm::length(l.bind[k.i] - l.bind[k.j]);
                L.links.push_back({k.i, k.j, rest, desc_.material.compliance[static_cast<usize>(k.family)]});
                L.meta.push_back(k);
            }
            // Long-range attachment: each free node to the pinned node at the top of its column.
            L.tether.resize(n, {0u, -1.0f});
            for (u32 c = 0; !mesh && c < l.cols; ++c) {
                f32 along = 0.0f;
                for (u32 r = 1; r < l.rows; ++r) {
                    along += glm::length(l.bind[r * l.cols + c] - l.bind[(r - 1) * l.cols + c]);
                    L.tether[r * l.cols + c] = {c, along * 1.01f};
                }
            }
            layers_.push_back(std::move(L));
        }
    }

    const char* name() const noexcept override { return "xpbd"; }

    void reset(const GarmentFrame& f) override {
        for (usize l = 0; l < layers_.size(); ++l) {
            Layer& L = layers_[l];
            skin_garment_layer(desc_.layers[l], f.palette, L.local);
            for (usize i = 0; i < L.x.size(); ++i) {
                L.x[i] = L.t1[i] = Vec3(f.root_world * Vec4(L.local[i], 1.0f));
                L.v[i] = Vec3(0.0f);
                L.local_prev[i] = L.local[i];
                L.local_vel[i] = Vec3(0.0f);
            }
        }
        initialized_ = true;
    }

    GarmentStepStats step(const GarmentFrame& f) override {
        const auto t_start = std::chrono::steady_clock::now();
        if (!initialized_) reset(f);
        GarmentStepStats st;
        const u32 substeps = (std::max)(1u, desc_.xpbd_substeps);
        const f32 h = f.dt / static_cast<f32>(substeps);
        pose_garment_capsules(desc_, f.model, caps_local_);
        caps1_.resize(caps_local_.size());
        caps0_ = caps1_.empty() || caps0_.size() != caps_local_.size() ? std::vector<GarmentCapsule>{} : caps1_;
        for (usize c = 0; c < caps_local_.size(); ++c) {
            const auto& k = caps_local_[c];
            caps1_[c] = {Vec3(f.root_world * Vec4(k.a, 1.0f)), k.ra, Vec3(f.root_world * Vec4(k.b, 1.0f)), k.rb};
        }
        if (caps0_.empty()) caps0_ = caps1_;
        for (usize l = 0; l < layers_.size(); ++l) {
            Layer& L = layers_[l];
            L.t0 = L.t1;
            skin_garment_layer(desc_.layers[l], f.palette, L.local);
            for (usize i = 0; i < L.x.size(); ++i) L.t1[i] = Vec3(f.root_world * Vec4(L.local[i], 1.0f));
        }
        const f32 ground = f.root_world[3].y + 0.008f;
        const GarmentMaterial& m = desc_.material;
        const f32 drag = 0.5f * 1.2f * m.air / m.gsm_kg_m2;
        std::vector<GarmentCapsule>& caps = caps_sub_;
        caps.resize(caps1_.size());
        for (u32 s = 0; s < substeps; ++s) {
            const f32 q = static_cast<f32>(s + 1) / static_cast<f32>(substeps);
            boxes_.clear();
            for (usize c = 0; c < caps.size(); ++c) {
                caps[c] = {glm::mix(caps0_[c].a, caps1_[c].a, q), caps1_[c].ra, glm::mix(caps0_[c].b, caps1_[c].b, q), caps1_[c].rb};
                boxes_.emplace_back(caps[c], caps[c], m.free_gap_m);
            }
            for (usize l = 0; l < layers_.size(); ++l) {
                Layer& L = layers_[l];
                const GarmentLayerDesc& D = desc_.layers[l];
                if (D.mesh_links.empty()) {
                    for (usize i = 0; i < L.x.size(); ++i) L.normal[i] = grid_normal(D, L.x, static_cast<u32>(i));
                } else {
                    mesh_normals(D, L.x, L.normal);
                }
                for (usize i = 0; i < L.x.size(); ++i) {
                    const Vec3 target = glm::mix(L.t0[i], L.t1[i], q);
                    L.prev[i] = L.x[i];
                    if (L.w[i] == 0.0f) {
                        L.x[i] = target;
                        continue;
                    }
                    const Vec3 tv = (L.t1[i] - L.t0[i]) / f.dt;
                    const Vec3 rel = f.wind_world - L.v[i];
                    const f32 sn = glm::dot(rel, L.normal[i]);
                    const Vec3 tang = rel - L.normal[i] * sn;
                    const Vec3 wind = cap_len((L.normal[i] * (1.06f * sn * std::abs(sn)) + tang * (m.tangent * glm::length(tang))) * drag, kMaxAcc);
                    L.v[i] += (Vec3(0.0f, -9.81f, 0.0f) + wind) * h;
                    L.v[i] -= (L.v[i] - tv) * (1.0f - std::exp(-desc_.xpbd_damping * h));
                    L.x[i] += L.v[i] * h;
                }
                for (const Link& k : L.links) {
                    const f32 wi = L.w[k.i], wj = L.w[k.j];
                    if (wi + wj <= 0.0f) continue;
                    const Vec3 d = L.x[k.j] - L.x[k.i];
                    const f32 len = glm::length(d);
                    if (len < 1e-9f) continue;
                    const f32 alpha = k.family_value * 0.5f * (wi + wj); // relative softness = ThreadFit's
                    const f32 dl = (len - k.rest) / (wi + wj + alpha);
                    const Vec3 corr = d * (dl / len);
                    L.x[k.i] += corr * wi;
                    L.x[k.j] -= corr * wj;
                }
                const f32 reach = desc_.reach_m;
                for (usize i = 0; i < L.x.size(); ++i) {
                    if (L.w[i] == 0.0f) continue;
                    const auto [root_col, tlen] = L.tether[i];
                    if (tlen > 0.0f) {
                        const Vec3 anchor = L.x[root_col];
                        const Vec3 d = L.x[i] - anchor;
                        const f32 dl = glm::length(d);
                        if (dl > tlen) L.x[i] = anchor + d * (tlen / dl);
                    }
                    const Vec3 target = glm::mix(L.t0[i], L.t1[i], q);
                    L.x[i] = target + cap_len(L.x[i] - target, reach * D.pin[i]);
                }
                if (D.inner >= 0) {
                    const Layer& I = layers_[static_cast<usize>(D.inner)];
                    for (usize i = 0; i < L.x.size(); ++i) {
                        const Vec3 n = I.normal[i];
                        const f32 sep = glm::dot(L.x[i] - I.x[i], n) - desc_.thickness_m;
                        if (sep < 0.0f && L.w[i] > 0.0f) L.x[i] -= n * sep; // the inner layer is the support
                    }
                }
                for (usize i = 0; i < L.x.size(); ++i) {
                    if (L.w[i] == 0.0f) continue;
                    for (usize ci = 0; ci < caps.size(); ++ci) {
                        const GarmentCapsule& c = caps[ci];
                        if (!boxes_[ci].possible(L.x[i], L.x[i])) continue;
                        const Vec3 ab = c.b - c.a;
                        const f32 t = std::clamp(glm::dot(L.x[i] - c.a, ab) / (std::max)(glm::dot(ab, ab), 1e-9f), 0.0f, 1.0f);
                        const Vec3 centre = c.a + ab * t;
                        const f32 r = c.ra + (c.rb - c.ra) * t + m.free_gap_m;
                        Vec3 d = L.x[i] - centre;
                        const f32 dist = glm::length(d);
                        if (dist >= r) continue;
                        const Vec3 n = dist > 1e-7f ? d / dist : glm::normalize(L.prev[i] - centre + Vec3(0.0f, 0.0f, 1e-6f));
                        L.x[i] = centre + n * r;
                        Vec3 slip = (L.x[i] - L.prev[i]);
                        slip -= n * glm::dot(slip, n);
                        L.x[i] -= cap_len(slip, (r - dist) * m.friction);
                        ++st.capsule_hits;
                    }
                    L.x[i].y = (std::max)(L.x[i].y, ground);
                }
                for (usize i = 0; i < L.x.size(); ++i) {
                    if (L.w[i] > 0.0f) L.v[i] = (L.x[i] - L.prev[i]) / h;
                }
            }
        }
        caps0_ = caps1_;
        const Mat4 inv = glm::inverse(f.root_world);
        for (Layer& L : layers_) {
            for (usize i = 0; i < L.x.size(); ++i) {
                if (!std::isfinite(L.x[i].x) || !std::isfinite(L.x[i].y) || !std::isfinite(L.x[i].z)) st.non_finite = true;
                const Vec3 p(inv * Vec4(L.x[i], 1.0f));
                L.local_vel[i] = (p - L.local_prev[i]) / f.dt;
                L.local_prev[i] = p;
                L.local[i] = p;
                if (L.w[i] > 0.0f) st.max_speed = (std::max)(st.max_speed, glm::length(L.local_vel[i]));
            }
        }
        if (st.non_finite) reset(f);
        st.ms = ms_since(t_start);
        return st;
    }

    std::span<const Vec3> nodes(u32 layer) const override { return layers_[layer].local; }
    std::span<const Vec3> velocities(u32 layer) const override { return layers_[layer].local_vel; }

    u32 cut(u32 layer, const Vec2& a, const Vec2& b) override {
        if (!desc_.layers[layer].mesh_links.empty()) return 0; // grid layers only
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
        // A cut column loses its long-range attachment below the cut (the path is broken).
        for (u32 c = 0; c < desc_.layers[layer].cols; ++c) {
            for (u32 r = 1; r < desc_.layers[layer].rows; ++r) {
                const Vec2 p(static_cast<f32>(r), static_cast<f32>(c));
                if (segments_cross(Vec2(0.0f, p.y), p, a, b)) layers_[layer].tether[r * desc_.layers[layer].cols + c].second = -1.0f;
            }
        }
        return n;
    }

    u32 link_count() const noexcept override {
        u32 n = 0;
        for (const auto& L : layers_) n += static_cast<u32>(L.links.size());
        return n;
    }

private:
    struct Link {
        u32 i = 0, j = 0;
        f32 rest = 0.0f;
        f32 family_value = 0.0f;
    };
    struct Layer {
        std::vector<Vec3> x, v, prev, t0, t1, local, local_prev, local_vel, normal;
        std::vector<f32> w;
        std::vector<Link> links;
        std::vector<GridLink> meta;
        std::vector<std::pair<u32, f32>> tether; ///< top node index (column), max length (-1 = none)
    };

    static void mesh_normals(const GarmentLayerDesc& l, std::span<const Vec3> x, std::span<Vec3> out) {
        std::fill(out.begin(), out.end(), Vec3(0.0f));
        for (usize t = 0; t + 2 < l.mesh_triangles.size(); t += 3) {
            const u32 a = l.mesh_triangles[t], b = l.mesh_triangles[t + 1], c = l.mesh_triangles[t + 2];
            const Vec3 n = glm::cross(x[b] - x[a], x[c] - x[a]);
            out[a] += n;
            out[b] += n;
            out[c] += n;
        }
        for (Vec3& n : out) {
            const f32 len = glm::length(n);
            n = len > 1e-12f ? n / len : Vec3(0.0f, 0.0f, 1.0f);
        }
    }

    /// Flat-pattern area per node: each structural link stands for rest^2 / 2 of cloth.
    [[nodiscard]] static f32 mesh_area(const GarmentLayerDesc& l) {
        f32 area = 0.0f;
        for (const GarmentMeshLink& k : l.mesh_links) area += k.family == 0 ? 0.5f * k.rest * k.rest : 0.0f;
        return (std::max)(area / static_cast<f32>((std::max)(l.bind.size(), usize{1})), 1e-6f);
    }

    [[nodiscard]] static f32 cell_area(const GarmentLayerDesc& l) {
        f32 area = 0.0f;
        for (u32 r = 0; r + 1 < l.rows; ++r) {
            for (u32 c = 0; c < l.cols; ++c) {
                const u32 c2 = (c + 1) % l.cols;
                area += glm::length(glm::cross(l.bind[r * l.cols + c2] - l.bind[r * l.cols + c],
                                               l.bind[(r + 1) * l.cols + c] - l.bind[r * l.cols + c]));
            }
        }
        return area / static_cast<f32>(l.bind.size());
    }

    GarmentDesc desc_;
    std::vector<Layer> layers_;
    std::vector<GarmentCapsule> caps_local_, caps0_, caps1_, caps_sub_;
    std::vector<SweepBox> boxes_;
    bool initialized_ = false;
};

} // namespace

std::unique_ptr<GarmentSolver> make_xpbd_garment(const GarmentDesc& desc) {
    if (desc.body) return std::make_unique<SewnXpbdGarment>(desc);
    return std::make_unique<XpbdGarment>(desc);
}

} // namespace yr::animation
