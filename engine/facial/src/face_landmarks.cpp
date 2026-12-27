// Item 221 (Phase F2-a): landmarks of a closed head mesh. The mouth bag and the eye sockets are
// the only places in front of the head joint where the surface faces backwards, so clusters of
// back-facing vertices give the openings and their front-facing neighbours give the rims.

#include "face_internal.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace yr::facial::detail {

f32 Polyline::at(f32 x) const {
    if (pts.empty()) return 0.0f;
    if (x <= pts.front().x) return pts.front().y;
    if (x >= pts.back().x) return pts.back().y;
    const auto it = std::ranges::upper_bound(pts, x, {}, &Vec2::x);
    const Vec2 b = *it, a = *(it - 1);
    const f32 u = b.x > a.x ? (x - a.x) / (b.x - a.x) : 0.0f;
    return a.y + (b.y - a.y) * u;
}

Vec3 FaceFrame::to_local(const Vec3& p) const {
    const Vec3 d = p - origin;
    return {glm::dot(d, left), glm::dot(d, up), glm::dot(d, fwd)};
}

Vec3 FaceFrame::dir_to_world(const Vec3& d) const { return d.x * left + d.y * up + d.z * fwd; }

namespace {

/// Rim height curve: rim vertices binned by x, mean y per bin, sorted.
Polyline make_curve(const FaceModel& m, const std::vector<u32>& rim, f32 x0, f32 x1, u32 bins) {
    Polyline p;
    if (rim.empty() || x1 <= x0) return p;
    std::vector<f32> sy(bins, 0.0f), sx(bins, 0.0f);
    std::vector<u32> n(bins, 0);
    for (const u32 v : rim) {
        const Vec3 q = m.local[v];
        const u32 b = std::min(bins - 1, static_cast<u32>(std::max(0.0f, (q.x - x0) / (x1 - x0)) * static_cast<f32>(bins)));
        sy[b] += q.y;
        sx[b] += q.x;
        ++n[b];
    }
    for (u32 b = 0; b < bins; ++b) {
        if (n[b]) p.pts.push_back({sx[b] / static_cast<f32>(n[b]), sy[b] / static_cast<f32>(n[b])});
    }
    return p;
}

/// mouth_min_half_width > 0: the opening is the mouth. Only the front-most rim (the lip edge, not
/// the deep cavity) is kept, and the corners are placed at least that far from the centre: on a
/// low-poly closed mouth the cavity touches the lips only near the middle, so the rim alone
/// underestimates the mouth width.
void finish_opening(FaceModel& m, Opening& o, const std::vector<std::vector<u32>>& adj, f32 mouth_min_half_width) {
    const bool mouth = mouth_min_half_width > 0.0f;
    std::vector<u8> in_open(m.local.size(), 0);
    for (const u32 v : o.interior) in_open[v] = 1;
    std::vector<u8> is_rim(m.local.size(), 0);
    for (const u32 v : o.interior) {
        for (const u32 w : adj[v]) {
            if (!in_open[w] && !m.interior[w] && m.in_head[w] && m.local_normal[w].z > 0.0f && !is_rim[w]) {
                is_rim[w] = 1;
                o.rim.push_back(w);
            }
        }
    }
    if (o.rim.empty()) return;
    if (mouth) {
        f32 zf = -1e9f;
        for (const u32 v : o.rim) zf = std::max(zf, m.local[v].z);
        std::erase_if(o.rim, [&](u32 v) { return m.local[v].z < zf - 0.01f * m.scale; });
    }
    Vec3 c(0.0f);
    f32 x0 = 1e9f, x1 = -1e9f;
    u32 il = o.rim.front(), ir = o.rim.front();
    for (const u32 v : o.rim) {
        const Vec3 q = m.local[v];
        c += q;
        if (q.x > x1) x1 = q.x, il = v;
        if (q.x < x0) x0 = q.x, ir = v;
    }
    o.center = c / static_cast<f32>(o.rim.size());
    o.half_width = 0.5f * (x1 - x0);
    o.corner_left = m.local[il];
    o.corner_right = m.local[ir];
    if (mouth && o.half_width < mouth_min_half_width) {
        // Corner = front-facing head vertex nearest (in x, y) to the widened corner point.
        x0 = o.center.x - mouth_min_half_width;
        x1 = o.center.x + mouth_min_half_width;
        o.half_width = mouth_min_half_width;
        for (const f32 cx : {x0, x1}) {
            f32 best = 1e9f;
            Vec3 pick(cx, o.center.y, o.center.z);
            for (usize v = 0; v < m.local.size(); ++v) {
                const Vec3 q = m.local[v];
                if (!m.in_head[v] || m.interior[v] || m.local_normal[v].z < 0.3f || q.z < o.center.z - 0.03f * m.scale) continue;
                const f32 d = (q.x - cx) * (q.x - cx) + (q.y - o.center.y) * (q.y - o.center.y);
                if (d < best) best = d, pick = q;
            }
            (cx > o.center.x ? o.corner_left : o.corner_right) = Vec3(cx, o.center.y + 0.0015f * m.scale, pick.z);
        }
    }
    // Upper / lower split. Mouth: the lip edge curls into the cavity, so an upper-lip rim vertex
    // faces down and a lower-lip one faces up (robust where the slit is curved). Eyes: the centre
    // height.
    for (const u32 v : o.rim) {
        const bool upper = mouth ? m.local_normal[v].y < 0.0f : m.local[v].y >= o.center.y;
        (upper ? o.rim_upper : o.rim_lower).push_back(v);
    }
    if (mouth && (o.rim_upper.empty() || o.rim_lower.empty())) { // fallback: line between the corners
        o.rim_upper.clear();
        o.rim_lower.clear();
        for (const u32 v : o.rim) {
            const Vec3 q = m.local[v];
            const f32 u = x1 > x0 ? (q.x - x0) / (x1 - x0) : 0.5f;
            (q.y >= o.corner_right.y + (o.corner_left.y - o.corner_right.y) * u ? o.rim_upper : o.rim_lower).push_back(v);
        }
    }
    const u32 bins = mouth ? 10u : 8u;
    o.upper = make_curve(m, o.rim_upper, x0, x1, bins);
    o.lower = make_curve(m, o.rim_lower, x0, x1, bins);
    // pin both curves to the corners so they meet there
    o.upper.pts.insert(o.upper.pts.begin(), Vec2(x0, o.corner_right.y));
    o.upper.pts.push_back(Vec2(x1, o.corner_left.y));
    o.lower.pts.insert(o.lower.pts.begin(), Vec2(x0, o.corner_right.y));
    o.lower.pts.push_back(Vec2(x1, o.corner_left.y));
}

[[nodiscard]] Result<FaceModel> analyse_mesh(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices,
                                             std::span<const f32> head_weight, const FaceBuildParams& params) {
    const usize n = positions.size();
    if (n == 0 || normals.size() != n || head_weight.size() != n || indices.size() % 3 != 0) {
        return make_error(ErrorCode::InvalidArgument, "Face analysis needs positions, normals and head weights of the same size.");
    }
    FaceModel m;
    m.frame.origin = params.head_joint;
    m.frame.up = glm::normalize(params.up);
    m.frame.fwd = glm::normalize(params.forward - glm::dot(params.forward, m.frame.up) * m.frame.up);
    m.frame.left = glm::normalize(glm::cross(m.frame.up, m.frame.fwd));
    m.local.resize(n);
    m.local_normal.resize(n);
    m.head.assign(head_weight.begin(), head_weight.end());
    m.in_head.assign(n, 0);
    m.interior.assign(n, 0);
    f32 ymin = 1e9f, ymax = -1e9f, zmax = -1e9f, xmax = 0.0f;
    for (usize i = 0; i < n; ++i) {
        m.local[i] = m.frame.to_local(positions[i]);
        const Vec3 nn = normals[i];
        m.local_normal[i] = {glm::dot(nn, m.frame.left), glm::dot(nn, m.frame.up), glm::dot(nn, m.frame.fwd)};
        if (head_weight[i] >= params.head_weight_min) {
            m.in_head[i] = 1;
            ymin = std::min(ymin, m.local[i].y);
            ymax = std::max(ymax, m.local[i].y);
            zmax = std::max(zmax, m.local[i].z);
            xmax = std::max(xmax, std::abs(m.local[i].x));
        }
    }
    if (ymax <= ymin) return make_error(ErrorCode::InvalidArgument, "No head vertices (head weight threshold).");
    m.head_height = ymax - ymin;
    m.scale = m.head_height / 0.25f;

    std::vector<std::vector<u32>> adj(n);
    for (usize t = 0; t + 2 < indices.size(); t += 3) {
        for (u32 e = 0; e < 3; ++e) {
            const u32 a = indices[t + e], b = indices[t + (e + 1) % 3];
            if (a >= n || b >= n) return make_error(ErrorCode::InvalidArgument, "Face mesh index out of range.");
            adj[a].push_back(b);
            adj[b].push_back(a);
        }
    }
    // Cavity candidates: back-facing, in the front 35 % of the head depth.
    std::vector<u8> cand(n, 0);
    for (usize i = 0; i < n; ++i) {
        cand[i] = head_weight[i] > 0.3f && m.local_normal[i].z < -0.3f && m.local[i].z > 0.35f * zmax;
    }
    std::vector<std::vector<u32>> comps;
    std::vector<u8> seen(n, 0);
    for (usize s = 0; s < n; ++s) {
        if (!cand[s] || seen[s]) continue;
        std::vector<u32> comp, stack{static_cast<u32>(s)};
        seen[s] = 1;
        while (!stack.empty()) {
            const u32 v = stack.back();
            stack.pop_back();
            comp.push_back(v);
            for (const u32 w : adj[v]) {
                if (cand[w] && !seen[w]) seen[w] = 1, stack.push_back(w);
            }
        }
        if (comp.size() >= 8) comps.push_back(std::move(comp));
    }
    auto centroid = [&](const std::vector<u32>& c) {
        Vec3 s(0.0f);
        for (const u32 v : c) s += m.local[v];
        return s / static_cast<f32>(c.size());
    };
    // Eyes: the largest cluster on each side above the head's lower third; mouth: centred clusters
    // below the eyes.
    i32 best[2] = {-1, -1};
    for (usize c = 0; c < comps.size(); ++c) {
        const Vec3 q = centroid(comps[c]);
        if (std::abs(q.x) < 0.15f * xmax) continue;
        const u32 side = q.x > 0.0f ? 0u : 1u;
        if (best[side] < 0 || comps[c].size() > comps[static_cast<usize>(best[side])].size()) best[side] = static_cast<i32>(c);
    }
    if (best[0] < 0 || best[1] < 0) return make_error(ErrorCode::NotFound, "Face analysis: eye sockets not found.");
    const f32 eye_y = 0.5f * (centroid(comps[static_cast<usize>(best[0])]).y + centroid(comps[static_cast<usize>(best[1])]).y);
    for (usize c = 0; c < comps.size(); ++c) {
        const Vec3 q = centroid(comps[c]);
        if (std::abs(q.x) < 0.15f * xmax && q.y < eye_y - 0.2f * m.head_height) { // below the nostrils
            m.mouth.interior.insert(m.mouth.interior.end(), comps[c].begin(), comps[c].end());
        }
    }
    if (m.mouth.interior.empty()) return make_error(ErrorCode::NotFound, "Face analysis: mouth cavity not found.");
    for (u32 e = 0; e < 2; ++e) m.eye[e].interior = comps[static_cast<usize>(best[e])];
    for (const Opening* o : {&m.mouth, &m.eye[0], &m.eye[1]}) {
        for (const u32 v : o->interior) m.interior[v] = 1;
    }
    finish_opening(m, m.eye[0], adj, 0.0f);
    finish_opening(m, m.eye[1], adj, 0.0f);
    // Mouth width ~ 0.8 x interpupillary distance (anthropometric) when the rim is narrower.
    finish_opening(m, m.mouth, adj, 0.4f * std::abs(m.eye[0].center.x - m.eye[1].center.x));
    if (m.mouth.rim_upper.empty() || m.mouth.rim_lower.empty()) return make_error(ErrorCode::NotFound, "Face analysis: lip rims not found.");
    for (const Opening& e : m.eye) {
        if (e.rim_upper.empty() || e.rim_lower.empty()) return make_error(ErrorCode::NotFound, "Face analysis: eyelid rims not found.");
    }
    // Nose tip: front-most head vertex between mouth and eyes near the mid-plane. Chin: lowest
    // front-facing mid-plane vertex in front of the head joint.
    m.nose_tip = m.mouth.center;
    m.chin = m.mouth.center;
    const f32 mid = 0.06f * m.head_height;
    for (usize i = 0; i < n; ++i) {
        if (!m.in_head[i] || std::abs(m.local[i].x) > mid) continue;
        const Vec3 q = m.local[i];
        if (q.y > m.mouth.center.y && q.y < eye_y && q.z > m.nose_tip.z) m.nose_tip = q;
        if (q.y < m.chin.y && q.z > 0.3f * zmax && m.local_normal[i].z > 0.2f) m.chin = q;
    }
    // Jaw hinge (temporomandibular joint): behind the mouth by ~38 % of the head height, a little
    // above the mouth (anthropometric ratio, scaled by the head).
    m.pivot = Vec3(0.0f, m.mouth.center.y + 0.45f * (eye_y - m.mouth.center.y), m.mouth.center.z - 0.38f * m.head_height);
    return m;
}

/// Phase J-4: the vertices a refinement added join the openings their parents belong to.
void extend_opening(FaceModel& m, Opening& o, std::span<const std::array<u32, 2>> parents, bool mouth) {
    const usize first = m.local.size() - parents.size();
    std::vector<u8> side(m.local.size(), 0); // 1 upper, 2 lower rim
    for (const u32 v : o.rim_upper) side[v] = 1;
    for (const u32 v : o.rim_lower) side[v] = 2;
    for (usize k = 0; k < parents.size(); ++k) {
        const u32 v = static_cast<u32>(first + k);
        const u8 a = side[parents[k][0]], b = side[parents[k][1]];
        if (a == 0 || b == 0) continue;
        side[v] = a == b ? a : (mouth ? m.local_normal[v].y < 0.0f : m.local[v].y >= o.center.y) ? u8{1} : u8{2};
        o.rim.push_back(v);
        (side[v] == 1 ? o.rim_upper : o.rim_lower).push_back(v);
    }
    if (o.upper.pts.empty()) return;
    const Vec2 a = o.upper.pts.front(), b = o.upper.pts.back();
    for (const bool upper : {true, false}) {
        Polyline& line = upper ? o.upper : o.lower;
        line = make_curve(m, upper ? o.rim_upper : o.rim_lower, a.x, b.x, 24u);
        line.pts.insert(line.pts.begin(), a);
        line.pts.push_back(b);
    }
}

} // namespace

