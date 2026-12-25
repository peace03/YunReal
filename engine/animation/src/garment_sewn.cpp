// Phase I-1: sewing-pattern garments (pack:garment, `*.garment.json`) on the XPBD garment solver.

#include "garment_internal.hpp"

#include <glaze/glaze.hpp>

#include <cmath>
#include <numeric>

namespace yr::animation {

namespace {

constexpr usize kMaxSewnVertices = 1u << 16;

[[nodiscard]] u32 root_of(std::vector<u32>& p, u32 i) {
    while (p[i] != i) i = p[i] = p[p[i]];
    return i;
}

[[nodiscard]] u64 edge_key(u32 a, u32 b) { return (static_cast<u64>((std::min)(a, b)) << 32) | (std::max)(a, b); }

/// Capsules around the bones: radius = a percentile (per bone) of the distance of the vertices each bone dominates.
[[nodiscard]] std::vector<GarmentCapsuleDesc> body_capsules(const CharacterRig& rig, const SkinnedMeshData& body) {
    constexpr std::array<std::pair<const char*, const char*>, 13> kBones{{
        {"pelvis", "spine_02"}, {"spine_02", "spine_03"}, {"spine_03", "neck_01"}, {"neck_01", "head"},
        {"upperarm_l", "lowerarm_l"}, {"lowerarm_l", "hand_l"}, {"upperarm_r", "lowerarm_r"}, {"lowerarm_r", "hand_r"},
        {"thigh_l", "calf_l"}, {"calf_l", "foot_l"}, {"thigh_r", "calf_r"}, {"calf_r", "foot_r"},
        {"clavicle_l", "upperarm_l"}}};
    std::vector<GarmentCapsuleDesc> out;
    for (const auto& [from, to] : kBones) {
        const i32 a = rig.find(from), b = rig.find(to);
        if (a < 0 || b < 0) continue;
        const Vec3 pa(rig.rest_model()[static_cast<usize>(a)][3]), pb(rig.rest_model()[static_cast<usize>(b)][3]);
        const Vec3 ab = pb - pa;
        const f32 len2 = (std::max)(glm::dot(ab, ab), 1e-9f);
        std::vector<f32> near_a, near_b;
        for (usize v = 0; v < body.positions.size(); ++v) {
            int best = 0;
            for (int k = 1; k < 4; ++k) best = body.weights[v][k] > body.weights[v][best] ? k : best;
            u32 j = body.joints[v][static_cast<usize>(best)];
            if (rig.joints()[j].name.find("twist") != std::string::npos) j = static_cast<u32>(rig.parents()[j]);
            if (j != static_cast<u32>(a)) continue;
            const f32 t = glm::dot(body.positions[v] - pa, ab) / len2;
            if (t < -0.1f || t > 1.1f) continue;
            const f32 d = glm::length(body.positions[v] - (pa + ab * std::clamp(t, 0.0f, 1.0f)));
            (t < 0.5f ? near_a : near_b).push_back(d);
        }
        const std::string_view bone(from);
        const usize percentile = bone == "thigh_l" || bone == "thigh_r" || bone == "calf_l" || bone == "calf_r" ? 80
                                 : bone.starts_with("upperarm") || bone.starts_with("lowerarm")                 ? 45
                                                                                                                : 65;
        const auto radius = [percentile](std::vector<f32>& d, f32 fallback) {
            if (d.size() < 8) return fallback;
            const usize k = d.size() * percentile / 100;
            std::nth_element(d.begin(), d.begin() + static_cast<std::ptrdiff_t>(k), d.end());
            return d[k];
        };
        const f32 ra = radius(near_a, 0.04f);
        out.push_back({static_cast<u32>(a), static_cast<u32>(b), ra, radius(near_b, ra)});
    }
    return out;
}

/// The "sewing" step: patterns place their panels apart, so pull the welded panels to their flat-pattern
/// lengths around the rest-pose body before anything is bound to the skin.
void assemble(const CharacterRig& rig, const SkinnedMeshData& body, std::span<const GarmentCapsuleDesc> capsules,
              std::span<const GarmentMeshLink> links, std::span<Vec3> x) {
    constexpr int kIterations = 400;
    constexpr f32 kMarginM = 0.012f, kNearM = 0.05f;
    std::vector<i32> nearest(x.size(), -1); // body vertex under each node, refreshed for the last passes
    for (int it = 0; it < kIterations; ++it) {
        if (body.normals.size() == body.positions.size() && it >= kIterations - 100 && it % 20 == 0) {
            for (usize i = 0; i < x.size(); ++i) {
                f32 best = kNearM * kNearM;
                nearest[i] = -1;
                for (usize v = 0; v < body.positions.size(); ++v) {
                    const Vec3 d = x[i] - body.positions[v];
                    if (const f32 d2 = glm::dot(d, d); d2 < best) best = d2, nearest[i] = static_cast<i32>(v);
                }
            }
        }
        for (const GarmentMeshLink& k : links) {
            const Vec3 d = x[k.j] - x[k.i];
            const f32 len = glm::length(d);
            if (len < 1e-9f) continue;
            const Vec3 corr = d * ((len - k.rest) / len * (k.family == 0 ? 0.5f : 0.15f));
            x[k.i] += corr;
            x[k.j] -= corr;
        }
        for (Vec3& p : x) {
            for (const GarmentCapsuleDesc& c : capsules) {
                const Vec3 a(rig.rest_model()[c.joint_a][3]), ab = Vec3(rig.rest_model()[c.joint_b][3]) - a;
                const f32 t = std::clamp(glm::dot(p - a, ab) / (std::max)(glm::dot(ab, ab), 1e-9f), 0.0f, 1.0f);
                const f32 r = c.radius_a + (c.radius_b - c.radius_a) * t + kMarginM;
                const Vec3 d = p - (a + ab * t);
                const f32 dist = glm::length(d);
                if (dist < r && dist > 1e-7f) p = a + ab * t + d * (r / dist);
            }
        }
        for (usize i = 0; i < x.size(); ++i) { // the skin itself: capsules cannot follow a chest or hips
            if (nearest[i] < 0) continue;
            const usize v = static_cast<usize>(nearest[i]);
            const f32 height = glm::dot(x[i] - body.positions[v], body.normals[v]);
            if (height < kMarginM) x[i] += body.normals[v] * (kMarginM - height);
        }
    }
}

} // namespace

Result<SewnPattern> parse_sewn_pattern(std::string_view json) {
    SewnPattern p;
    const std::string text(json);
    if (auto ec = glz::read<glz::opts{.error_on_unknown_keys = false}>(p, text); ec) {
        return make_error(ErrorCode::ParseError, "Invalid .garment.json.", glz::format_error(ec, text));
    }
    const usize n = p.positions.size();
    if (n == 0 || n > kMaxSewnVertices || p.pattern_uv.size() != n || p.quads.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Garment needs 1..65536 vertices with pattern_uv and quads.");
    }
    for (const auto& q : p.quads) {
        for (const u32 i : q) {
            if (i >= n) return make_error(ErrorCode::InvalidArgument, "Garment quad index out of range.");
        }
    }
    for (const auto& s : p.seams) {
        if (s[0] >= n || s[1] >= n) return make_error(ErrorCode::InvalidArgument, "Garment seam index out of range.");
    }
    for (usize i = 0; i < n; ++i) {
        for (const f32 v : {p.positions[i][0], p.positions[i][1], p.positions[i][2], p.pattern_uv[i][0], p.pattern_uv[i][1]}) {
            if (!std::isfinite(v) || std::abs(v) > 100.0f) {
                return make_error(ErrorCode::InvalidArgument, "Garment vertex not finite / within 100 m.");
            }
        }
    }
    return p;
}

Result<SewnGarment> build_sewn_garment(const CharacterRig& rig, const SkinnedMeshData& body, const SewnPattern& p,
                                       const SewnGarmentParams& params) {
    if (body.positions.empty()) return make_error(ErrorCode::InvalidArgument, "Sewn garment needs a body mesh.");
    const u32 n = static_cast<u32>(p.positions.size());
    // Weld the seams.
    std::vector<u32> parent(n);
    std::iota(parent.begin(), parent.end(), 0u);
    for (const auto& s : p.seams) parent[root_of(parent, s[0])] = root_of(parent, s[1]);
    SewnGarment out;
    out.node_of.assign(n, 0);
    std::vector<i32> index(n, -1);
    GarmentLayerDesc L;
    L.name = p.name;
    std::vector<f32> count;
    for (u32 i = 0; i < n; ++i) {
        const u32 r = root_of(parent, i);
        if (index[r] < 0) {
            index[r] = static_cast<i32>(L.bind.size());
            L.bind.emplace_back(0.0f);
            count.push_back(0.0f);
        }
        out.node_of[i] = static_cast<u32>(index[r]);
        L.bind[out.node_of[i]] += Vec3(p.positions[i][0], p.positions[i][1], p.positions[i][2]);
        count[out.node_of[i]] += 1.0f;
    }
    for (usize k = 0; k < L.bind.size(); ++k) L.bind[k] /= count[k];
    const u32 nodes = static_cast<u32>(L.bind.size());
    L.rows = 1;
    L.cols = nodes;
    L.closed = false;

    // Links: rest lengths from the flat panels; a link shared by two panels gets their mean.
    struct Accum {
        f32 rest = 0.0f;
        u32 count = 0;
        u8 family = 0;
    };
    std::map<u64, Accum> links;
    const auto flat = [&](u32 a, u32 b) {
        return glm::length(Vec2(p.pattern_uv[a][0] - p.pattern_uv[b][0], p.pattern_uv[a][1] - p.pattern_uv[b][1]));
    };
    const auto add = [&](u32 a, u32 b, f32 rest, u8 family) {
        const u32 i = out.node_of[a], j = out.node_of[b];
        if (i == j || rest < 1e-5f) return;
        Accum& k = links[edge_key(i, j)];
        if (k.count > 0 && k.family < family) return; // a structural link wins over shear / bend
        if (k.count > 0 && k.family > family) k = {};
        k.rest += rest;
        ++k.count;
        k.family = family;
    };
    struct Side {
        u32 a, b, ua, ub; ///< edge a-b and the quad's vertices across from a and b
    };
    std::map<u64, Side> sides;
    std::map<u64, u32> uses;
    for (const auto& q : p.quads) {
        for (u32 e = 0; e < 4; ++e) {
            const u32 a = q[e], b = q[(e + 1) % 4];
            add(a, b, flat(a, b), 0);
            const Side s{a, b, q[(e + 3) % 4], q[(e + 2) % 4]};
            const u64 key = edge_key(out.node_of[a], out.node_of[b]);
            ++uses[key];
            if (const auto it = sides.find(key); it != sides.end()) {
                // Bend: straight across the shared edge.
                const Side& o = it->second;
                const bool same = out.node_of[o.a] == out.node_of[a];
                const u32 oa = same ? o.ua : o.ub, ob = same ? o.ub : o.ua;
                const auto bend = [&](u32 u, u32 mid, u32 other_u, u32 other_mid) {
                    const u32 i = out.node_of[u], j = out.node_of[other_u];
                    const f32 rest = flat(u, mid) + flat(other_u, other_mid);
                    if (i == j || rest < 1e-5f) return;
                    Accum& k = links[edge_key(i, j)];
                    if (k.count == 0) k = {rest, 1, u8{3}};
                };
                bend(s.ua, a, oa, same ? o.a : o.b);
                bend(s.ub, b, ob, same ? o.b : o.a);
            } else {
                sides.emplace(key, s);
            }
        }
        add(q[0], q[2], flat(q[0], q[2]), 2);
        add(q[1], q[3], flat(q[1], q[3]), 2);
        for (const std::array<u32, 3>& t : {std::array<u32, 3>{q[0], q[1], q[2]}, std::array<u32, 3>{q[0], q[2], q[3]}}) {
            const u32 a = out.node_of[t[0]], b = out.node_of[t[1]], c = out.node_of[t[2]];
            if (a != b && b != c && a != c) L.mesh_triangles.insert(L.mesh_triangles.end(), {a, b, c});
        }
    }
    for (const auto& [key, k] : links) {
        L.mesh_links.push_back({static_cast<u32>(key >> 32), static_cast<u32>(key), k.rest / static_cast<f32>(k.count), k.family});
    }
    out.desc.capsules = body_capsules(rig, body);
    assemble(rig, body, out.desc.capsules, L.mesh_links, L.bind);

    // Pins: of each connected piece's openings (boundary loops), the highest one follows the skin.
    std::vector<u32> piece(nodes), loop(nodes);
    std::iota(piece.begin(), piece.end(), 0u);
    std::iota(loop.begin(), loop.end(), 0u);
    std::vector<u8> boundary(nodes, 0);
    for (const GarmentMeshLink& k : L.mesh_links) piece[root_of(piece, k.i)] = root_of(piece, k.j);
    for (const auto& [key, c] : uses) {
        const u32 a = static_cast<u32>(key >> 32), b = static_cast<u32>(key);
        if (c != 1 || a == b) continue;
        boundary[a] = boundary[b] = 1;
        loop[root_of(loop, a)] = root_of(loop, b);
    }
    std::map<u32, std::pair<f32, u32>> loop_y; // loop root -> (sum y, count)
    for (u32 i = 0; i < nodes; ++i) {
        if (!boundary[i]) continue;
        auto& s = loop_y[root_of(loop, i)];
        s.first += L.bind[i].y;
        ++s.second;
    }
    std::map<u32, std::pair<f32, u32>> top; // piece root -> (mean y, loop root)
    for (const auto& [l, s] : loop_y) {
        const f32 y = s.first / static_cast<f32>(s.second);
        const u32 pc = root_of(piece, l);
        if (const auto it = top.find(pc); it == top.end() || y > it->second.first) top[pc] = {y, l};
    }
    L.pin.assign(nodes, params.free_pin);
    for (u32 i = 0; i < nodes; ++i) {
        if (boundary[i] && top[root_of(piece, i)].second == root_of(loop, i)) L.pin[i] = 0.0f;
    }

    const std::vector<u8> all(body.positions.size(), 1);
    L.joints.resize(nodes);
    L.weights.resize(nodes);
    for (u32 i = 0; i < nodes; ++i) {
        std::map<u32, f32> w;
        garment_detail::nearest_weights(body, all, L.bind[i], w);
        garment_detail::top4(w, L.joints[i], L.weights[i]);
    }
    out.desc.reach_m = params.reach_m;
    out.desc.layers.push_back(std::move(L));
    return out;
}

} // namespace yr::animation
