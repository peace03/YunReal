// Phase I-1 / I-1b: sewing-pattern garments (pack:garment, `*.garment.json`): parsing, sewing onto the
// body and the static drape that the walk starts from.

#include "garment_internal.hpp"
#include "garment_sewn_solver.hpp"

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

[[nodiscard]] std::shared_ptr<const GarmentBodyMesh> body_surface(const CharacterRig& rig, const SkinnedMeshData& body) {
    auto out = std::make_shared<GarmentBodyMesh>();
    out->positions = body.positions;
    out->joints = body.joints;
    out->weights = body.weights;
    std::vector<u8> head_joint(rig.joint_count(), 0);
    out->arm_joint.assign(rig.joint_count(), 0);
    for (u32 j = 0; j < rig.joint_count(); ++j) {
        for (i32 p = static_cast<i32>(j); p >= 0; p = rig.parents()[static_cast<usize>(p)]) {
            const std::string_view name = rig.joints()[static_cast<usize>(p)].name;
            head_joint[j] |= name == "head" ? 1u : 0u;
            out->arm_joint[j] |= name.starts_with("upperarm") ? 1u : 0u;
        }
    }
    const auto share = [&](usize v, const std::vector<u8>& joints) {
        f32 w = 0.0f;
        for (int k = 0; k < 4; ++k) w += joints[body.joints[v][static_cast<usize>(k)]] ? body.weights[v][k] : 0.0f;
        return w > 0.5f;
    };
    std::vector<u8> head(body.positions.size());
    out->part.resize(body.positions.size());
    for (usize v = 0; v < body.positions.size(); ++v) {
        head[v] = share(v, head_joint) ? 1u : 0u;
        out->part[v] = share(v, out->arm_joint) ? 1u : 0u;
    }
    for (usize t = 0; t + 2 < body.indices.size(); t += 3) {
        const u32 a = body.indices[t], b = body.indices[t + 1], c = body.indices[t + 2];
        if (!head[a] && !head[b] && !head[c]) out->triangles.insert(out->triangles.end(), {a, b, c});
    }
    return out;
}

/// Skin weights from the nearest body vertices (the hanging arms only for sleeves), smoothed along the
/// cloth: a skirt or a loose hem must not jump from one leg to the other.
void bind_to_skin(const CharacterRig& rig, const SkinnedMeshData& body, const GarmentBodyMesh& surface, GarmentLayerDesc& L) {
    constexpr int kSmooth = 6;
    const i32 spine = rig.find("spine_02");
    const f32 waist = spine < 0 ? 0.0f : rig.rest_model()[static_cast<usize>(spine)][3].y;
    std::vector<u8> any(body.positions.size(), 1), trunk(body.positions.size());
    for (usize v = 0; v < trunk.size(); ++v) trunk[v] = surface.part[v] == 0 ? 1u : 0u;
    const usize n = L.bind.size();
    std::vector<std::map<u32, f32>> w(n), next;
    for (usize i = 0; i < n; ++i) garment_detail::nearest_weights(body, L.bind[i].y < waist ? trunk : any, L.bind[i], w[i]);
    for (auto& m : w) {
        f32 sum = 0.0f;
        for (const auto& [j, v] : m) sum += v;
        for (auto& [j, v] : m) v /= sum;
    }
    for (int it = 0; it < kSmooth; ++it) {
        next = w;
        for (const GarmentMeshLink& k : L.mesh_links) {
            if (k.family != 0) continue;
            for (const auto& [j, v] : w[k.j]) next[k.i][j] += v * 0.5f;
            for (const auto& [j, v] : w[k.i]) next[k.j][j] += v * 0.5f;
        }
        for (auto& m : next) {
            f32 sum = 0.0f;
            for (const auto& [j, v] : m) sum += v;
            std::erase_if(m, [&](const auto& e) { return e.second < 1e-3f * sum; });
            for (auto& [j, v] : m) v /= sum;
        }
        w.swap(next);
    }
    L.joints.resize(n);
    L.weights.resize(n);
    for (usize i = 0; i < n; ++i) garment_detail::top4(w[i], L.joints[i], L.weights[i]);
}

