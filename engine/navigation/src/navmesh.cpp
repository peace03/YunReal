// Item 196 (Phase C3): tiled Recast navigation mesh build and dynamic obstacle tile rebuild.
// Pipeline per tile follows the Recast sample TileMesh: rasterize the triangles overlapping the
// tile (+ border), filter, compact, erode by the agent radius, watershed regions, contours, polygon
// and detail meshes, then swap the tile in the Detour mesh. Obstacles are rasterized as solid,
// never-walkable boxes into the tiles they overlap.

#include "nav_internal.hpp"

#include <DetourNavMeshBuilder.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace yr::nav {

namespace {

[[nodiscard]] f64 ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

[[nodiscard]] bool overlap(const Vec3& alo, const Vec3& ahi, const Vec3& blo, const Vec3& bhi) {
    return alo.x <= bhi.x && ahi.x >= blo.x && alo.y <= bhi.y && ahi.y >= blo.y && alo.z <= bhi.z && ahi.z >= blo.z;
}

[[nodiscard]] u32 next_pow2(u32 v) {
    u32 p = 1;
    while (p < v) p <<= 1;
    return p;
}

[[nodiscard]] u32 ilog2(u32 v) {
    u32 r = 0;
    while ((v >>= 1) != 0) ++r;
    return r;
}

[[nodiscard]] bool same_box(const NavBox& a, const NavBox& b) {
    // Below half a voxel-ish step the rebuilt tile would come out (nearly) the same: skip it.
    constexpr f32 kMove = 0.05f;
    if (glm::length(a.center - b.center) > kMove || glm::length(a.half_extents - b.half_extents) > kMove) return false;
    return std::abs(glm::dot(a.rotation, b.rotation)) > 0.99976f; // ~2.5 deg
}

} // namespace

std::array<Vec3, 8> box_corners(const NavBox& b) {
    const Mat3 r = glm::mat3_cast(b.rotation);
    std::array<Vec3, 8> c{};
    for (u32 i = 0; i < 8; ++i) {
        const Vec3 s((i & 1) ? 1.0f : -1.0f, (i & 2) ? 1.0f : -1.0f, (i & 4) ? 1.0f : -1.0f);
        c[i] = b.center + r * (s * b.half_extents);
    }
    return c;
}

void box_bounds(const NavBox& b, Vec3& lo, Vec3& hi) {
    lo = Vec3(1e30f);
    hi = Vec3(-1e30f);
    for (const Vec3& p : box_corners(b)) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
}

void append_box_triangles(const NavBox& b, std::vector<f32>& verts, std::vector<i32>& tris) {
    // Faces as corner quads (bit 0 = x, 1 = y, 2 = z), wound and then fixed to face outward.
    static constexpr std::array<std::array<i32, 4>, 6> kFaces{{
        {0, 2, 6, 4}, {1, 5, 7, 3}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 6, 7, 5}}};
    const auto c = box_corners(b);
    const i32 base = static_cast<i32>(verts.size() / 3);
    for (const Vec3& p : c) {
        verts.insert(verts.end(), {p.x, p.y, p.z});
    }
    for (const auto& f : kFaces) {
        for (const auto& t : {std::array<i32, 3>{f[0], f[1], f[2]}, std::array<i32, 3>{f[0], f[2], f[3]}}) {
            const Vec3 n = glm::cross(c[t[1]] - c[t[0]], c[t[2]] - c[t[0]]);
            const Vec3 mid = (c[t[0]] + c[t[1]] + c[t[2]]) / 3.0f;
            const bool outward = glm::dot(n, mid - b.center) >= 0.0f;
            tris.insert(tris.end(), {base + t[0], base + (outward ? t[1] : t[2]), base + (outward ? t[2] : t[1])});
        }
    }
}

NavMesh::Impl::Impl() {
    filter.setIncludeFlags(kPolyWalk);
    filter.setExcludeFlags(0);
}

NavMesh::Impl::~Impl() { destroy(); }

void NavMesh::Impl::destroy() noexcept {
    if (query != nullptr) dtFreeNavMeshQuery(query);
    if (mesh != nullptr) dtFreeNavMesh(mesh);
    query = nullptr;
    mesh = nullptr;
}

