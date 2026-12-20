// Item 196 (Phase C3): Detour queries (nearest point, straight path, surface moves, random points)
// and the flags-mode obstacle path (polygons under an obstacle footprint are switched off).

#include "nav_internal.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace yr::nav {

namespace {

thread_local u64* g_rng = nullptr;

float detour_frand() {
    static u64 fallback = 0x196;
    return random_unit(g_rng != nullptr ? *g_rng : fallback) * 0.99999f;
}

/// Separating-axis overlap of two convex XZ polygons.
[[nodiscard]] bool convex_overlap_xz(std::span<const Vec2> a, std::span<const Vec2> b) {
    for (const auto poly : {a, b}) {
        for (usize i = 0; i < poly.size(); ++i) {
            const Vec2 e = poly[(i + 1) % poly.size()] - poly[i];
            const Vec2 axis(-e.y, e.x);
            f32 amin = FLT_MAX, amax = -FLT_MAX, bmin = FLT_MAX, bmax = -FLT_MAX;
            for (const Vec2& p : a) {
                const f32 d = glm::dot(p, axis);
                amin = (std::min)(amin, d);
                amax = (std::max)(amax, d);
            }
            for (const Vec2& p : b) {
                const f32 d = glm::dot(p, axis);
                bmin = (std::min)(bmin, d);
                bmax = (std::max)(bmax, d);
            }
            if (amax <= bmin || bmax <= amin) return false;
        }
    }
    return true;
}

} // namespace

dtPolyRef NavMesh::Impl::nearest_ref(const Vec3& p, const Vec3& ext, Vec3& out) const {
    if (query == nullptr) return 0;
    dtPolyRef ref = 0;
    const f32 c[3] = {p.x, p.y, p.z};
    const f32 e[3] = {ext.x, ext.y, ext.z};
    f32 q[3] = {p.x, p.y, p.z};
    if (dtStatusFailed(query->findNearestPoly(c, e, &filter, &ref, q))) return 0;
    out = Vec3(q[0], q[1], q[2]);
    return ref;
}

void NavMesh::Impl::apply_flags() {
    flags_dirty = false;
    stats.disabled_polys = 0;
    if (mesh == nullptr) return;
    // Footprint of each obstacle in XZ, grown by the agent radius (what erosion would have cut).
    std::vector<std::array<Vec2, 4>> feet;
    std::vector<std::pair<f32, f32>> spans;
    for (const auto& [id, ob] : obstacles) {
        const auto c = box_corners(ob.box);
        // Bottom face corners (bit 1 clear) projected; grow outward from the footprint center.
        std::array<Vec2, 4> f{Vec2(c[0].x, c[0].z), Vec2(c[1].x, c[1].z), Vec2(c[5].x, c[5].z), Vec2(c[4].x, c[4].z)};
        Vec2 mid(0.0f);
        for (const Vec2& v : f) mid += v * 0.25f;
        for (Vec2& v : f) {
            const Vec2 d = v - mid;
            const f32 len = glm::length(d);
            if (len > 1e-5f) v += d / len * (cfg.agent_radius * 1.41421356f);
        }
        if (glm::cross(Vec3(f[1] - f[0], 0.0f), Vec3(f[2] - f[0], 0.0f)).z < 0.0f) std::swap(f[1], f[3]);
        feet.push_back(f);
        spans.emplace_back(ob.lo.y - cfg.agent_climb, ob.hi.y);
    }
    std::vector<Vec2> poly;
    for (i32 i = 0; i < mesh->getMaxTiles(); ++i) {
        const dtMeshTile* t = static_cast<const dtNavMesh*>(mesh)->getTile(i);
        if (t == nullptr || t->header == nullptr) continue;
        const dtPolyRef base = mesh->getPolyRefBase(t);
        for (i32 p = 0; p < t->header->polyCount; ++p) {
            const dtPoly& pl = t->polys[p];
            if (pl.getType() != DT_POLYTYPE_GROUND) continue;
            poly.clear();
            f32 ylo = FLT_MAX, yhi = -FLT_MAX;
            for (u32 v = 0; v < pl.vertCount; ++v) {
                const f32* q = &t->verts[pl.verts[v] * 3];
                poly.emplace_back(q[0], q[2]);
                ylo = (std::min)(ylo, q[1]);
                yhi = (std::max)(yhi, q[1]);
            }
            unsigned short flags = kPolyWalk;
            for (usize k = 0; k < feet.size(); ++k) {
                if (yhi < spans[k].first || ylo > spans[k].second) continue;
                if (convex_overlap_xz(poly, feet[k])) {
                    flags = 0;
                    break;
                }
            }
            mesh->setPolyFlags(base | static_cast<dtPolyRef>(p), flags);
            stats.disabled_polys += flags == 0 ? 1u : 0u;
        }
    }
}

std::optional<Vec3> NavMesh::nearest(const Vec3& p, const Vec3& extents) const {
    Vec3 out;
    if (impl_->nearest_ref(p, extents, out) == 0) return std::nullopt;
    return out;
}