/// Seams welded, links with flat-pattern rest lengths, pins and anchors. The nodes stay on the panels.
[[nodiscard]] GarmentLayerDesc weld_pattern(const SewnPattern& p, const SewnGarmentParams& params, std::vector<u32>& node_of) {
    const u32 n = static_cast<u32>(p.positions.size());
    // Weld the seams.
    std::vector<u32> parent(n);
    std::iota(parent.begin(), parent.end(), 0u);
    for (const auto& s : p.seams) parent[root_of(parent, s[0])] = root_of(parent, s[1]);
    node_of.assign(n, 0);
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
        node_of[i] = static_cast<u32>(index[r]);
        L.bind[node_of[i]] += Vec3(p.positions[i][0], p.positions[i][1], p.positions[i][2]);
        count[node_of[i]] += 1.0f;
    }
    for (usize k = 0; k < L.bind.size(); ++k) L.bind[k] /= count[k];
    const u32 nodes = static_cast<u32>(L.bind.size());
    L.rows = 1;
    L.cols = nodes;
    L.closed = false;

    // Links: rest lengths from the flat panels; on a seam the shorter panel edge holds the length and the
    // longer one is gathered onto it.
    struct Accum {
        f32 rest = 0.0f;
        u32 count = 0;
        u8 family = 0;
        f32 limit = 0.0f;
    };
    std::map<u64, Accum> links;
    // Woven cloth gives least along the warp and most on the bias; in between by the angle of the link (Phase J-3b).
    const auto strain_limit = [&](u32 a, u32 b) {
        const Vec2 d(p.pattern_uv[a][0] - p.pattern_uv[b][0], p.pattern_uv[a][1] - p.pattern_uv[b][1]);
        const f32 u = d.x * d.x / (std::max)(glm::dot(d, d), 1e-12f), v = 1.0f - u;
        return p.strain_limit[0] * v * v + p.strain_limit[1] * u * u + p.strain_limit[2] * 2.0f * u * v;
    };
    const auto flat = [&](u32 a, u32 b) {
        return glm::length(Vec2(p.pattern_uv[a][0] - p.pattern_uv[b][0], p.pattern_uv[a][1] - p.pattern_uv[b][1]));
    };
    const auto add = [&](u32 a, u32 b, f32 rest, u8 family) {
        const u32 i = node_of[a], j = node_of[b];
        if (i == j || rest < 1e-5f) return;
        Accum& k = links[edge_key(i, j)];
        if (k.count > 0 && k.family < family) return; // a structural link wins over shear / bend
        if (k.count > 0 && k.family > family) k = {};
        k.rest = k.count > 0 ? (std::min)(k.rest, rest) : rest;
        ++k.count;
        k.family = family;
        k.limit = strain_limit(a, b);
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
            const u64 key = edge_key(node_of[a], node_of[b]);
            ++uses[key];
            if (const auto it = sides.find(key); it != sides.end()) {
                // Bend: both quads unfolded flat about the shared edge (also across a seam, where the panels differ).
                const Side& o = it->second;
                const bool same = node_of[o.a] == node_of[a];
                const auto uv = [&](u32 v) { return Vec2(p.pattern_uv[v][0], p.pattern_uv[v][1]); };
                const auto unfold = [&](u32 v, u32 end, u32 across) { // (along the edge from v, away from it)
                    const Vec2 e = uv(end) - uv(v), d = uv(across) - uv(v);
                    const f32 l = (std::max)(glm::length(e), 1e-9f);
                    return Vec2(glm::dot(d, e) / l, std::abs(d.x * e.y - d.y * e.x) / l);
                };
                const auto bend = [&](u32 u, Vec2 at_u, u32 other, Vec2 at_other) {
                    const u32 i = node_of[u], j = node_of[other];
                    const f32 rest = glm::length(Vec2(at_u.x - at_other.x, at_u.y + at_other.y));
                    if (i == j || rest < 1e-5f) return;
                    Accum& k = links[edge_key(i, j)];
                    if (k.count == 0) k = {rest, 1, u8{3}};
                };
                const u32 oa = same ? o.a : o.b, ob = same ? o.b : o.a, oua = same ? o.ua : o.ub, oub = same ? o.ub : o.ua;
                bend(s.ua, unfold(a, b, s.ua), oua, unfold(oa, ob, oua));
                bend(s.ub, unfold(b, a, s.ub), oub, unfold(ob, oa, oub));
            } else {
                sides.emplace(key, s);
            }
        }
        add(q[0], q[2], flat(q[0], q[2]), 2);
        add(q[1], q[3], flat(q[1], q[3]), 2);
        for (const std::array<u32, 3>& t : {std::array<u32, 3>{q[0], q[1], q[2]}, std::array<u32, 3>{q[0], q[2], q[3]}}) {
            const u32 a = node_of[t[0]], b = node_of[t[1]], c = node_of[t[2]];
            if (a != b && b != c && a != c) L.mesh_triangles.insert(L.mesh_triangles.end(), {a, b, c});
        }
    }
    for (const auto& [key, k] : links) {
        L.mesh_links.push_back({static_cast<u32>(key >> 32), static_cast<u32>(key), k.rest, k.family, k.limit});
    }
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
    L.pin.assign(nodes, 1.0f);
    if (p.reach_m.size() == n) { // a welded node takes its tightest anchor
        for (u32 i = 0; i < n; ++i) {
            if (p.reach_m[i] >= 0.0f) L.pin[node_of[i]] = (std::min)(L.pin[node_of[i]], p.reach_m[i] / params.reach_m);
        }
    }
    for (u32 i = 0; i < nodes; ++i) {
        if (boundary[i] && top[root_of(piece, i)].second == root_of(loop, i)) L.pin[i] = 0.0f;
    }
    return L;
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
    if ((!p.uvs.empty() && p.uvs.size() != n) || (!p.reach_m.empty() && p.reach_m.size() != n)) {
        return make_error(ErrorCode::InvalidArgument, "Garment uvs / reach_m must have one entry per vertex.");
    }
    for (const f32 v : p.strain_limit) {
        if (!(std::isfinite(v) && v >= 0.0f && v <= 1.0f)) return make_error(ErrorCode::InvalidArgument, "Garment strain_limit must be 0 .. 1.");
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
        if ((!p.uvs.empty() && !(std::isfinite(p.uvs[i][0]) && std::isfinite(p.uvs[i][1]))) || (!p.reach_m.empty() && !std::isfinite(p.reach_m[i]))) {
            return make_error(ErrorCode::InvalidArgument, "Garment uvs / reach_m must be finite.");
        }
    }
    return p;
}