void NavMesh::Impl::mark_dirty(const Vec3& lo, const Vec3& hi) {
    if (mode == RebuildMode::flags) {
        flags_dirty = true;
        return;
    }
    if (mode == RebuildMode::full) {
        std::fill(dirty.begin(), dirty.end(), u8{1});
        return;
    }
    // The tile build reads geometry up to the border (agent radius + 3 cells) past its edge.
    const f32 pad = (std::ceil(cfg.agent_radius / cfg.cell_size) + 3.0f) * cfg.cell_size;
    const i32 x0 = std::clamp(static_cast<i32>(std::floor((lo.x - pad - bmin.x) / tile_world)), 0, tiles_x - 1);
    const i32 x1 = std::clamp(static_cast<i32>(std::floor((hi.x + pad - bmin.x) / tile_world)), 0, tiles_x - 1);
    const i32 z0 = std::clamp(static_cast<i32>(std::floor((lo.z - pad - bmin.z) / tile_world)), 0, tiles_z - 1);
    const i32 z1 = std::clamp(static_cast<i32>(std::floor((hi.z + pad - bmin.z) / tile_world)), 0, tiles_z - 1);
    for (i32 z = z0; z <= z1; ++z) {
        for (i32 x = x0; x <= x1; ++x) dirty[static_cast<usize>(z * tiles_x + x)] = 1;
    }
}

