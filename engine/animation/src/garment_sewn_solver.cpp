// Phase I-1b: XPBD solver of the sewn mesh layers (GarmentDesc::body set). Differences from the grid
// solver (garment_xpbd.cpp, untouched): collision with the skinned body surface and with the inner
// garment instead of capsules, stiff links iterated several times per substep, friction against
// the moving skin, per-node reach (anchors) and a settle() used for sewing and the static drape.

#include "garment_collider.hpp"
#include "garment_internal.hpp"
#include "garment_sewn_solver.hpp"

#include <bit>
#include <cmath>

#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#define YR_GARMENT_SSE 1
#endif

namespace yr::animation::garment_detail {

SewnXpbdGarment::SewnXpbdGarment(const GarmentDesc& desc) : desc_(desc) {
    const GarmentBodyMesh& body = *desc_.body;
    body_.build(body.positions, body.triangles, body.part);
    skin_.resize(body_.source_count());
    layers_.resize(desc_.layers.size());
    for (usize k = 0; k < layers_.size(); ++k) {
        const GarmentLayerDesc& l = desc_.layers[k];
        Layer& L = layers_[k];
        const usize n = l.bind.size();
        for (auto* v : {&L.x, &L.v, &L.prev, &L.t0, &L.t1, &L.local, &L.local_prev, &L.local_vel, &L.normal}) v->assign(n, Vec3(0.0f));
        L.contact.assign(n, kNoContact);
        L.other_contact.assign(n, kNoContact);
        L.inner_contact.assign(n, kNoContact);
        L.w.resize(n);
        L.parts.resize(n);
        for (usize i = 0; i < n; ++i) {
            L.w[i] = l.pin[i] <= 0.0f ? 0.0f : 1.0f; // one areal density: relative masses only matter at pins
            f32 limb = 0.0f;
            for (int q = 0; q < 4; ++q) limb += body.arm_joint[l.joints[i][static_cast<usize>(q)]] ? l.weights[i][q] : 0.0f;
            // Sleeve on the arm, bodice on the torso; the other part only pushes first. The walk clip sinks the
            // arm into the chest: there the covered part wins. The armhole belongs to both.
            L.parts[i] = limb > 0.6f ? u8{2} : limb < 0.3f ? u8{1} : u8{3};
        }
        L.p.assign(n, Vec4(0.0f));
        color_links(k);
        if (l.inner >= 0) L.inner.build(desc_.layers[static_cast<usize>(l.inner)].bind, desc_.layers[static_cast<usize>(l.inner)].mesh_triangles);
    }
}

void SewnXpbdGarment::pose_body(std::span<const Mat4> palette, const Mat4& root, std::span<const Vec3> surface) {
    const GarmentBodyMesh& b = *desc_.body;
    const std::span<const Vec3> at = surface.size() == b.positions.size() ? surface : std::span<const Vec3>(b.positions);
    parallel_nodes(skin_.size(), [&](usize i) {
        const u32 v = body_.source(i);
        Vec3 p(0.0f);
        for (int k = 0; k < 4; ++k) {
            if (b.weights[v][k] > 0.0f) p += Vec3(palette[b.joints[v][static_cast<usize>(k)]] * Vec4(at[v], 1.0f)) * b.weights[v][k];
        }
        skin_[i] = Vec3(root * Vec4(p, 1.0f));
    });
}

void SewnXpbdGarment::reset(const GarmentFrame& f) {
    pose_body(f.palette, f.root_world, f.body_positions);
    body_.pose(skin_, kCell);
    body_.pose(skin_, kCell); // twice: no motion across the reset
    for (usize k = 0; k < layers_.size(); ++k) {
        Layer& L = layers_[k];
        skin_garment_layer(desc_.layers[k], f.palette, L.local);
        for (usize i = 0; i < L.x.size(); ++i) {
            L.x[i] = L.t0[i] = L.t1[i] = Vec3(f.root_world * Vec4(L.local[i], 1.0f));
            L.v[i] = L.local_vel[i] = Vec3(0.0f);
            L.local_prev[i] = L.local[i];
        }
    }
    initialized_ = true;
}

void SewnXpbdGarment::color_links(usize k) {
    // Greedy colouring: links of one colour share no node, so four run at once. Bend and shear come
    // first; the structural links have the last word in every sweep.
    Layer& L = layers_[k];
    const auto& links = desc_.layers[k].mesh_links;
    L.links.clear();
    for (const u8 family : {u8{3}, u8{2}, u8{0}}) {
        std::vector<u64> used(L.x.size(), 0);
        std::vector<std::vector<Link>> color;
        for (const GarmentMeshLink& c : links) {
            if (c.family != family || L.w[c.i] + L.w[c.j] <= 0.0f) continue;
            const int slot = (std::min)(std::countr_one(used[c.i] | used[c.j]), 63);
            if (static_cast<usize>(slot) >= color.size()) color.resize(static_cast<usize>(slot) + 1u);
            // A node with more than 63 links of one family would break the colouring: those go alone below.
            used[c.i] |= u64{1} << slot;
            used[c.j] |= u64{1} << slot;
            color[static_cast<usize>(slot)].push_back({c.i, c.j, c.rest, 1.0f / (1.0f + 0.5f * desc_.material.compliance[family])});
        }
        for (usize s = 0; s < color.size(); ++s) {
            auto& batch = color[s];
            const Link pad{batch[0].i, batch[0].i, 1.0f, 0.0f}; // zero length: no effect, and it is stored first
            if (s == 63) { // unsafe colour: one real link per group
                for (const Link& c : batch) L.links.insert(L.links.end(), {{c.i, c.i, 1.0f, 0.0f}, {c.i, c.i, 1.0f, 0.0f}, {c.i, c.i, 1.0f, 0.0f}, c});
                continue;
            }
            const usize rest = batch.size() % 4;
            if (rest != 0) batch.insert(batch.begin(), 4 - rest, pad);
            L.links.insert(L.links.end(), batch.begin(), batch.end());
        }
    }
}

void SewnXpbdGarment::solve_links(usize k) {
    Layer& L = layers_[k];
    Vec4* p = L.p.data(); // xyz, w = inverse mass
#ifdef YR_GARMENT_SSE
    const auto at = [p](u32 i) { return _mm_loadu_ps(&p[i].x); };
    const __m128 tiny = _mm_set1_ps(1e-18f);
    for (usize s = 0; s + 3 < L.links.size(); s += 4) {
        const Link* c = &L.links[s];
        __m128 ax = at(c[0].i), ay = at(c[1].i), az = at(c[2].i), aw = at(c[3].i);
        __m128 bx = at(c[0].j), by = at(c[1].j), bz = at(c[2].j), bw = at(c[3].j);
        _MM_TRANSPOSE4_PS(ax, ay, az, aw);
        _MM_TRANSPOSE4_PS(bx, by, bz, bw);
        const __m128 dx = _mm_sub_ps(bx, ax), dy = _mm_sub_ps(by, ay), dz = _mm_sub_ps(bz, az);
        const __m128 l2 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy)), _mm_mul_ps(dz, dz));
        const __m128 len = _mm_sqrt_ps(_mm_max_ps(l2, tiny));
        const __m128 rest = _mm_setr_ps(c[0].rest, c[1].rest, c[2].rest, c[3].rest);
        const __m128 soft = _mm_setr_ps(c[0].share, c[1].share, c[2].share, c[3].share);
        const __m128 g = _mm_div_ps(_mm_mul_ps(_mm_sub_ps(len, rest), soft), _mm_mul_ps(len, _mm_max_ps(_mm_add_ps(aw, bw), tiny)));
        const __m128 gi = _mm_mul_ps(g, aw), gj = _mm_mul_ps(g, bw);
        ax = _mm_add_ps(ax, _mm_mul_ps(dx, gi));
        ay = _mm_add_ps(ay, _mm_mul_ps(dy, gi));
        az = _mm_add_ps(az, _mm_mul_ps(dz, gi));
        bx = _mm_sub_ps(bx, _mm_mul_ps(dx, gj));
        by = _mm_sub_ps(by, _mm_mul_ps(dy, gj));
        bz = _mm_sub_ps(bz, _mm_mul_ps(dz, gj));
        _MM_TRANSPOSE4_PS(ax, ay, az, aw);
        _MM_TRANSPOSE4_PS(bx, by, bz, bw);
        const __m128 a4[4]{ax, ay, az, aw}, b4[4]{bx, by, bz, bw};
        for (int n = 0; n < 4; ++n) { // in order: a pad repeats the node of the first real link
            _mm_storeu_ps(&p[c[n].i].x, a4[n]);
            if (c[n].i != c[n].j) _mm_storeu_ps(&p[c[n].j].x, b4[n]);
        }
    }