NavPath NavMesh::find_path(const Vec3& start, const Vec3& end) const {
    const Impl& m = *impl_;
    NavPath out;
    Vec3 s, e;
    const dtPolyRef sref = m.nearest_ref(start, Vec3(1.0f, 2.0f, 1.0f), s);
    const dtPolyRef eref = m.nearest_ref(end, Vec3(1.0f, 2.0f, 1.0f), e);
    if (sref == 0 || eref == 0) return out;
    dtPolyRef polys[kMaxPathPolys];
    i32 npolys = 0;
    if (dtStatusFailed(m.query->findPath(sref, eref, &s.x, &e.x, &m.filter, polys, &npolys, kMaxPathPolys)) || npolys == 0) {
        return out;
    }
    out.found = true;
    out.complete = polys[npolys - 1] == eref;
    Vec3 goal = e;
    if (!out.complete) { // closest point on the last reachable polygon
        f32 q[3];
        if (dtStatusSucceed(m.query->closestPointOnPoly(polys[npolys - 1], &e.x, q, nullptr))) goal = Vec3(q[0], q[1], q[2]);
    }
    f32 straight[kMaxPathPolys * 3];
    i32 ncorners = 0;
    if (dtStatusFailed(m.query->findStraightPath(&s.x, &goal.x, polys, npolys, straight, nullptr, nullptr, &ncorners,
                                                  kMaxPathPolys))) {
        out.found = false;
        return out;
    }
    out.corners.reserve(static_cast<usize>(ncorners));
    for (i32 i = 0; i < ncorners; ++i) {
        out.corners.emplace_back(straight[i * 3], straight[i * 3 + 1], straight[i * 3 + 2]);
        if (i > 0) out.length_m += glm::length(out.corners[static_cast<usize>(i)] - out.corners[static_cast<usize>(i) - 1]);
    }
    return out;
}

Vec3 NavMesh::move_along_surface(const Vec3& from, const Vec3& to) const {
    const Impl& m = *impl_;
    Vec3 s;
    const dtPolyRef ref = m.nearest_ref(from, Vec3(0.5f, 2.0f, 0.5f), s);
    if (ref == 0) return from;
    f32 result[3];
    dtPolyRef visited[16];
    i32 nvisited = 0;
    if (dtStatusFailed(m.query->moveAlongSurface(ref, &s.x, &to.x, &m.filter, result, visited, &nvisited, 16)) ||
        nvisited == 0) {
        return s;
    }
    f32 h = result[1];
    if (dtStatusSucceed(m.query->getPolyHeight(visited[nvisited - 1], result, &h))) result[1] = h;
    return Vec3(result[0], result[1], result[2]);
}

std::optional<Vec3> NavMesh::random_point_around(const Vec3& center, f32 radius, u64& rng_state) const {
    const Impl& m = *impl_;
    Vec3 c;
    const dtPolyRef ref = m.nearest_ref(center, Vec3(1.0f, 2.0f, 1.0f), c);
    if (ref == 0) return std::nullopt;
    g_rng = &rng_state;
    dtPolyRef out_ref = 0;
    f32 pt[3];
    const dtStatus st = m.query->findRandomPointAroundCircle(ref, &c.x, radius, &m.filter, detour_frand, &out_ref, pt);
    g_rng = nullptr;
    if (dtStatusFailed(st) || out_ref == 0) return std::nullopt;
    return Vec3(pt[0], pt[1], pt[2]);
}

bool NavMesh::walkable_line(const Vec3& a, const Vec3& b) const {
    const Impl& m = *impl_;
    Vec3 s;
    const dtPolyRef ref = m.nearest_ref(a, Vec3(0.5f, 2.0f, 0.5f), s);
    if (ref == 0) return false;
    f32 t = 0.0f;
    f32 normal[3];
    dtPolyRef path[32];
    i32 npath = 0;
    if (dtStatusFailed(m.query->raycast(ref, &s.x, &b.x, &m.filter, &t, normal, path, &npath, 32))) return false;
    return t == FLT_MAX;
}

std::vector<Vec3> NavMesh::debug_triangles() const {
    const Impl& m = *impl_;
    std::vector<Vec3> out;
    if (m.mesh == nullptr) return out;
    for (i32 i = 0; i < m.mesh->getMaxTiles(); ++i) {
        const dtMeshTile* t = static_cast<const dtNavMesh*>(m.mesh)->getTile(i);
        if (t == nullptr || t->header == nullptr) continue;
        for (i32 p = 0; p < t->header->polyCount; ++p) {
            const dtPoly& pl = t->polys[p];
            if (pl.getType() != DT_POLYTYPE_GROUND || (pl.flags & kPolyWalk) == 0) continue;
            for (u32 v = 2; v < pl.vertCount; ++v) {
                for (const u32 k : {0u, v - 1, v}) {
                    const f32* q = &t->verts[pl.verts[k] * 3];
                    out.emplace_back(q[0], q[1], q[2]);
                }
            }
        }
    }
    return out;
}

} // namespace yr::nav
