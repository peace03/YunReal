#pragma once

// Item 229 (Phase F3-A): modular room-door procedural level generator data structures
// (inspired by the ProceduralDungeon MIT room-chunk / door-socket pattern).
// All structs are C++23 aggregates for Glaze JSON reflection.

#include "yunreal/core/types.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace yr::level_gen {

enum class Direction : u8 {
    North = 0, // -Z
    East = 1,  // +X
    South = 2, // +Z
    West = 3,  // -X
};

[[nodiscard]] constexpr Direction opposite_dir(Direction d) noexcept {
    return static_cast<Direction>((static_cast<u8>(d) + 2u) & 3u);
}

[[nodiscard]] constexpr Direction rotate_dir(Direction d, u32 quarter_turns_cw) noexcept {
    return static_cast<Direction>((static_cast<u8>(d) + (quarter_turns_cw & 3u)) & 3u);
}

[[nodiscard]] constexpr std::array<i32, 3> dir_offset(Direction d) noexcept {
    switch (d) {
    case Direction::North: return {0, 0, -1};
    case Direction::East: return {1, 0, 0};
    case Direction::South: return {0, 0, 1};
    case Direction::West: return {-1, 0, 0};
    }
    return {0, 0, 0};
}

[[nodiscard]] constexpr const char* dir_name(Direction d) noexcept {
    switch (d) {
    case Direction::North: return "north";
    case Direction::East: return "east";
    case Direction::South: return "south";
    case Direction::West: return "west";
    }
    return "north";
}

[[nodiscard]] inline bool parse_dir(std::string_view s, Direction& out) noexcept {
    if (s == "north" || s == "N" || s == "-z") {
        out = Direction::North;
        return true;
    }
    if (s == "east" || s == "E" || s == "+x") {
        out = Direction::East;
        return true;
    }
    if (s == "south" || s == "S" || s == "+z") {
        out = Direction::South;
        return true;
    }
    if (s == "west" || s == "W" || s == "-x") {
        out = Direction::West;
        return true;
    }
    return false;
}

struct DoorSocket {
    std::array<i32, 3> cell{0, 0, 0}; ///< Local grid cell inside [0..size-1]
    std::string direction = "north";  ///< Outward boundary face: north | east | south | west
    std::string door_type = "standard"; ///< Policy tag: standard | wide | security | ...
};

struct RoomTheme {
    std::array<f32, 3> light_color{1.0f, 0.94f, 0.86f};
    f32 light_intensity_lumens = 2800.0f;
    f32 light_radius = 12.0f;
    std::string floor_material;
    std::string wall_material;
    std::string ceiling_material;
    std::string trim_material;
    std::string prop_material;
};

struct RoomTemplate {
    std::string id;
    std::string role = "normal";      ///< start | corridor | junction | chamber | goal | normal
    std::array<i32, 3> size{1, 1, 1}; ///< Grid footprint (sx, sy, sz), all >= 1
    std::vector<DoorSocket> doors;
    f32 weight = 1.0f;
    u32 min_count = 0;
    u32 max_count = 0; ///< 0 = unlimited
    bool allow_rotation = true;
    RoomTheme theme{};
};

struct DoorCompatibility {
    std::string type_a;
    std::string type_b;
};

struct DoorPolicy {
    /// "typed": sockets connect only when types match (or appear in extra_compat);
    /// "any": every socket pair may connect regardless of door_type.
    std::string mode = "typed";
    bool forbid_same_template_adjacent = false;
    bool prefer_corridor_between_chambers = true;
    u32 min_goal_depth = 3;
    f32 loop_probability = 0.25f;
    std::vector<DoorCompatibility> extra_compat;
};

struct GeneratorConfig {
    u64 seed = 42;
    u32 room_count = 10;       ///< Target total rooms including start and goal (2..64)
    f32 unit_size_m = 4.0f;    ///< XZ meters per grid cell
    f32 room_height_m = 3.5f;  ///< Clear interior height in meters
    f32 wall_thickness_m = 0.24f;
    f32 door_width_m = 1.8f;   ///< Clear doorway aperture width
    f32 door_height_m = 2.4f;  ///< Clear doorway aperture height
    std::string ceiling_mode = "solid"; ///< solid | open (cutaway overview)
    bool add_props = true;
    bool enable_navmesh = true;
    u32 max_backtracks = 64;
    u32 max_attempts = 16;
    DoorPolicy door_policy{};
    /// Optional global material overrides (applied when a template's theme material is empty).
    std::string floor_material;
    std::string wall_material;
    std::string ceiling_material;
    std::string trim_material;
    std::string prop_material;
    std::string beacon_material;
    /// Empty = use default_room_palette().
    std::vector<RoomTemplate> templates;
};

struct PlacedRoom {
    u32 id = 0;
    std::string template_id;
    std::string role;
    std::array<i32, 3> grid_origin{0, 0, 0};
    std::array<i32, 3> world_size{1, 1, 1}; ///< Rotated footprint (sx, sy, sz)
    u32 rotation_steps = 0;                 ///< 0, 1, 2, 3 (clockwise 90 deg steps around +Y)
    u32 depth = 0;                          ///< Shortest hop count from start_room_id
    std::array<f32, 3> world_min{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> world_max{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> world_center{0.0f, 0.0f, 0.0f};
    RoomTheme theme{};
};

struct DoorConnection {
    u32 id = 0;
    u32 room_a = 0;
    u32 room_b = 0;
    std::array<i32, 3> cell_a{0, 0, 0}; ///< World grid cell inside room_a
    std::array<i32, 3> cell_b{0, 0, 0}; ///< Adjacent world grid cell inside room_b
    std::string direction_a;            ///< Face direction from cell_a toward cell_b
    std::string door_type;
    std::array<f32, 3> world_position{0.0f, 0.0f, 0.0f}; ///< Floor center of the doorway threshold
    bool along_x = false; ///< true = doorway passage runs along X (wall spans Z), false = passage along Z
    bool is_loop = false;
};

struct LayoutVerification {
    bool valid = false;
    u32 overlap_count = 0;
    u32 aabb_overlap_count = 0;
    u32 reachable_rooms = 0;
    u32 total_rooms = 0;
    bool all_reachable = false;
    u32 goal_room_count = 0;
    u32 goal_depth = 0;
    u32 invalid_doors = 0;
    std::vector<std::string> errors;
};

struct LevelLayout {
    u64 seed = 0;
    u64 layout_hash = 0;
    f64 generation_ms = 0.0;
    f32 unit_size_m = 4.0f;
    f32 room_height_m = 3.5f;
    f32 wall_thickness_m = 0.24f;
    f32 door_width_m = 1.8f;
    f32 door_height_m = 2.4f;
    u32 start_room_id = 0;
    u32 goal_room_id = 0;
    u32 loop_count = 0;
    std::vector<PlacedRoom> rooms;
    std::vector<DoorConnection> doors;
    LayoutVerification verification{};
};

} // namespace yr::level_gen