#else
    for (const Link& c : L.links) {
        const Vec3 d = Vec3(p[c.j]) - Vec3(p[c.i]);
        const f32 len = glm::length(d), w = p[c.i].w + p[c.j].w;
        if (len < 1e-9f || w <= 0.0f) continue;
        const Vec3 corr = d * ((len - c.rest) * c.share / (len * w));
        p[c.i] += Vec4(corr * p[c.i].w, 0.0f);
        p[c.j] -= Vec4(corr * p[c.j].w, 0.0f);
    }
#endif
}

void SewnXpbdGarment::pose_contacts(usize k, f32 q) {
    Layer& L = layers_[k];
    L.slots.resize(L.x.size() * 3);
    const auto pose = [&](const SurfaceCollider& surface, u32 tri, u32 i, f32 gap, bool open, Plane& out) {
        out.node = kNoContact;
        if (tri == kNoContact) return;
        const SurfacePoint s = surface.at(L.x[i], tri, q);
        if ((open && s.border) || glm::dot(L.x[i] - s.q, s.n) > gap + 0.01f) return; // out of reach this substep
        out = {i, s.n, glm::dot(s.q, s.n) + gap, s.motion};
    };
    parallel_nodes(L.x.size(), [&](usize n) {
        const u32 i = static_cast<u32>(n);
        Plane* out = &L.slots[n * 3]; // order = priority: the last push wins
        const bool fixed = L.w[n] == 0.0f;
        pose(L.inner, fixed || L.inner.empty() ? kNoContact : L.inner_contact[n], i, desc_.thickness_m, true, out[0]);
        pose(body_, fixed ? kNoContact : L.other_contact[n], i, desc_.material.free_gap_m, false, out[1]);
        pose(body_, fixed ? kNoContact : L.contact[n], i, desc_.material.free_gap_m, false, out[2]);
    });
    L.planes.clear();
    for (const Plane& p : L.slots) {
        if (p.node != kNoContact) L.planes.push_back(p);
    }
}

