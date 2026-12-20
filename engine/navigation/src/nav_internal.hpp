#pragma once

// Item 196: NavMesh internals shared by navmesh.cpp (build / obstacles) and navmesh_query.cpp.

#include "yunreal/navigation/navmesh.hpp"

#include <DetourNavMesh.h>
#include <DetourNavMeshQuery.h>
#include <Recast.h>

#include <array>
#include <map>
#include <vector>

namespace yr::nav {

inline constexpr unsigned short kPolyWalk = 0x01;
inline constexpr int kMaxPathPolys = 256;

struct NavMesh::Impl {
    struct Chunk {
        Vec3 lo{0.0f}, hi{0.0f};
        u32 first_tri = 0; ///< index into tris (triangles)
        u32 count = 0;
    };
    struct Obstacle {
        NavBox box;
        Vec3 lo{0.0f}, hi{0.0f};
    };

    NavConfig cfg;
    rcContext ctx{false};
    dtNavMesh* mesh = nullptr;
    dtNavMeshQuery* query = nullptr;
    dtQueryFilter filter;

    std::vector<f32> verts; ///< static triangle soup, xyz
    std::vector<i32> tris;
    std::vector<Chunk> chunks;
    std::map<u64, Obstacle> obstacles; ///< ordered: deterministic rebuilds

    Vec3 bmin{0.0f}, bmax{0.0f};
    i32 tiles_x = 0, tiles_z = 0;
    i32 tile_cells = 0;
    f32 tile_world = 0.0f;
    std::vector<u8> dirty;
    RebuildMode mode = RebuildMode::tiles;
    bool flags_dirty = false;
    NavStats stats;

    // Scratch reused across tile builds (no per-tile container churn).
    std::vector<f32> tile_verts;
    std::vector<i32> tile_tris;
    std::vector<u8> tile_areas;

    Impl();
    ~Impl();
    void destroy() noexcept;
    void mark_dirty(const Vec3& lo, const Vec3& hi);
    /// Builds tile (tx, tz) and swaps it into the mesh; returns ms spent.
    f64 rebuild_tile(i32 tx, i32 tz, bool with_obstacles);
    void apply_flags();
    [[nodiscard]] dtPolyRef nearest_ref(const Vec3& p, const Vec3& ext, Vec3& out) const;
};

/// The 8 corners of an oriented box.
[[nodiscard]] std::array<Vec3, 8> box_corners(const NavBox& b);
/// World AABB of an oriented box.
void box_bounds(const NavBox& b, Vec3& lo, Vec3& hi);
/// Appends the 12 outward-facing triangles of a box to verts / tris.
void append_box_triangles(const NavBox& b, std::vector<f32>& verts, std::vector<i32>& tris);

} // namespace yr::nav