f64 NavMesh::Impl::rebuild_tile(i32 tx, i32 tz, bool with_obstacles) {
    const auto t0 = std::chrono::steady_clock::now();
    rcConfig c{};
    c.cs = cfg.cell_size;
    c.ch = cfg.cell_height;
    c.walkableSlopeAngle = cfg.max_slope_deg;
    c.walkableHeight = static_cast<i32>(std::ceil(cfg.agent_height / c.ch));
    c.walkableClimb = static_cast<i32>(std::floor(cfg.agent_climb / c.ch));
    c.walkableRadius = static_cast<i32>(std::ceil(cfg.agent_radius / c.cs));
    c.maxEdgeLen = static_cast<i32>(cfg.max_edge_len_m / c.cs);
    c.maxSimplificationError = cfg.max_simplification_error;
    c.minRegionArea = static_cast<i32>(cfg.min_region_size * cfg.min_region_size);
    c.mergeRegionArea = static_cast<i32>(cfg.merge_region_size * cfg.merge_region_size);
    c.maxVertsPerPoly = DT_VERTS_PER_POLYGON;
    c.tileSize = tile_cells;
    c.borderSize = c.walkableRadius + 3;
    c.width = c.tileSize + c.borderSize * 2;
    c.height = c.tileSize + c.borderSize * 2;
    c.detailSampleDist = cfg.detail_sample_dist < 0.9f ? 0.0f : c.cs * cfg.detail_sample_dist;
    c.detailSampleMaxError = c.ch * cfg.detail_sample_max_error;
    c.bmin[0] = bmin.x + static_cast<f32>(tx) * tile_world - static_cast<f32>(c.borderSize) * c.cs;
    c.bmin[1] = bmin.y;
    c.bmin[2] = bmin.z + static_cast<f32>(tz) * tile_world - static_cast<f32>(c.borderSize) * c.cs;
    c.bmax[0] = bmin.x + static_cast<f32>(tx + 1) * tile_world + static_cast<f32>(c.borderSize) * c.cs;
    c.bmax[1] = bmax.y;
    c.bmax[2] = bmin.z + static_cast<f32>(tz + 1) * tile_world + static_cast<f32>(c.borderSize) * c.cs;
    const Vec3 tlo(c.bmin[0], c.bmin[1], c.bmin[2]);
    const Vec3 thi(c.bmax[0], c.bmax[1], c.bmax[2]);

    // Gather the static chunks and obstacles under this tile.
    tile_verts.clear();
    tile_tris.clear();
    tile_areas.clear();
    for (const Chunk& ch : chunks) {
        if (!overlap(ch.lo, ch.hi, tlo, thi)) continue;
        for (u32 t = ch.first_tri; t < ch.first_tri + ch.count; ++t) {
            const i32 base = static_cast<i32>(tile_verts.size() / 3);
            for (u32 k = 0; k < 3; ++k) {
                const i32 v = tris[t * 3 + k];
                tile_verts.insert(tile_verts.end(), {verts[v * 3], verts[v * 3 + 1], verts[v * 3 + 2]});
                tile_tris.push_back(base + static_cast<i32>(k));
            }
        }
    }
    const i32 static_tris = static_cast<i32>(tile_tris.size() / 3);
    tile_areas.assign(static_cast<usize>(static_tris), RC_NULL_AREA);
    rcMarkWalkableTriangles(&ctx, c.walkableSlopeAngle, tile_verts.data(), static_cast<i32>(tile_verts.size() / 3),
                            tile_tris.data(), static_tris, tile_areas.data());
    if (with_obstacles) {
        for (const auto& [id, ob] : obstacles) {
            if (!overlap(ob.lo, ob.hi, tlo, thi)) continue;
            append_box_triangles(ob.box, tile_verts, tile_tris); // solid, never walkable
        }
        tile_areas.resize(tile_tris.size() / 3, RC_NULL_AREA);
    }

    const dtTileRef old = mesh->getTileRefAt(tx, tz, 0);
    if (old != 0) mesh->removeTile(old, nullptr, nullptr);
    if (tile_tris.empty()) return ms_since(t0);

    rcHeightfield* solid = rcAllocHeightfield();
    rcCompactHeightfield* chf = nullptr;
    rcContourSet* cset = nullptr;
    rcPolyMesh* pmesh = nullptr;
    rcPolyMeshDetail* dmesh = nullptr;
    unsigned char* data = nullptr;
    i32 data_size = 0;
    bool ok = solid != nullptr && rcCreateHeightfield(&ctx, *solid, c.width, c.height, c.bmin, c.bmax, c.cs, c.ch);
    ok = ok && rcRasterizeTriangles(&ctx, tile_verts.data(), static_cast<i32>(tile_verts.size() / 3), tile_tris.data(),
                                    tile_areas.data(), static_cast<i32>(tile_tris.size() / 3), *solid, c.walkableClimb);
    if (ok) {
        rcFilterLowHangingWalkableObstacles(&ctx, c.walkableClimb, *solid);
        rcFilterLedgeSpans(&ctx, c.walkableHeight, c.walkableClimb, *solid);
        rcFilterWalkableLowHeightSpans(&ctx, c.walkableHeight, *solid);
        chf = rcAllocCompactHeightfield();
        ok = chf != nullptr && rcBuildCompactHeightfield(&ctx, c.walkableHeight, c.walkableClimb, *solid, *chf);
    }
    ok = ok && rcErodeWalkableArea(&ctx, c.walkableRadius, *chf);
    ok = ok && rcBuildDistanceField(&ctx, *chf);
    ok = ok && rcBuildRegions(&ctx, *chf, c.borderSize, c.minRegionArea, c.mergeRegionArea);
    if (ok) {
        cset = rcAllocContourSet();
        ok = cset != nullptr && rcBuildContours(&ctx, *chf, c.maxSimplificationError, c.maxEdgeLen, *cset);
    }
    if (ok && cset->nconts > 0) {
        pmesh = rcAllocPolyMesh();
        ok = pmesh != nullptr && rcBuildPolyMesh(&ctx, *cset, c.maxVertsPerPoly, *pmesh);
        dmesh = ok ? rcAllocPolyMeshDetail() : nullptr;
        ok = ok && dmesh != nullptr &&
             rcBuildPolyMeshDetail(&ctx, *pmesh, *chf, c.detailSampleDist, c.detailSampleMaxError, *dmesh);
        if (ok && pmesh->npolys > 0 && pmesh->nverts < 0xffff) {
            for (i32 i = 0; i < pmesh->npolys; ++i) {
                if (pmesh->areas[i] == RC_WALKABLE_AREA) pmesh->flags[i] = kPolyWalk;
            }
            dtNavMeshCreateParams p{};
            p.verts = pmesh->verts;
            p.vertCount = pmesh->nverts;
            p.polys = pmesh->polys;
            p.polyAreas = pmesh->areas;
            p.polyFlags = pmesh->flags;
            p.polyCount = pmesh->npolys;
            p.nvp = pmesh->nvp;
            p.detailMeshes = dmesh->meshes;
            p.detailVerts = dmesh->verts;
            p.detailVertsCount = dmesh->nverts;
            p.detailTris = dmesh->tris;
            p.detailTriCount = dmesh->ntris;
            p.walkableHeight = cfg.agent_height;
            p.walkableRadius = cfg.agent_radius;
            p.walkableClimb = cfg.agent_climb;
            p.tileX = tx;
            p.tileY = tz;
            p.tileLayer = 0;
            std::memcpy(p.bmin, pmesh->bmin, sizeof(p.bmin));
            std::memcpy(p.bmax, pmesh->bmax, sizeof(p.bmax));
            p.cs = c.cs;
            p.ch = c.ch;
            p.buildBvTree = true;
            if (dtCreateNavMeshData(&p, &data, &data_size) &&
                dtStatusFailed(mesh->addTile(data, data_size, DT_TILE_FREE_DATA, 0, nullptr))) {
                dtFree(data);
            }
        }
    }
    rcFreePolyMeshDetail(dmesh);
    rcFreePolyMesh(pmesh);
    rcFreeContourSet(cset);
    rcFreeCompactHeightfield(chf);
    rcFreeHeightField(solid);
    const f64 ms = ms_since(t0);
    stats.max_tile_ms = (std::max)(stats.max_tile_ms, ms);
    return ms;
}

