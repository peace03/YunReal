// Item 229 (Phase F3-A): deterministic modular room-door layout assembly (ProceduralDungeon MIT pattern),
// occupancy-grid zero-overlap enforcement, backtracking, loop closure, verification, and layout hashing.

#include "yunreal/level_gen/dungeon_generator.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <queue>
#include <unordered_map>
#include <unordered_set>

namespace yr::level_gen {

namespace {

// Platform-independent splitmix64 PRNG (identical output across MSVC / Clang / GCC).
[[nodiscard]] u64 next_u64(u64& state) noexcept {
    state += 0x9E3779B97F4A7C15ull;
    u64 z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

[[nodiscard]] f64 next_unit(u64& state) noexcept {
    return static_cast<f64>(next_u64(state) >> 11) * (1.0 / 9007199254740992.0);
}

struct CellKey {
    i32 x = 0;
    i32 y = 0;
    i32 z = 0;
    bool operator==(const CellKey&) const noexcept = default;
};

struct CellKeyHash {
    usize operator()(const CellKey& c) const noexcept {
        u64 h = 0xCBF29CE484222325ull;
        const auto mix = [&](u64 v) { h = (h ^ v) * 0x100000001B3ull; };
        mix(static_cast<u64>(static_cast<u32>(c.x)));
        mix(static_cast<u64>(static_cast<u32>(c.y)));
        mix(static_cast<u64>(static_cast<u32>(c.z)));
        return static_cast<usize>(h);
    }
};

struct WorldSocket {
    u32 room_id = 0;
    std::array<i32, 3> cell{0, 0, 0};
    Direction dir = Direction::North;
    std::string door_type;
    bool connected = false;
};

struct AssemblyState {
    std::vector<PlacedRoom> rooms;
    std::vector<WorldSocket> sockets;
    std::vector<DoorConnection> doors;
    std::unordered_map<CellKey, u32, CellKeyHash> occupied;
    std::unordered_map<std::string, u32> template_counts;
    u32 goal_room_id = 0;
    bool has_goal = false;
};

[[nodiscard]] bool doors_compatible(const DoorPolicy& policy,
                                    std::string_view type_a,
                                    std::string_view type_b) noexcept {
    if (policy.mode == "any") return true;
    if (type_a == type_b) return true;
    for (const DoorCompatibility& c : policy.extra_compat) {
        if ((c.type_a == type_a && c.type_b == type_b) || (c.type_a == type_b && c.type_b == type_a)) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool can_place_footprint(const AssemblyState& st,
                                       const std::array<i32, 3>& origin,
                                       const std::array<i32, 3>& wsize) noexcept {
    for (i32 dx = 0; dx < wsize[0]; ++dx) {
        for (i32 dy = 0; dy < wsize[1]; ++dy) {
            for (i32 dz = 0; dz < wsize[2]; ++dz) {
                if (st.occupied.contains(CellKey{origin[0] + dx, origin[1] + dy, origin[2] + dz})) {
                    return false;
                }
            }
        }
    }
    return true;
}

void compute_room_bounds(PlacedRoom& room, f32 unit, f32 height) noexcept {
    room.world_min = {static_cast<f32>(room.grid_origin[0]) * unit,
                      static_cast<f32>(room.grid_origin[1]) * height,
                      static_cast<f32>(room.grid_origin[2]) * unit};
    room.world_max = {static_cast<f32>(room.grid_origin[0] + room.world_size[0]) * unit,
                      static_cast<f32>(room.grid_origin[1] + room.world_size[1]) * height,
                      static_cast<f32>(room.grid_origin[2] + room.world_size[2]) * unit};
    room.world_center = {0.5f * (room.world_min[0] + room.world_max[0]),
                         room.world_min[1],
                         0.5f * (room.world_min[2] + room.world_max[2])};
}

[[nodiscard]] std::array<f32, 3> door_world_pos(const std::array<i32, 3>& cell_a,
                                                Direction dir_a,
                                                f32 unit,
                                                f32 height) noexcept {
    const f32 cx = (static_cast<f32>(cell_a[0]) + 0.5f) * unit;
    const f32 cy = static_cast<f32>(cell_a[1]) * height;
    const f32 cz = (static_cast<f32>(cell_a[2]) + 0.5f) * unit;
    const auto off = dir_offset(dir_a);
    return {cx + 0.5f * unit * static_cast<f32>(off[0]),
            cy,
            cz + 0.5f * unit * static_cast<f32>(off[2])};
}

u32 place_room(AssemblyState& st,
               const RoomTemplate& tpl,
               const std::array<i32, 3>& origin,
               u32 rot,
               u32 depth,
               const GeneratorConfig& cfg,
               i32 connected_local_door = -1,
               u32* out_connected_socket_idx = nullptr) {
    std::array<i32, 3> wsize{};
    (void)rotate_cell({0, 0, 0}, tpl.size, rot, &wsize);

    const u32 room_id = static_cast<u32>(st.rooms.size());
    PlacedRoom room{};
    room.id = room_id;
    room.template_id = tpl.id;
    room.role = tpl.role;
    room.grid_origin = origin;
    room.world_size = wsize;
    room.rotation_steps = rot & 3u;
    room.depth = depth;
    room.theme = tpl.theme;
    compute_room_bounds(room, cfg.unit_size_m, cfg.room_height_m);
    st.rooms.push_back(room);
    st.template_counts[tpl.id] += 1;

    for (i32 dx = 0; dx < wsize[0]; ++dx) {
        for (i32 dy = 0; dy < wsize[1]; ++dy) {
            for (i32 dz = 0; dz < wsize[2]; ++dz) {
                st.occupied[CellKey{origin[0] + dx, origin[1] + dy, origin[2] + dz}] = room_id;
            }
        }
    }

    for (usize i = 0; i < tpl.doors.size(); ++i) {
        const DoorSocket& d = tpl.doors[i];
        Direction base_dir{};
        (void)parse_dir(d.direction, base_dir);
        const auto rc = rotate_cell(d.cell, tpl.size, rot);
        const u32 sock_idx = static_cast<u32>(st.sockets.size());
        const bool is_conn = static_cast<i32>(i) == connected_local_door;
        st.sockets.push_back(WorldSocket{
            .room_id = room_id,
            .cell = {origin[0] + rc[0], origin[1] + rc[1], origin[2] + rc[2]},
            .dir = rotate_dir(base_dir, rot),
            .door_type = d.door_type,
            .connected = is_conn,
        });
        if (is_conn && out_connected_socket_idx != nullptr) {
            *out_connected_socket_idx = sock_idx;
        }
    }

    if (tpl.role == "goal") {
        st.has_goal = true;
        st.goal_room_id = room_id;
    }
    return room_id;
}

struct CandidatePlacement {
    usize tpl_idx = 0;
    u32 rot = 0;
    usize door_idx = 0;
    std::array<i32, 3> origin{0, 0, 0};
    f64 score_weight = 1.0;
};

std::vector<CandidatePlacement> collect_candidates(const AssemblyState& st,
                                                   const WorldSocket& parent_sock,
                                                   const std::vector<RoomTemplate>& palette,
                                                   const GeneratorConfig& cfg,
                                                   bool placing_goal) {
    std::vector<CandidatePlacement> out;
    const PlacedRoom& parent_room = st.rooms[parent_sock.room_id];
    const auto off = dir_offset(parent_sock.dir);
    const std::array<i32, 3> target_cell{parent_sock.cell[0] + off[0],
                                         parent_sock.cell[1] + off[1],
                                         parent_sock.cell[2] + off[2]};
    const Direction needed_dir = opposite_dir(parent_sock.dir);

    for (usize ti = 0; ti < palette.size(); ++ti) {
        const RoomTemplate& tpl = palette[ti];
        if (tpl.role == "start") continue;
        if (placing_goal) {
            if (tpl.role != "goal") continue;
        } else {
            if (tpl.role == "goal") continue;
        }
        const auto cnt_it = st.template_counts.find(tpl.id);
        const u32 count = cnt_it == st.template_counts.end() ? 0u : cnt_it->second;
        if (tpl.max_count > 0 && count >= tpl.max_count) continue;
        if (cfg.door_policy.forbid_same_template_adjacent && tpl.id == parent_room.template_id) continue;

        f64 w = static_cast<f64>(tpl.weight);
        if (cfg.door_policy.prefer_corridor_between_chambers) {
            const bool parent_chamber = parent_room.role == "chamber";
            const bool cur_chamber = tpl.role == "chamber";
            if (parent_chamber && cur_chamber) w *= 0.25;
            if (parent_chamber && (tpl.role == "corridor" || tpl.role == "junction")) w *= 1.6;
        }
        if (tpl.min_count > count) w *= 2.5;

        const u32 max_rot = tpl.allow_rotation ? 4u : 1u;
        for (u32 rot = 0; rot < max_rot; ++rot) {
            std::array<i32, 3> wsize{};
            (void)rotate_cell({0, 0, 0}, tpl.size, rot, &wsize);
            for (usize di = 0; di < tpl.doors.size(); ++di) {
                const DoorSocket& d = tpl.doors[di];
                Direction local_dir{};
                (void)parse_dir(d.direction, local_dir);
                if (rotate_dir(local_dir, rot) != needed_dir) continue;
                if (!doors_compatible(cfg.door_policy, parent_sock.door_type, d.door_type)) continue;
                const auto rc = rotate_cell(d.cell, tpl.size, rot);
                const std::array<i32, 3> origin{target_cell[0] - rc[0],
                                                target_cell[1] - rc[1],
                                                target_cell[2] - rc[2]};
                if (!can_place_footprint(st, origin, wsize)) continue;
                out.push_back(CandidatePlacement{
                    .tpl_idx = ti,
                    .rot = rot,
                    .door_idx = di,
                    .origin = origin,
                    .score_weight = w,
                });
            }
        }
    }
    return out;
}

usize pick_weighted(const std::vector<CandidatePlacement>& cands, u64& rng) noexcept {
    f64 total = 0.0;
    for (const auto& c : cands) total += c.score_weight;
    if (!(total > 0.0)) return 0;
    f64 r = next_unit(rng) * total;
    for (usize i = 0; i < cands.size(); ++i) {
        r -= cands[i].score_weight;
        if (r <= 0.0) return i;
    }
    return cands.size() - 1;
}

void recompute_depths(std::vector<PlacedRoom>& rooms, const std::vector<DoorConnection>& doors, u32 start_id) {
    for (auto& r : rooms) r.depth = UINT32_MAX;
    if (start_id >= rooms.size()) return;
    std::vector<std::vector<u32>> adj(rooms.size());
    for (const auto& d : doors) {
        if (d.room_a < rooms.size() && d.room_b < rooms.size()) {
            adj[d.room_a].push_back(d.room_b);
            adj[d.room_b].push_back(d.room_a);
        }
    }
    std::queue<u32> q;
    rooms[start_id].depth = 0;
    q.push(start_id);
    while (!q.empty()) {
        const u32 u = q.front();
        q.pop();
        for (const u32 v : adj[u]) {
            if (rooms[v].depth == UINT32_MAX) {
                rooms[v].depth = rooms[u].depth + 1;
                q.push(v);
            }
        }
    }
}

void add_loops(AssemblyState& st, const GeneratorConfig& cfg, u64& rng, u32& loop_count) {
    if (!(cfg.door_policy.loop_probability > 0.0f)) return;
    // Map (cell, dir) -> open socket index for O(1) opposite lookup.
    struct SockPos {
        i32 x, y, z;
        u8 d;
        bool operator==(const SockPos&) const noexcept = default;
    };
    struct SockPosHash {
        usize operator()(const SockPos& k) const noexcept {
            u64 h = 0xCBF29CE484222325ull;
            h = (h ^ static_cast<u64>(static_cast<u32>(k.x))) * 0x100000001B3ull;
            h = (h ^ static_cast<u64>(static_cast<u32>(k.y))) * 0x100000001B3ull;
            h = (h ^ static_cast<u64>(static_cast<u32>(k.z))) * 0x100000001B3ull;
            h = (h ^ k.d) * 0x100000001B3ull;
            return static_cast<usize>(h);
        }
    };

    std::unordered_map<SockPos, usize, SockPosHash> open_map;
    for (usize i = 0; i < st.sockets.size(); ++i) {
        if (!st.sockets[i].connected) {
            const auto& s = st.sockets[i];
            open_map[SockPos{s.cell[0], s.cell[1], s.cell[2], static_cast<u8>(s.dir)}] = i;
        }
    }

    for (usize i = 0; i < st.sockets.size(); ++i) {
        auto& sa = st.sockets[i];
        if (sa.connected) continue;
        const auto off = dir_offset(sa.dir);
        const Direction opp = opposite_dir(sa.dir);
        const auto it = open_map.find(SockPos{
            sa.cell[0] + off[0], sa.cell[1] + off[1], sa.cell[2] + off[2], static_cast<u8>(opp)});
        if (it == open_map.end() || it->second <= i) continue;
        auto& sb = st.sockets[it->second];
        if (sb.connected || sa.room_id == sb.room_id) continue;
        if (!doors_compatible(cfg.door_policy, sa.door_type, sb.door_type)) continue;
        if (next_unit(rng) > static_cast<f64>(cfg.door_policy.loop_probability)) continue;

        sa.connected = true;
        sb.connected = true;
        const bool along_x = (sa.dir == Direction::East || sa.dir == Direction::West);
        st.doors.push_back(DoorConnection{
            .id = static_cast<u32>(st.doors.size()),
            .room_a = sa.room_id,
            .room_b = sb.room_id,
            .cell_a = sa.cell,
            .cell_b = sb.cell,
            .direction_a = dir_name(sa.dir),
            .door_type = sa.door_type,
            .world_position = door_world_pos(sa.cell, sa.dir, cfg.unit_size_m, cfg.room_height_m),
            .along_x = along_x,
            .is_loop = true,
        });
        ++loop_count;
    }
}

[[nodiscard]] bool try_assemble_once(const GeneratorConfig& cfg,
                                     const std::vector<RoomTemplate>& palette,
                                     u64 attempt_seed,
                                     AssemblyState& out_state,
                                     u32& out_loops) {
    u64 rng = attempt_seed;
    std::vector<usize> start_indices;
    for (usize i = 0; i < palette.size(); ++i) {
        if (palette[i].role == "start") start_indices.push_back(i);
    }
    if (start_indices.empty()) return false;

    const usize start_tpl_idx = start_indices[next_u64(rng) % start_indices.size()];
    const RoomTemplate& start_tpl = palette[start_tpl_idx];
    const u32 start_rot = start_tpl.allow_rotation ? static_cast<u32>(next_u64(rng) & 3u) : 0u;

    AssemblyState st;
    (void)place_room(st, start_tpl, {0, 0, 0}, start_rot, 0, cfg);

    // Maintain a rollback stack of checkpoints for ProceduralDungeon-style backtracking.
    std::vector<AssemblyState> history;
    u32 backtracks = 0;
    const u32 non_goal_target = cfg.room_count - 1;

    while (st.rooms.size() < non_goal_target) {
        std::vector<usize> open_socks;
        for (usize i = 0; i < st.sockets.size(); ++i) {
            if (!st.sockets[i].connected) open_socks.push_back(i);
        }
        if (open_socks.empty()) {
            if (!history.empty() && backtracks < cfg.max_backtracks) {
                st = std::move(history.back());
                history.pop_back();
                ++backtracks;
                continue;
            }
            break;
        }

        // Deterministic shuffle of open sockets so dead ends are skipped cleanly.
        for (usize i = open_socks.size() - 1; i > 0; --i) {
            const usize j = static_cast<usize>(next_u64(rng) % (i + 1));
            std::swap(open_socks[i], open_socks[j]);
        }

        bool placed = false;
        for (const usize si : open_socks) {
            auto cands = collect_candidates(st, st.sockets[si], palette, cfg, false);
            if (cands.empty()) continue;

            if (history.size() < 16) history.push_back(st);
            const auto& chosen = cands[pick_weighted(cands, rng)];
            const WorldSocket parent_copy = st.sockets[si];
            st.sockets[si].connected = true;
            const u32 parent_depth = st.rooms[parent_copy.room_id].depth;
            u32 child_sock_idx = 0;
            const u32 new_room_id = place_room(st, palette[chosen.tpl_idx], chosen.origin, chosen.rot,
                                               parent_depth + 1, cfg, static_cast<i32>(chosen.door_idx),
                                               &child_sock_idx);
            const auto& child_sock = st.sockets[child_sock_idx];
            const bool along_x = (parent_copy.dir == Direction::East || parent_copy.dir == Direction::West);
            st.doors.push_back(DoorConnection{
                .id = static_cast<u32>(st.doors.size()),
                .room_a = parent_copy.room_id,
                .room_b = new_room_id,
                .cell_a = parent_copy.cell,
                .cell_b = child_sock.cell,
                .direction_a = dir_name(parent_copy.dir),
                .door_type = parent_copy.door_type,
                .world_position = door_world_pos(parent_copy.cell, parent_copy.dir, cfg.unit_size_m,
                                                 cfg.room_height_m),
                .along_x = along_x,
                .is_loop = false,
            });
            placed = true;
            break;
        }

        if (!placed) {
            if (!history.empty() && backtracks < cfg.max_backtracks) {
                st = std::move(history.back());
                history.pop_back();
                ++backtracks;
            } else {
                break;
            }
        }
    }

    // Place the goal room on the deepest valid open socket (preferring depth >= min_goal_depth).
    std::vector<usize> open_socks;
    for (usize i = 0; i < st.sockets.size(); ++i) {
        if (!st.sockets[i].connected) open_socks.push_back(i);
    }
    std::ranges::stable_sort(open_socks, [&](usize a, usize b) {
        return st.rooms[st.sockets[a].room_id].depth > st.rooms[st.sockets[b].room_id].depth;
    });

    for (const usize si : open_socks) {
        auto cands = collect_candidates(st, st.sockets[si], palette, cfg, true);
        if (cands.empty()) continue;
        const auto& chosen = cands[pick_weighted(cands, rng)];
        const WorldSocket parent_copy = st.sockets[si];
        st.sockets[si].connected = true;
        const u32 parent_depth = st.rooms[parent_copy.room_id].depth;
        u32 child_sock_idx = 0;
        const u32 goal_id = place_room(st, palette[chosen.tpl_idx], chosen.origin, chosen.rot,
                                       parent_depth + 1, cfg, static_cast<i32>(chosen.door_idx),
                                       &child_sock_idx);
        const auto& child_sock = st.sockets[child_sock_idx];
        const bool along_x = (parent_copy.dir == Direction::East || parent_copy.dir == Direction::West);
        st.doors.push_back(DoorConnection{
            .id = static_cast<u32>(st.doors.size()),
            .room_a = parent_copy.room_id,
            .room_b = goal_id,
            .cell_a = parent_copy.cell,
            .cell_b = child_sock.cell,
            .direction_a = dir_name(parent_copy.dir),
            .door_type = parent_copy.door_type,
            .world_position = door_world_pos(parent_copy.cell, parent_copy.dir, cfg.unit_size_m, cfg.room_height_m),
            .along_x = along_x,
            .is_loop = false,
        });
        break;
    }

    if (!st.has_goal || st.rooms.size() < 2) return false;
    out_loops = 0;
    add_loops(st, cfg, rng, out_loops);
    recompute_depths(st.rooms, st.doors, 0);
    out_state = std::move(st);
    return true;
}

void hash_bytes(u64& h, const void* ptr, usize len) noexcept {
    const auto* p = static_cast<const u8*>(ptr);
    for (usize i = 0; i < len; ++i) {
        h = (h ^ p[i]) * 0x100000001B3ull;
    }
}

void hash_str(u64& h, std::string_view s) noexcept {
    const u64 n = s.size();
    hash_bytes(h, &n, sizeof(n));
    hash_bytes(h, s.data(), s.size());
}

} // namespace

u64 compute_layout_hash(const LevelLayout& layout) noexcept {
    u64 h = 0xCBF29CE484222325ull;
    hash_bytes(h, &layout.seed, sizeof(layout.seed));
    hash_bytes(h, &layout.start_room_id, sizeof(layout.start_room_id));
    hash_bytes(h, &layout.goal_room_id, sizeof(layout.goal_room_id));
    for (const PlacedRoom& r : layout.rooms) {
        hash_bytes(h, &r.id, sizeof(r.id));
        hash_str(h, r.template_id);
        hash_str(h, r.role);
        hash_bytes(h, r.grid_origin.data(), sizeof(r.grid_origin));
        hash_bytes(h, r.world_size.data(), sizeof(r.world_size));
        hash_bytes(h, &r.rotation_steps, sizeof(r.rotation_steps));
    }
    for (const DoorConnection& d : layout.doors) {
        hash_bytes(h, &d.id, sizeof(d.id));
        hash_bytes(h, &d.room_a, sizeof(d.room_a));
        hash_bytes(h, &d.room_b, sizeof(d.room_b));
        hash_bytes(h, d.cell_a.data(), sizeof(d.cell_a));
        hash_bytes(h, d.cell_b.data(), sizeof(d.cell_b));
        hash_str(h, d.direction_a);
        hash_str(h, d.door_type);
        const u8 loop_b = d.is_loop ? 1u : 0u;
        hash_bytes(h, &loop_b, 1);
    }
    return h;
}

LayoutVerification verify_layout(const LevelLayout& layout) {
    LayoutVerification v{};
    v.total_rooms = static_cast<u32>(layout.rooms.size());
    if (layout.rooms.empty()) {
        v.errors.push_back("layout has no rooms");
        return v;
    }

    // 1. Grid cell overlap check.
    std::unordered_map<CellKey, u32, CellKeyHash> grid;
    for (const PlacedRoom& r : layout.rooms) {
        if (r.role == "goal") ++v.goal_room_count;
        for (i32 dx = 0; dx < r.world_size[0]; ++dx) {
            for (i32 dy = 0; dy < r.world_size[1]; ++dy) {
                for (i32 dz = 0; dz < r.world_size[2]; ++dz) {
                    const CellKey k{r.grid_origin[0] + dx, r.grid_origin[1] + dy, r.grid_origin[2] + dz};
                    if (!grid.emplace(k, r.id).second) {
                        ++v.overlap_count;
                    }
                }
            }
        }
    }
    if (v.overlap_count > 0) {
        v.errors.push_back("grid cell overlap detected");
    }

    // 2. World AABB interior overlap check (epsilon 1e-3 m).
    constexpr f32 kEps = 1e-3f;
    for (usize i = 0; i < layout.rooms.size(); ++i) {
        const auto& a = layout.rooms[i];
        for (usize j = i + 1; j < layout.rooms.size(); ++j) {
            const auto& b = layout.rooms[j];
            const bool ox = (a.world_min[0] + kEps < b.world_max[0]) && (b.world_min[0] + kEps < a.world_max[0]);
            const bool oy = (a.world_min[1] + kEps < b.world_max[1]) && (b.world_min[1] + kEps < a.world_max[1]);
            const bool oz = (a.world_min[2] + kEps < b.world_max[2]) && (b.world_min[2] + kEps < a.world_max[2]);
            if (ox && oy && oz) ++v.aabb_overlap_count;
        }
    }
    if (v.aabb_overlap_count > 0) {
        v.errors.push_back("world AABB overlap detected");
    }

    // 3. Door alignment check.
    std::vector<std::vector<u32>> adj(layout.rooms.size());
    for (const DoorConnection& d : layout.doors) {
        Direction dir{};
        const bool valid_rooms = d.room_a < layout.rooms.size() && d.room_b < layout.rooms.size() &&
                                 d.room_a != d.room_b;
        const bool valid_dir = parse_dir(d.direction_a, dir);
        bool aligned = false;
        if (valid_rooms && valid_dir) {
            const auto off = dir_offset(dir);
            aligned = (d.cell_a[0] + off[0] == d.cell_b[0]) && (d.cell_a[1] + off[1] == d.cell_b[1]) &&
                      (d.cell_a[2] + off[2] == d.cell_b[2]);
            const auto it_a = grid.find(CellKey{d.cell_a[0], d.cell_a[1], d.cell_a[2]});
            const auto it_b = grid.find(CellKey{d.cell_b[0], d.cell_b[1], d.cell_b[2]});
            aligned = aligned && it_a != grid.end() && it_a->second == d.room_a && it_b != grid.end() &&
                      it_b->second == d.room_b;
        }
        if (!aligned) {
            ++v.invalid_doors;
        } else {
            adj[d.room_a].push_back(d.room_b);
            adj[d.room_b].push_back(d.room_a);
        }
    }
    if (v.invalid_doors > 0) {
        v.errors.push_back("misaligned door connection detected");
    }

    // 4. BFS reachability from start_room_id.
    if (layout.start_room_id < layout.rooms.size()) {
        std::vector<u32> dist(layout.rooms.size(), UINT32_MAX);
        std::queue<u32> q;
        dist[layout.start_room_id] = 0;
        q.push(layout.start_room_id);
        while (!q.empty()) {
            const u32 u = q.front();
            q.pop();
            ++v.reachable_rooms;
            for (const u32 nxt : adj[u]) {
                if (dist[nxt] == UINT32_MAX) {
                    dist[nxt] = dist[u] + 1;
                    q.push(nxt);
                }
            }
        }
        if (layout.goal_room_id < dist.size() && dist[layout.goal_room_id] != UINT32_MAX) {
            v.goal_depth = dist[layout.goal_room_id];
        }
    }
    v.all_reachable = (v.reachable_rooms == v.total_rooms);
    if (!v.all_reachable) {
        v.errors.push_back("not all rooms reachable from start");
    }
    if (v.goal_room_count == 0) {
        v.errors.push_back("no goal room placed");
    }
    v.valid = v.errors.empty();
    return v;
}

Result<LevelLayout> generate_modular_level(const GeneratorConfig& config) {
    if (auto ok = validate_config(config); !ok) return std::unexpected(ok.error());

    const auto t0 = std::chrono::steady_clock::now();
    const std::vector<RoomTemplate> palette =
        config.templates.empty() ? default_room_palette() : config.templates;
    const u32 max_attempts = (std::max)(config.max_attempts, 1u);

    AssemblyState best_state;
    u32 best_loops = 0;
    bool have_best = false;

    for (u32 attempt = 0; attempt < max_attempts; ++attempt) {
        const u64 attempt_seed = config.seed ^ (static_cast<u64>(attempt) * 0x9E3779B97F4A7C15ull);
        AssemblyState candidate;
        u32 loops = 0;
        if (!try_assemble_once(config, palette, attempt_seed, candidate, loops)) continue;

        const bool exact_count = candidate.rooms.size() == config.room_count;
        const u32 goal_depth = candidate.rooms[candidate.goal_room_id].depth;
        const bool good_depth = goal_depth >= (std::min)(config.door_policy.min_goal_depth, config.room_count - 1);

        if (!have_best || candidate.rooms.size() > best_state.rooms.size() ||
            (candidate.rooms.size() == best_state.rooms.size() &&
             goal_depth > best_state.rooms[best_state.goal_room_id].depth)) {
            best_state = std::move(candidate);
            best_loops = loops;
            have_best = true;
        }
        if (exact_count && good_depth) break;
    }

    if (!have_best) {
        return make_error(ErrorCode::InvalidArgument,
                          "level_gen: could not assemble a valid level from the supplied templates and policy.");
    }

    LevelLayout layout{};
    layout.seed = config.seed;
    layout.unit_size_m = config.unit_size_m;
    layout.room_height_m = config.room_height_m;
    layout.wall_thickness_m = config.wall_thickness_m;
    layout.door_width_m = config.door_width_m;
    layout.door_height_m = config.door_height_m;
    layout.start_room_id = 0;
    layout.goal_room_id = best_state.goal_room_id;
    layout.loop_count = best_loops;
    layout.rooms = std::move(best_state.rooms);
    layout.doors = std::move(best_state.doors);
    layout.verification = verify_layout(layout);
    layout.layout_hash = compute_layout_hash(layout);
    layout.generation_ms =
        std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();

    if (!layout.verification.valid) {
        return make_error(ErrorCode::SchemaValidationError, "level_gen: generated layout failed verification.");
    }
    return layout;
}

} // namespace yr::level_gen
