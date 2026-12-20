#pragma once

// Item 196 (Phase C3): tiled navigation mesh over Recast/Detour (zlib) with dynamic obstacles.
// Static geometry (oriented boxes and / or a triangle soup) is rasterized per tile; dynamic
// obstacles (door leaves, moved crates) are oriented boxes kept by id. When an obstacle moves,
// only the tiles it overlapped before and after are rebuilt (RebuildMode::tiles, a per-call tile
// budget), or every tile (RebuildMode::full), or no tile at all and the polygons under it are
// switched off by flag (RebuildMode::flags, the cheap comparison path). Pure CPU, no ECS:
// yr_ai feeds it from the scene. Layer 2, depends on yr_core only.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace yr::nav {

/// World-space oriented box (center, rotation, half extents).
struct NavBox {
    Vec3 center{0.0f};
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    Vec3 half_extents{0.5f};
};

struct NavConfig {
    f32 cell_size = 0.1f;     ///< m, xz voxel
    f32 cell_height = 0.05f;  ///< m, y voxel
    f32 agent_radius = 0.35f;
    f32 agent_height = 1.8f;
    f32 agent_climb = 0.35f;
    f32 max_slope_deg = 45.0f;
    f32 tile_size_m = 4.0f;   ///< tile edge (rounded to whole cells)
    f32 max_edge_len_m = 6.0f;
    f32 max_simplification_error = 1.3f; ///< cells
    f32 min_region_size = 4.0f;          ///< cells (edge of a square region)
    f32 merge_region_size = 20.0f;       ///< cells
    f32 detail_sample_dist = 6.0f;       ///< cells (0 = no detail samples)
    f32 detail_sample_max_error = 1.0f;  ///< cell heights
};

enum class RebuildMode : u8 {
    tiles, ///< rebuild the tiles an obstacle change touched (default)
    full,  ///< rebuild every tile on any change (reference)
    flags, ///< never rebuild: disable the polygons under obstacles (coarse)
};

struct NavStats {
    u32 tiles_x = 0;
    u32 tiles_z = 0;
    u32 tiles_with_polys = 0;
    u32 polys = 0;
    u32 obstacles = 0;
    u32 dirty_tiles = 0;          ///< waiting for update()
    u32 disabled_polys = 0;       ///< flags mode
    f64 build_ms = 0.0;           ///< last full build()
    f64 last_update_ms = 0.0;     ///< last update() that did work
    u32 last_update_tiles = 0;
    u64 total_rebuilt_tiles = 0;
    f64 total_update_ms = 0.0;
    f64 max_tile_ms = 0.0;        ///< slowest single tile build so far
};

struct NavPath {
    std::vector<Vec3> corners; ///< start .. end (straight path)
    bool found = false;        ///< a polygon path exists
    bool complete = false;     ///< reaches the end polygon (false = partial, toward the closest)
    f32 length_m = 0.0f;
};

class NavMesh {
public:
    NavMesh();
    ~NavMesh();
    NavMesh(NavMesh&&) noexcept;
    NavMesh& operator=(NavMesh&&) noexcept;
    NavMesh(const NavMesh&) = delete;
    NavMesh& operator=(const NavMesh&) = delete;

    /// Builds every tile from the static geometry plus the current obstacles. `tri_vertices` /
    /// `tri_indices` is an optional extra triangle list (mesh colliders, terrain).
    [[nodiscard]] Result<void> build(const NavConfig& config, std::span<const NavBox> statics,
                                     std::span<const Vec3> tri_vertices = {}, std::span<const u32> tri_indices = {});
    [[nodiscard]] bool valid() const noexcept;
    void clear() noexcept;

    void set_rebuild_mode(RebuildMode mode) noexcept;
    [[nodiscard]] RebuildMode rebuild_mode() const noexcept;
    /// Adds or moves obstacle `id`; a change beyond 5 cm / 2.5 deg marks the touched tiles dirty.
    void set_obstacle(u64 id, const NavBox& box);
    void remove_obstacle(u64 id);
    /// Rebuilds up to `max_tiles` dirty tiles (flags mode: re-applies the polygon flags). Returns
    /// the tiles rebuilt.
    u32 update(u32 max_tiles = 64);

    /// Closest point on the mesh within `extents` of p.
    [[nodiscard]] std::optional<Vec3> nearest(const Vec3& p, const Vec3& extents = Vec3(1.0f, 2.0f, 1.0f)) const;
    [[nodiscard]] NavPath find_path(const Vec3& start, const Vec3& end) const;
    /// Moves from `from` toward `to` constrained to the mesh surface (walls stop the motion).
    [[nodiscard]] Vec3 move_along_surface(const Vec3& from, const Vec3& to) const;
    /// Random reachable point within ~radius of `center` (deterministic for a given rng state;
    /// the state advances).
    [[nodiscard]] std::optional<Vec3> random_point_around(const Vec3& center, f32 radius, u64& rng_state) const;
    /// True when the straight walk a -> b stays on the mesh.
    [[nodiscard]] bool walkable_line(const Vec3& a, const Vec3& b) const;

    [[nodiscard]] const NavStats& stats() const noexcept;
    [[nodiscard]] const NavConfig& config() const noexcept;
    /// Polygon outlines (triangle fan per polygon, world space) of enabled polygons, for debug.
    [[nodiscard]] std::vector<Vec3> debug_triangles() const;
    /// Opaque Detour handles for the DetourCrowd comparison path (dtNavMesh* / dtNavMeshQuery*).
    [[nodiscard]] void* detour_navmesh() const noexcept;

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

/// splitmix64: the deterministic generator every item 196 system uses (state advances).
[[nodiscard]] u64 next_random(u64& state) noexcept;
/// Uniform float in [0, 1).
[[nodiscard]] f32 random_unit(u64& state) noexcept;

} // namespace yr::nav