NavMesh::NavMesh() : impl_(std::make_unique<Impl>()) {}
NavMesh::~NavMesh() = default;
NavMesh::NavMesh(NavMesh&&) noexcept = default;
NavMesh& NavMesh::operator=(NavMesh&&) noexcept = default;

Result<void> NavMesh::build(const NavConfig& config, std::span<const NavBox> statics,
                            std::span<const Vec3> tri_vertices, std::span<const u32> tri_indices) {
    Impl& m = *impl_;
    const auto t0 = std::chrono::steady_clock::now();
    m.destroy();
    m.cfg = config;
    if (!(config.cell_size > 0.01f && config.cell_height > 0.005f && config.tile_size_m >= config.cell_size * 8.0f)) {
        return make_error(ErrorCode::InvalidArgument, "nav: bad cell / tile size");
    }
    m.verts.clear();
    m.tris.clear();
    m.chunks.clear();
    for (const NavBox& b : statics) {
        Impl::Chunk ch;
        box_bounds(b, ch.lo, ch.hi);
        ch.first_tri = static_cast<u32>(m.tris.size() / 3);
        append_box_triangles(b, m.verts, m.tris);
        ch.count = static_cast<u32>(m.tris.size() / 3) - ch.first_tri;
        m.chunks.push_back(ch);
    }
    // Extra triangle soup in chunks of 64 triangles.
    const u32 base = static_cast<u32>(m.verts.size() / 3);
    for (const Vec3& v : tri_vertices) m.verts.insert(m.verts.end(), {v.x, v.y, v.z});
    for (usize t = 0; t + 2 < tri_indices.size(); t += 3 * 64) {
        Impl::Chunk ch;
        ch.lo = Vec3(1e30f);
        ch.hi = Vec3(-1e30f);
        ch.first_tri = static_cast<u32>(m.tris.size() / 3);
        for (usize k = t; k < (std::min)(t + 3 * 64, tri_indices.size() - tri_indices.size() % 3); ++k) {
            const u32 v = tri_indices[k];
            if (v >= tri_vertices.size()) return make_error(ErrorCode::InvalidArgument, "nav: triangle index out of range");
            m.tris.push_back(static_cast<i32>(base + v));
            ch.lo = glm::min(ch.lo, tri_vertices[v]);
            ch.hi = glm::max(ch.hi, tri_vertices[v]);
        }
        ch.count = static_cast<u32>(m.tris.size() / 3) - ch.first_tri;
        m.chunks.push_back(ch);
    }
    if (m.chunks.empty()) return make_error(ErrorCode::InvalidArgument, "nav: no geometry");
    m.bmin = Vec3(1e30f);
    m.bmax = Vec3(-1e30f);
    for (const Impl::Chunk& ch : m.chunks) {
        m.bmin = glm::min(m.bmin, ch.lo);
        m.bmax = glm::max(m.bmax, ch.hi);
    }
    m.bmax.y += config.agent_height; // room above the highest floor
    m.tile_cells = (std::max)(8, static_cast<i32>(config.tile_size_m / config.cell_size));
    m.tile_world = static_cast<f32>(m.tile_cells) * config.cell_size;
    m.tiles_x = (std::max)(1, static_cast<i32>(std::ceil((m.bmax.x - m.bmin.x) / m.tile_world)));
    m.tiles_z = (std::max)(1, static_cast<i32>(std::ceil((m.bmax.z - m.bmin.z) / m.tile_world)));

    const u32 tile_bits = (std::min)(ilog2(next_pow2(static_cast<u32>(m.tiles_x * m.tiles_z))), 14u);
    dtNavMeshParams params{};
    params.orig[0] = m.bmin.x;
    params.orig[1] = m.bmin.y;
    params.orig[2] = m.bmin.z;
    params.tileWidth = m.tile_world;
    params.tileHeight = m.tile_world;
    params.maxTiles = static_cast<i32>(1u << tile_bits);
    params.maxPolys = static_cast<i32>(1u << (22u - tile_bits));
    m.mesh = dtAllocNavMesh();
    m.query = dtAllocNavMeshQuery();
    if (m.mesh == nullptr || m.query == nullptr || dtStatusFailed(m.mesh->init(&params)) ||
        dtStatusFailed(m.query->init(m.mesh, 2048))) {
        m.destroy();
        return make_error(ErrorCode::OutOfMemory, "nav: Detour init failed");
    }
    m.dirty.assign(static_cast<usize>(m.tiles_x * m.tiles_z), u8{0});
    const bool with_obstacles = m.mode != RebuildMode::flags;
    for (i32 z = 0; z < m.tiles_z; ++z) {
        for (i32 x = 0; x < m.tiles_x; ++x) (void)m.rebuild_tile(x, z, with_obstacles);
    }
    m.flags_dirty = m.mode == RebuildMode::flags;
    if (m.flags_dirty) m.apply_flags();
    m.stats.tiles_x = static_cast<u32>(m.tiles_x);
    m.stats.tiles_z = static_cast<u32>(m.tiles_z);
    m.stats.build_ms = ms_since(t0);
    m.stats.dirty_tiles = 0;
    m.stats.tiles_with_polys = 0;
    m.stats.polys = 0;
    for (i32 i = 0; i < m.mesh->getMaxTiles(); ++i) {
        const dtMeshTile* t = static_cast<const dtNavMesh*>(m.mesh)->getTile(i);
        if (t == nullptr || t->header == nullptr) continue;
        m.stats.tiles_with_polys += 1;
        m.stats.polys += static_cast<u32>(t->header->polyCount);
    }
    return {};
}