Result<FaceModel> analyse_face(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices,
                               std::span<const f32> head_weight, const FaceBuildParams& params) {
    const std::span<const std::array<u32, 2>> parents = params.refined_parents;
    if (parents.empty()) return analyse_mesh(positions, normals, indices, head_weight, params);
    const usize n = positions.size(), first = params.rest_normals.size();
    if (first == 0 || first + parents.size() != n || normals.size() != n || head_weight.size() != n) {
        return make_error(ErrorCode::InvalidArgument, "A refined face needs its source normals and two parents per added vertex.");
    }
    for (usize k = 0; k < parents.size(); ++k) {
        if (parents[k][0] >= first + k || parents[k][1] >= first + k) return make_error(ErrorCode::InvalidArgument, "A refined vertex must follow its parents.");
    }
    auto base = analyse_mesh(positions.first(first), params.rest_normals, params.rest_indices, head_weight.first(first), params);
    if (!base) return base;
    FaceModel& m = *base;
    m.local.resize(n);
    m.local_normal.resize(n);
    m.head.assign(head_weight.begin(), head_weight.end());
    m.in_head.resize(n, 0);
    m.interior.resize(n, 0);
    for (usize i = 0; i < n; ++i) {
        m.local[i] = m.frame.to_local(positions[i]);
        m.local_normal[i] = {glm::dot(normals[i], m.frame.left), glm::dot(normals[i], m.frame.up), glm::dot(normals[i], m.frame.fwd)};
        if (i < first) continue;
        const auto& p = parents[i - first];
        m.in_head[i] = head_weight[i] >= params.head_weight_min ? 1 : 0;
        m.interior[i] = m.interior[p[0]] != 0 && m.interior[p[1]] != 0 ? 1 : 0;
    }
    extend_opening(m, m.mouth, parents, true);
    extend_opening(m, m.eye[0], parents, false);
    extend_opening(m, m.eye[1], parents, false);
    return base;
}

} // namespace yr::facial::detail