u32 SewnXpbdGarment::solve_contacts(usize k, f32 friction, f32 step_fraction) {
    Layer& L = layers_[k];
    u32 hits = 0;
    for (const Plane& c : L.planes) {
        Vec3 x(L.p[c.node]);
        const f32 depth = c.offset - glm::dot(x, c.n);
        if (depth <= 0.0f) continue;
        x += c.n * depth;
        ++hits;
        if (friction > 0.0f) {
            Vec3 slip = x - L.prev[c.node] - c.motion * step_fraction;
            slip -= c.n * glm::dot(slip, c.n);
            const f32 len = glm::length(slip);
            if (len > 1e-9f) x -= slip * (std::min)(1.0f, friction * (depth + 2e-5f) / len);
        }
        L.p[c.node] = Vec4(x, L.p[c.node].w);
    }
    return hits;
}

void SewnXpbdGarment::find_contacts(usize k) {
    Layer& L = layers_[k];
    parallel_nodes(L.x.size(), [&](usize i) {
        if (L.w[i] == 0.0f) return;
        const Vec3 p = L.x[i] + (L.t1[i] - L.t0[i]); // carried with the skin to the end of the frame
        L.contact[i] = body_.find(p, L.parts[i]);
        L.other_contact[i] = L.parts[i] == 3 ? kNoContact : body_.find(p, static_cast<u8>(3 - L.parts[i]));
        if (!L.inner.empty()) L.inner_contact[i] = L.inner.find(p, 0xff);
    });
}

void SewnXpbdGarment::free_trapped(usize k) {
    // Cloth caught between the trunk and a swinging arm is pulled out of shape by the arm. Fitted garments
    // (strain limits) let go of the part they do not cover there; the arm then passes in front of the cloth.
    constexpr f32 kTrapped = 0.2f;
    Layer& L = layers_[k];
    for (const GarmentMeshLink& c : desc_.layers[k].mesh_links) {
        if (c.strain_limit <= 0.0f || c.family != 0 || glm::length(L.x[c.i] - L.x[c.j]) < c.rest * (1.0f + kTrapped)) continue;
        L.other_contact[c.i] = L.other_contact[c.j] = kNoContact;
    }
}

