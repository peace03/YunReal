// Item 229 (Phase F3-A): built-in modular room palette, grid rotation helpers, and config validation.

#include "yunreal/level_gen/dungeon_generator.hpp"

#include <glaze/glaze.hpp>

#include <cmath>
#include <unordered_set>

namespace yr::level_gen {

std::array<i32, 3> rotate_cell(const std::array<i32, 3>& cell,
                               const std::array<i32, 3>& size,
                               u32 quarter_turns_cw,
                               std::array<i32, 3>* out_size) noexcept {
    const u32 r = quarter_turns_cw & 3u;
    const i32 sx = size[0];
    const i32 sy = size[1];
    const i32 sz = size[2];
    switch (r) {
    case 0:
        if (out_size) *out_size = {sx, sy, sz};
        return cell;
    case 1:
        if (out_size) *out_size = {sz, sy, sx};
        return {(sz - 1) - cell[2], cell[1], cell[0]};
    case 2:
        if (out_size) *out_size = {sx, sy, sz};
        return {(sx - 1) - cell[0], cell[1], (sz - 1) - cell[2]};
    default:
        if (out_size) *out_size = {sz, sy, sx};
        return {cell[2], cell[1], (sx - 1) - cell[0]};
    }
}

std::vector<RoomTemplate> default_room_palette() {
    return {
        // 1. Start Hub (2x1x2): cool daylight/blue-white hub with 3 standard exits + 1 wide exit
        RoomTemplate{
            .id = "start_hub",
            .role = "start",
            .size = {2, 1, 2},
            .doors = {
                {.cell = {0, 0, 0}, .direction = "north", .door_type = "standard"},
                {.cell = {1, 0, 0}, .direction = "east", .door_type = "standard"},
                {.cell = {1, 0, 1}, .direction = "south", .door_type = "wide"},
                {.cell = {0, 0, 1}, .direction = "west", .door_type = "standard"},
            },
            .weight = 1.0f,
            .min_count = 1,
            .max_count = 1,
            .allow_rotation = true,
            .theme = {.light_color = {0.82f, 0.92f, 1.0f}, .light_intensity_lumens = 3600.0f, .light_radius = 14.0f},
        },
        // 2. Straight Corridor (1x1x2): warm amber industrial passage
        RoomTemplate{
            .id = "corridor_straight",
            .role = "corridor",
            .size = {1, 1, 2},
            .doors = {
                {.cell = {0, 0, 0}, .direction = "north", .door_type = "standard"},
                {.cell = {0, 0, 1}, .direction = "south", .door_type = "standard"},
            },
            .weight = 2.4f,
            .min_count = 0,
            .max_count = 0,
            .allow_rotation = true,
            .theme = {.light_color = {1.0f, 0.84f, 0.62f}, .light_intensity_lumens = 2400.0f, .light_radius = 11.0f},
        },
        // 3. Corner Corridor (1x1x1): L-turn connector
        RoomTemplate{
            .id = "corridor_corner",
            .role = "corridor",
            .size = {1, 1, 1},
            .doors = {
                {.cell = {0, 0, 0}, .direction = "north", .door_type = "standard"},
                {.cell = {0, 0, 0}, .direction = "east", .door_type = "standard"},
            },
            .weight = 1.8f,
            .min_count = 0,
            .max_count = 0,
            .allow_rotation = true,
            .theme = {.light_color = {1.0f, 0.86f, 0.66f}, .light_intensity_lumens = 2200.0f, .light_radius = 10.0f},
        },
        // 4. T-Junction Corridor (1x1x2): 3-way branching connector
        RoomTemplate{
            .id = "corridor_t",
            .role = "junction",
            .size = {1, 1, 2},
            .doors = {
                {.cell = {0, 0, 0}, .direction = "north", .door_type = "standard"},
                {.cell = {0, 0, 0}, .direction = "east", .door_type = "standard"},
                {.cell = {0, 0, 1}, .direction = "south", .door_type = "standard"},
            },
            .weight = 1.7f,
            .min_count = 0,
            .max_count = 0,
            .allow_rotation = true,
            .theme = {.light_color = {1.0f, 0.90f, 0.76f}, .light_intensity_lumens = 2700.0f, .light_radius = 12.0f},
        },
        // 5. Cross Junction (1x1x1): 4-way hub for rich branching & loops
        RoomTemplate{
            .id = "junction_cross",
            .role = "junction",
            .size = {1, 1, 1},
            .doors = {
                {.cell = {0, 0, 0}, .direction = "north", .door_type = "standard"},
                {.cell = {0, 0, 0}, .direction = "east", .door_type = "standard"},
                {.cell = {0, 0, 0}, .direction = "south", .door_type = "standard"},
                {.cell = {0, 0, 0}, .direction = "west", .door_type = "standard"},
            },
            .weight = 1.2f,
            .min_count = 0,
            .max_count = 4,
            .allow_rotation = false,
            .theme = {.light_color = {0.95f, 0.93f, 0.88f}, .light_intensity_lumens = 2800.0f, .light_radius = 12.0f},
        },
        // 6. Small Chamber (2x1x2): workroom / lab bay with standard + wide + security exits
        RoomTemplate{
            .id = "chamber_small",
            .role = "chamber",
            .size = {2, 1, 2},
            .doors = {
                {.cell = {0, 0, 0}, .direction = "north", .door_type = "standard"},
                {.cell = {1, 0, 0}, .direction = "east", .door_type = "wide"},
                {.cell = {1, 0, 1}, .direction = "south", .door_type = "standard"},
                {.cell = {0, 0, 1}, .direction = "west", .door_type = "security"},
            },
            .weight = 1.6f,
            .min_count = 0,
            .max_count = 0,
            .allow_rotation = true,
            .theme = {.light_color = {0.96f, 0.96f, 1.0f}, .light_intensity_lumens = 3800.0f, .light_radius = 15.0f},
        },
        // 7. Large Atrium Chamber (3x1x2): multi-door hall with pillars and wide + standard + security sockets
        RoomTemplate{
            .id = "chamber_large",
            .role = "chamber",
            .size = {3, 1, 2},
            .doors = {
                {.cell = {1, 0, 0}, .direction = "north", .door_type = "wide"},
                {.cell = {2, 0, 0}, .direction = "east", .door_type = "standard"},
                {.cell = {1, 0, 1}, .direction = "south", .door_type = "standard"},
                {.cell = {0, 0, 1}, .direction = "west", .door_type = "wide"},
                {.cell = {2, 0, 1}, .direction = "south", .door_type = "security"},
            },
            .weight = 1.1f,
            .min_count = 0,
            .max_count = 4,
            .allow_rotation = true,
            .theme = {.light_color = {0.92f, 0.96f, 1.0f}, .light_intensity_lumens = 4800.0f, .light_radius = 18.0f},
        },
        // 8. Goal Vault (2x1x2): emerald/cyan objective chamber reachable via standard or security door
        RoomTemplate{
            .id = "goal_vault",
            .role = "goal",
            .size = {2, 1, 2},
            .doors = {
                {.cell = {0, 0, 0}, .direction = "north", .door_type = "standard"},
                {.cell = {1, 0, 1}, .direction = "south", .door_type = "security"},
                {.cell = {0, 0, 1}, .direction = "west", .door_type = "wide"},
            },
            .weight = 1.0f,
            .min_count = 1,
            .max_count = 1,
            .allow_rotation = true,
            .theme = {.light_color = {0.35f, 1.0f, 0.78f}, .light_intensity_lumens = 4400.0f, .light_radius = 16.0f},
        },
    };
}

namespace {

[[nodiscard]] bool is_boundary_socket(const std::array<i32, 3>& cell,
                                      const std::array<i32, 3>& size,
                                      Direction dir) noexcept {
    if (cell[0] < 0 || cell[0] >= size[0] || cell[1] < 0 || cell[1] >= size[1] || cell[2] < 0 ||
        cell[2] >= size[2]) {
        return false;
    }
    switch (dir) {
    case Direction::North: return cell[2] == 0;
    case Direction::East: return cell[0] == size[0] - 1;
    case Direction::South: return cell[2] == size[2] - 1;
    case Direction::West: return cell[0] == 0;
    }
    return false;
}

} // namespace

Result<void> validate_config(const GeneratorConfig& config) {
    if (config.room_count < 2 || config.room_count > 64) {
        return make_error(ErrorCode::InvalidArgument, "level_gen: room_count must be in [2, 64].");
    }
    if (!std::isfinite(config.unit_size_m) || config.unit_size_m < 2.2f || config.unit_size_m > 16.0f) {
        return make_error(ErrorCode::InvalidArgument, "level_gen: unit_size_m must be in [2.2, 16.0].");
    }
    if (!std::isfinite(config.room_height_m) || config.room_height_m < 2.4f || config.room_height_m > 10.0f) {
        return make_error(ErrorCode::InvalidArgument, "level_gen: room_height_m must be in [2.4, 10.0].");
    }
    if (!std::isfinite(config.wall_thickness_m) || config.wall_thickness_m < 0.08f ||
        config.wall_thickness_m > config.unit_size_m * 0.25f) {
        return make_error(ErrorCode::InvalidArgument, "level_gen: wall_thickness_m out of range.");
    }
    if (!std::isfinite(config.door_width_m) || config.door_width_m < 0.9f ||
        config.door_width_m > config.unit_size_m - 0.5f) {
        return make_error(ErrorCode::InvalidArgument,
                          "level_gen: door_width_m must be in [0.9, unit_size_m - 0.5].");
    }
    if (!std::isfinite(config.door_height_m) || config.door_height_m < 2.0f ||
        config.door_height_m > config.room_height_m - 0.2f) {
        return make_error(ErrorCode::InvalidArgument,
                          "level_gen: door_height_m must be in [2.0, room_height_m - 0.2].");
    }
    if (config.ceiling_mode != "solid" && config.ceiling_mode != "open") {
        return make_error(ErrorCode::InvalidArgument, "level_gen: ceiling_mode must be solid | open.");
    }
    if (config.door_policy.mode != "typed" && config.door_policy.mode != "any") {
        return make_error(ErrorCode::InvalidArgument, "level_gen: door_policy.mode must be typed | any.");
    }
    if (!std::isfinite(config.door_policy.loop_probability) || config.door_policy.loop_probability < 0.0f ||
        config.door_policy.loop_probability > 1.0f) {
        return make_error(ErrorCode::InvalidArgument, "level_gen: loop_probability must be in [0, 1].");
    }

    const std::vector<RoomTemplate> palette =
        config.templates.empty() ? default_room_palette() : config.templates;
    std::unordered_set<std::string> ids;
    bool has_start = false;
    bool has_goal = false;
    for (const RoomTemplate& t : palette) {
        if (t.id.empty() || !ids.insert(t.id).second) {
            return make_error(ErrorCode::InvalidArgument, "level_gen: duplicate or empty template id.", t.id);
        }
        if (t.size[0] < 1 || t.size[1] != 1 || t.size[2] < 1) {
            return make_error(ErrorCode::InvalidArgument,
                              "level_gen: template size must have sx>=1, sy==1, sz>=1.", t.id);
        }
        if (t.doors.empty()) {
            return make_error(ErrorCode::InvalidArgument, "level_gen: template must define at least one door.", t.id);
        }
        if (!std::isfinite(t.weight) || t.weight <= 0.0f) {
            return make_error(ErrorCode::InvalidArgument, "level_gen: template weight must be > 0.", t.id);
        }
        for (const DoorSocket& d : t.doors) {
            Direction dir{};
            if (!parse_dir(d.direction, dir)) {
                return make_error(ErrorCode::InvalidArgument, "level_gen: invalid door direction.", d.direction);
            }
            if (!is_boundary_socket(d.cell, t.size, dir)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "level_gen: door socket must lie on the room boundary face.", t.id);
            }
        }
        if (t.role == "start") has_start = true;
        if (t.role == "goal") has_goal = true;
    }
    if (!has_start) {
        return make_error(ErrorCode::InvalidArgument, "level_gen: palette needs at least one start room template.");
    }
    if (!has_goal) {
        return make_error(ErrorCode::InvalidArgument, "level_gen: palette needs at least one goal room template.");
    }
    return {};
}

Result<GeneratorConfig> parse_config_json(std::string_view json) {
    GeneratorConfig cfg{};
    if (!json.empty()) {
        constexpr glz::opts kLenient{.error_on_unknown_keys = false};
        if (glz::read<kLenient>(cfg, json)) {
            return make_error(ErrorCode::ParseError, "level_gen: failed to parse GeneratorConfig JSON.");
        }
    }
    return cfg;
}

Result<std::string> layout_to_json(const LevelLayout& layout) {
    std::string out;
    if (glz::write_json(layout, out)) {
        return make_error(ErrorCode::ParseError, "level_gen: failed to serialize LevelLayout.");
    }
    return out;
}

} // namespace yr::level_gen