bool NavMesh::valid() const noexcept { return impl_->mesh != nullptr; }

void NavMesh::clear() noexcept {
    impl_->destroy();
    impl_->obstacles.clear();
    impl_->stats = {};
}

void NavMesh::set_rebuild_mode(RebuildMode mode) noexcept { impl_->mode = mode; }
RebuildMode NavMesh::rebuild_mode() const noexcept { return impl_->mode; }

void NavMesh::set_obstacle(u64 id, const NavBox& box) {
    Impl& m = *impl_;
    Impl::Obstacle ob{.box = box};
    box_bounds(box, ob.lo, ob.hi);
    const auto it = m.obstacles.find(id);
    if (it != m.obstacles.end()) {
        if (same_box(it->second.box, box)) return;
        if (m.mesh != nullptr) m.mark_dirty(it->second.lo, it->second.hi);
        it->second = ob;
    } else {
        m.obstacles.emplace(id, ob);
    }
    if (m.mesh != nullptr) m.mark_dirty(ob.lo, ob.hi);
    m.stats.obstacles = static_cast<u32>(m.obstacles.size());
}

void NavMesh::remove_obstacle(u64 id) {
    Impl& m = *impl_;
    const auto it = m.obstacles.find(id);
    if (it == m.obstacles.end()) return;
    if (m.mesh != nullptr) m.mark_dirty(it->second.lo, it->second.hi);
    m.obstacles.erase(it);
    m.stats.obstacles = static_cast<u32>(m.obstacles.size());
}

u32 NavMesh::update(u32 max_tiles) {
    Impl& m = *impl_;
    if (m.mesh == nullptr) return 0;
    const auto t0 = std::chrono::steady_clock::now();
    u32 built = 0;
    if (m.mode == RebuildMode::flags) {
        if (!m.flags_dirty) return 0;
        m.apply_flags();
    } else {
        for (usize i = 0; i < m.dirty.size() && built < max_tiles; ++i) {
            if (m.dirty[i] == 0) continue;
            m.dirty[i] = 0;
            (void)m.rebuild_tile(static_cast<i32>(i) % m.tiles_x, static_cast<i32>(i) / m.tiles_x, true);
            ++built;
        }
        if (built == 0) return 0;
    }
    m.stats.last_update_ms = ms_since(t0);
    m.stats.last_update_tiles = built;
    m.stats.total_rebuilt_tiles += built;
    m.stats.total_update_ms += m.stats.last_update_ms;
    m.stats.dirty_tiles = static_cast<u32>(std::count(m.dirty.begin(), m.dirty.end(), u8{1}));
    return built;
}

const NavStats& NavMesh::stats() const noexcept { return impl_->stats; }
const NavConfig& NavMesh::config() const noexcept { return impl_->cfg; }
void* NavMesh::detour_navmesh() const noexcept { return impl_->mesh; }

u64 next_random(u64& state) noexcept {
    u64 z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

f32 random_unit(u64& state) noexcept {
    return static_cast<f32>(next_random(state) >> 40) / static_cast<f32>(1ull << 24);
}

} // namespace yr::nav
