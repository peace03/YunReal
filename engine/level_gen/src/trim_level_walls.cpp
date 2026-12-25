// Phase H-d: the two faces of every deduplicated wall of a layout (same edges as build_scene_document).

#include "trim_level_internal.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace yr::level_gen {

namespace trim_detail {

std::vector<WallSide> collect_wall_sides(const LevelLayout& layout) {
    struct Edge {
        bool has_door = false;
        bool wide = false;
    };
    using Cell = std::array<i32, 3>;
    using Key = std::array<i32, 4>; // cell and 1 = X-normal wall on its west face, 0 = Z-normal on its north face
    std::set<Cell> cells;
    for (const PlacedRoom& r : layout.rooms) {
        for (i32 dx = 0; dx < r.world_size[0]; ++dx) {
            for (i32 dy = 0; dy < r.world_size[1]; ++dy) {
                for (i32 dz = 0; dz < r.world_size[2]; ++dz) {
                    cells.insert({r.grid_origin[0] + dx, r.grid_origin[1] + dy, r.grid_origin[2] + dz});
                }
            }
        }
    }
    const auto edge_key = [](const Cell& c, Direction d) -> Key {
        switch (d) {
        case Direction::North: return {c[0], c[1], c[2], 0};
        case Direction::South: return {c[0], c[1], c[2] + 1, 0};
        case Direction::West: return {c[0], c[1], c[2], 1};
        case Direction::East: return {c[0] + 1, c[1], c[2], 1};
        }
        return {c[0], c[1], c[2], 0};
    };
    std::map<Key, Edge> edges;
    for (const PlacedRoom& r : layout.rooms) { // walls stand on the ground row, like build_scene_document
        const Cell o = r.grid_origin;
        for (i32 dx = 0; dx < r.world_size[0]; ++dx) {
            edges.try_emplace(edge_key({o[0] + dx, o[1], o[2]}, Direction::North));
            edges.try_emplace(edge_key({o[0] + dx, o[1], o[2] + r.world_size[2] - 1}, Direction::South));
        }
        for (i32 dz = 0; dz < r.world_size[2]; ++dz) {
            edges.try_emplace(edge_key({o[0], o[1], o[2] + dz}, Direction::West));
            edges.try_emplace(edge_key({o[0] + r.world_size[0] - 1, o[1], o[2] + dz}, Direction::East));
        }
    }
    for (const DoorConnection& d : layout.doors) {
        Direction dir{};
        if (!parse_dir(d.direction_a, dir)) continue;
        edges[edge_key(d.cell_a, dir)] = {.has_door = true, .wide = d.door_type == "wide"};
    }

    const f32 u = layout.unit_size_m;
    const f32 half = layout.wall_thickness_m * 0.5f;
    const f32 dw = std::clamp(layout.door_width_m, 0.9f, u - 0.5f);
    const f32 dh = std::clamp(layout.door_height_m, 2.0f, layout.room_height_m - 0.2f);
    std::vector<WallSide> sides;
    sides.reserve(edges.size() * 2);
    for (const auto& [key, edge] : edges) {
        const bool x_normal = key[3] == 1;
        const f32 opening = 0.5f * (edge.wide ? (std::min)(dw * 1.25f, u - 0.5f) : dw) - half * 0.5f;
        // Past a grid line the wall either continues (0) or ends in a corner post (half a wall).
        const auto extension = [&](i32 step) {
            Key next = key;
            next[x_normal ? 2 : 0] += step;
            return edges.contains(next) ? 0.0f : half;
        };
        const f32 before = extension(-1); // toward -X / -Z
        const f32 after = extension(1);
        for (const f32 sign : {1.0f, -1.0f}) {
            WallSide w{.has_door = edge.has_door, .door_half_width_m = opening, .door_height_m = dh};
            const f32 y = static_cast<f32>(key[1]) * layout.room_height_m;
            const f32 x0 = static_cast<f32>(key[0]) * u;
            const f32 z0 = static_cast<f32>(key[2]) * u;
            Cell behind{key[0], key[1], key[2]};
            if (sign < 0.0f) --behind[x_normal ? 0 : 2];
            w.interior = cells.contains(behind);
            if (x_normal) { // normal +-X: right = -+Z
                w.normal = {sign, 0.0f, 0.0f};
                w.right = {0.0f, 0.0f, -sign};
                w.corner = {x0 + sign * half, y, sign > 0.0f ? z0 + u : z0};
            } else { // normal +-Z: right = +-X
                w.normal = {0.0f, 0.0f, sign};
                w.right = {sign, 0.0f, 0.0f};
                w.corner = {sign > 0.0f ? x0 : x0 + u, y, z0 + sign * half};
            }
            const bool left_is_low = x_normal ? sign < 0.0f : sign > 0.0f;
            w.left_ext_m = left_is_low ? before : after;
            w.right_ext_m = left_is_low ? after : before;
            sides.push_back(w);
        }
    }
    return sides;
}

} // namespace trim_detail

} // namespace yr::level_gen