void SewnXpbdGarment::walk_contacts(usize k, f32 q) {
    Layer& L = layers_[k];
    parallel_nodes(L.x.size(), [&](usize i) {
        if (L.contact[i] != kNoContact) L.contact[i] = body_.walk(L.x[i], L.contact[i], q);
        if (L.other_contact[i] != kNoContact) L.other_contact[i] = body_.walk(L.x[i], L.other_contact[i], q);
        if (L.inner_contact[i] != kNoContact) L.inner_contact[i] = L.inner.walk(L.x[i], L.inner_contact[i], q);
    });
}

GarmentStepStats SewnXpbdGarment::step(const GarmentFrame& f) {
    const auto t_start = std::chrono::steady_clock::now();
    if (!initialized_) reset(f);
    GarmentStepStats st;
    root_ = f.root_world;
    pose_body(f.palette, f.root_world, f.body_positions);
    body_.pose(skin_, kCell);
    const u32 substeps = (std::max)(1u, desc_.xpbd_substeps), iterations = (std::max)(1u, desc_.xpbd_iterations);
    const f32 h = f.dt / static_cast<f32>(substeps);
    const f32 keep = std::exp(-desc_.xpbd_damping * h);
    const GarmentMaterial& m = desc_.material;
    const f32 drag = 0.5f * 1.2f * m.air / m.gsm_kg_m2;
    const f32 ground = f.root_world[3].y + 0.004f;
    const Mat4 inv = glm::inverse(f.root_world);
    for (usize k = 0; k < layers_.size(); ++k) { // inner layers first: the outer one sees their new pose
        Layer& L = layers_[k];
        const GarmentLayerDesc& D = desc_.layers[k];
        L.t0.swap(L.t1);
        skin_garment_layer(D, f.palette, L.local);
        for (usize i = 0; i < L.x.size(); ++i) L.t1[i] = Vec3(f.root_world * Vec4(L.local[i], 1.0f));
        if (D.inner >= 0) L.inner.pose(layers_[static_cast<usize>(D.inner)].x, kCell);
        find_contacts(k);
        free_trapped(k);
        mesh_normals(D, L.x, L.normal);
        for (u32 s = 0; s < substeps; ++s) {
            const f32 q = static_cast<f32>(s + 1) / static_cast<f32>(substeps);
            for (usize i = 0; i < L.x.size(); ++i) {
                L.prev[i] = L.x[i];
                if (L.w[i] == 0.0f) {
                    L.x[i] = glm::mix(L.t0[i], L.t1[i], q);
                    continue;
                }
                const Vec3 tv = (L.t1[i] - L.t0[i]) / f.dt;
                const Vec3 rel = f.wind_world - L.v[i];
                const f32 sn = glm::dot(rel, L.normal[i]);
                const Vec3 tang = rel - L.normal[i] * sn;
                const Vec3 wind = cap_len((L.normal[i] * (1.06f * sn * std::abs(sn)) + tang * (m.tangent * glm::length(tang))) * drag, 95.0f);
                L.v[i] += (Vec3(0.0f, -9.81f, 0.0f) + wind) * h;
                L.v[i] = tv + (L.v[i] - tv) * keep;
                L.x[i] += L.v[i] * h;
            }
            if (s > 0 && s % 4 == 0) walk_contacts(k, q);
            pose_contacts(k, q);
            for (usize i = 0; i < L.x.size(); ++i) L.p[i] = Vec4(L.x[i], L.w[i]);
            for (u32 it = 0; it < iterations; ++it) {
                solve_links(k);
                if (it + 1 == iterations) {
                    for (usize i = 0; i < L.x.size(); ++i) {
                        if (L.w[i] == 0.0f) continue;
                        const Vec3 target = glm::mix(L.t0[i], L.t1[i], q);
                        Vec3 x = target + cap_len(Vec3(L.p[i]) - target, desc_.reach_m * D.pin[i]);
                        x.y = (std::max)(x.y, ground);
                        L.p[i] = Vec4(x, L.w[i]);
                    }
                }
                st.capsule_hits += solve_contacts(k, it + 1 == iterations ? m.friction : 0.0f, 1.0f / static_cast<f32>(substeps));
            }
            for (usize i = 0; i < L.x.size(); ++i) {
                L.x[i] = Vec3(L.p[i]);
                if (L.w[i] > 0.0f) L.v[i] = (L.x[i] - L.prev[i]) / h;
            }
        }
        walk_contacts(k, 1.0f);
        pose_contacts(k, 1.0f);
        for (usize i = 0; i < L.x.size(); ++i) L.p[i] = Vec4(L.x[i], L.w[i]);
        solve_contacts(k, 0.0f, 0.0f);
        for (usize i = 0; i < L.x.size(); ++i) {
            L.x[i] = Vec3(L.p[i]);
            if (!std::isfinite(L.x[i].x) || !std::isfinite(L.x[i].y) || !std::isfinite(L.x[i].z)) st.non_finite = true;
            const Vec3 p(inv * Vec4(L.x[i], 1.0f));
            L.local_vel[i] = (p - L.local_prev[i]) / f.dt;
            L.local_prev[i] = L.local[i] = p;
            if (L.w[i] > 0.0f) st.max_speed = (std::max)(st.max_speed, glm::length(L.local_vel[i]));
        }
    }
    if (st.non_finite) reset(f);
    st.ms = ms_since(t_start);
    return st;
}