Result<SewnGarment> build_sewn_garment(const CharacterRig& rig, const SkinnedMeshData& body,
                                       std::span<const SewnPattern> patterns, const SewnGarmentParams& params) {
    if (body.positions.empty() || patterns.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Sewn garment needs a body mesh and at least one pattern.");
    }
    if (!(params.reach_m > 0.0f)) return make_error(ErrorCode::InvalidArgument, "Sewn garment reach must be positive.");
    SewnGarment out;
    out.desc.body = body_surface(rig, body);
    out.desc.reach_m = params.reach_m;
    out.desc.thickness_m = 0.004f;
    out.desc.xpbd_substeps = 12;
    out.desc.xpbd_iterations = 4;
    out.desc.xpbd_damping = 3.0f;
    out.desc.material.free_gap_m = 0.004f;
    out.desc.material.friction = 0.35f;
    out.desc.material.compliance = {0.0f, 0.0f, 4.0f, 20.0f}; // cotton: hardly stretches, shears and folds easily
    out.node_of.resize(patterns.size());
    for (usize k = 0; k < patterns.size(); ++k) {
        out.desc.layers.push_back(weld_pattern(patterns[k], params, out.node_of[k]));
        out.desc.layers.back().inner = static_cast<i32>(k) - 1;
        bind_to_skin(rig, body, *out.desc.body, out.desc.layers.back());
        out.display.push_back(garment_detail::refine_sewn_layer(patterns[k], out.node_of[k], out.desc.layers.back()));
    }
    const std::vector<Mat4> rest(rig.joint_count(), Mat4(1.0f));
    for (usize k = 0; k < patterns.size(); ++k) {
        garment_detail::SewnXpbdGarment sewing(out.desc); // sees the finished inner layers
        std::vector<u8> level(out.desc.layers[k].bind.size(), 0);
        for (usize v = 0; v < patterns[k].reach_m.size(); ++v) level[out.node_of[k][v]] |= patterns[k].reach_m[v] == 0.0f ? 1u : 0u;
        sewing.sew(rest, k, params.sew_iterations, level);
        out.desc.layers[k].bind.assign(sewing.nodes(static_cast<u32>(k)).begin(), sewing.nodes(static_cast<u32>(k)).end());
        bind_to_skin(rig, body, *out.desc.body, out.desc.layers[k]);
    }
    if (auto r = garment_detail::relax_fit(rig, patterns, params, out); !r) return std::unexpected(r.error());
    if (params.drape_seconds > 0.0f) {
        garment_detail::SewnXpbdGarment hanging(out.desc);
        const GarmentFrame still{.palette = rest, .model = rig.rest_model(), .root_world = Mat4(1.0f), .wind_world = Vec3(0.0f)};
        for (f32 t = 0.0f; t < params.drape_seconds; t += still.dt) {
            if (hanging.step(still).non_finite) return make_error(ErrorCode::InvalidArgument, "Garment drape diverged.");
        }
        for (usize k = 0; k < patterns.size(); ++k) {
            const auto x = hanging.nodes(static_cast<u32>(k));
            out.desc.layers[k].bind.assign(x.begin(), x.end());
            bind_to_skin(rig, body, *out.desc.body, out.desc.layers[k]);
        }
    }
    return out;
}

} // namespace yr::animation