void SewnXpbdGarment::push_out(u32 layer, std::span<const u32> hint, std::span<Vec3> points) const {
    const Layer& L = layers_[layer];
    const Mat4 inv = glm::inverse(root_);
    const f32 skin_gap = desc_.material.free_gap_m * 0.75f, cloth_gap = desc_.thickness_m * 0.75f;
    const auto lift = [](const SurfaceCollider& surface, u32 tri, Vec3& p, f32 gap, bool open) {
        if (tri == kNoContact) return false;
        SurfacePoint s = surface.at(p, tri, 1.0f);
        if (glm::dot(p - s.q, s.n) > gap + 0.006f) return false; // well clear next to its node: no search
        s = surface.at(p, surface.walk(p, tri, 1.0f), 1.0f);
        const f32 depth = gap - glm::dot(p - s.q, s.n);
        if (depth <= 0.0f || (open && s.border)) return false;
        p += s.n * depth;
        return true;
    };
    parallel_nodes(points.size(), [&](usize i) {
        const u32 node = hint[i];
        Vec3 p(root_ * Vec4(points[i], 1.0f));
        bool moved = !L.inner.empty() && lift(L.inner, L.inner_contact[node], p, cloth_gap, true);
        moved |= lift(body_, L.other_contact[node], p, skin_gap, false);
        moved |= lift(body_, L.contact[node], p, skin_gap, false);
        if (moved) points[i] = Vec3(inv * Vec4(p, 1.0f));
    });
}

void SewnXpbdGarment::sew(std::span<const Mat4> palette, usize k, u32 iterations, std::span<const u8> level) {
    constexpr f32 kSewCell = 0.06f, kMaxMove = 0.01f;
    pose_body(palette, Mat4(1.0f));
    body_.pose(skin_, kSewCell);
    body_.pose(skin_, kSewCell);
    Layer& L = layers_[k];
    const GarmentLayerDesc& D = desc_.layers[k];
    L.x = L.t0 = L.t1 = D.bind;
    L.w.assign(L.w.size(), 1.0f); // the openings find their place too; they are pinned afterwards
    color_links(k);
    if (D.inner >= 0) L.inner.pose(desc_.layers[static_cast<usize>(D.inner)].bind, kSewCell);
    for (u32 it = 0; it < iterations; ++it) {
        if (it % 5 == 0) {
            find_contacts(k);
        } else {
            walk_contacts(k, 1.0f);
        }
        L.prev = L.x;
        for (usize i = 0; i < L.x.size(); ++i) L.p[i] = Vec4(L.x[i], 1.0f);
        solve_links(k);
        for (usize i = 0; i < L.x.size(); ++i) {
            L.x[i] = L.prev[i] + cap_len(Vec3(L.p[i]) - L.prev[i], kMaxMove);
            if (level[i]) L.x[i].y = D.bind[i].y;
        }
        pose_contacts(k, 1.0f);
        for (usize i = 0; i < L.x.size(); ++i) L.p[i] = Vec4(L.x[i], 1.0f);
        solve_contacts(k, 0.0f, 0.0f);
        for (usize i = 0; i < L.x.size(); ++i) L.x[i] = Vec3(L.p[i]);
    }
    L.local = L.x;
}

void SewnXpbdGarment::mesh_normals(const GarmentLayerDesc& l, std::span<const Vec3> x, std::span<Vec3> out) {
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

} // namespace yr::animation::garment_detail
