// Phase H-d: assembles the visuals of a modular level from trim-sheet strips (see trim_level.hpp).

#include "yunreal/level_gen/trim_level.hpp"

#include "trim_level_internal.hpp"
#include "yunreal/level_gen/dungeon_generator.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace yr::level_gen {

namespace {

using V3 = std::array<f32, 3>;
using asset::TrimStrip;

constexpr f32 kSlab = 0.20f;          // build_scene_document slab thickness
constexpr f32 kSkirtDepth = 0.02f;    // baseboard / ceiling trim relief
constexpr f32 kFrameDepth = 0.03f;    // door frame relief
constexpr f32 kColumnChamfer = 0.05f; // 45 degree corner cut of columns and crates
constexpr V3 kUp{0.0f, 1.0f, 0.0f};

[[nodiscard]] V3 add(const V3& a, const V3& d, f32 s) { return {a[0] + d[0] * s, a[1] + d[1] * s, a[2] + d[2] * s}; }
[[nodiscard]] V3 neg(const V3& a) { return {-a[0], -a[1], -a[2]}; }
[[nodiscard]] f32 dot(const V3& a, const V3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
[[nodiscard]] V3 cross(const V3& a, const V3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

struct Strips {
    const TrimStrip* wall = nullptr;
    const TrimStrip* bevel = nullptr;
    const TrimStrip* base = nullptr;
    const TrimStrip* door = nullptr;
    const TrimStrip* pipe = nullptr;
    const TrimStrip* vent = nullptr;
    const TrimStrip* bolt = nullptr;
    const TrimStrip* floor = nullptr;
};

class Builder {
public:
    const Strips& s;

    Builder(asset::MeshAsset& mesh, const asset::TrimSheet& sheet, const Strips& strips)
        : s(strips), mesh_(mesh), sheet_(sheet) {}

    [[nodiscard]] f32 h(const TrimStrip* strip) const { return sheet_.strip_height_m(*strip); }

    /// U continues in world space along `right`; V starts at the quad's lower edge.
    void quad(const TrimStrip* strip, const V3& corner, const V3& right, const V3& up, f32 length, f32 height,
              f32 v0 = 0.0f, u32 seed = 0) {
        asset::append_trim_quad(mesh_, sheet_, *strip,
                                {.corner = corner, .right = right, .up = up, .length_m = length, .height_m = height,
                                 .u0_m = dot(corner, right), .v0_m = v0, .shift_seed = seed});
    }

    /// Wall cladding: rows start above the baseboard, so every face of one plane lines up.
    void cladding(const V3& corner, const V3& right, f32 length, f32 height, f32 above_floor) {
        const f32 row = h(s.wall);
        const V3 n = cross(right, kUp);
        const u32 seed = 1u + static_cast<u32>(static_cast<i32>(std::lround(dot(corner, n) * 8.0f)) * 31 +
                                               static_cast<i32>(std::lround(n[0] + 2.0f * n[2])));
        quad(s.wall, corner, right, kUp, length, height, above_floor - h(s.base) + row, seed);
    }

    /// Profile that stands `depth` off a surface: front strip plus the two bevelled long edges.
    /// `corner` lies on the surface; `n` = cross(right, up).
    void moulding(const TrimStrip* strip, const V3& corner, const V3& right, const V3& up, f32 length, f32 height,
                  f32 depth) {
        if (!(length > 1e-3f)) return;
        const V3 n = cross(right, up);
        const V3 front = add(corner, n, depth);
        quad(strip, front, right, up, length, height);
        quad(s.bevel, add(front, up, height), right, neg(n), length, depth); // edge facing +up
        quad(s.bevel, corner, right, n, length, depth);                     // edge facing -up
        cap(corner, right, up, n, height, depth);
        cap(add(corner, right, length), neg(right), up, n, height, depth);
    }

    /// Square column / crate with 45 degree edges; `cladding` faces, bevel_edge corners.
    void column(const V3& center, f32 half, f32 y0, f32 height, bool skirts, bool top) {
        const V3 axes[4] = {{1, 0, 0}, {0, 0, -1}, {-1, 0, 0}, {0, 0, 1}};
        const f32 c = kColumnChamfer;
        const f32 side = 2.0f * (half - c);
        const V3 mid{center[0], y0, center[2]};
        for (usize i = 0; i < 4; ++i) {
            const V3 right = axes[i];
            const V3 n = cross(right, kUp);
            const V3 corner = add(add(mid, n, half), right, -side * 0.5f);
            // Local U: the panel is centred on the column instead of cut by the world grid.
            asset::append_trim_quad(mesh_, sheet_, *s.wall,
                                    {.corner = corner, .right = right, .up = kUp, .length_m = side, .height_m = height,
                                     .u0_m = 0.5f * (s.wall->pitch_m - side), .v0_m = 0.5f * (std::max)(h(s.wall) - height, 0.0f)});
            const V3 next = axes[(i + 1) % 4]; // chamfer between this face and the next one
            const f32 d = std::numbers::sqrt2_v<f32> * 0.5f;
            const V3 across{(right[0] + next[0]) * d, 0.0f, (right[2] + next[2]) * d};
            const f32 cut = c * std::numbers::sqrt2_v<f32>;
            quad(s.bevel, add(add(add(mid, n, half), right, side * 0.5f), across, cut), kUp, neg(across), height, cut);
            if (skirts) {
                moulding(s.base, corner, right, kUp, side, h(s.base), kSkirtDepth);
                moulding(s.bolt, add(corner, kUp, height - h(s.bolt)), right, kUp, side, h(s.bolt), kSkirtDepth);
            }
        }
        if (top) {
            quad(s.vent, {center[0] - half + c, y0 + height, center[2] + half}, {1, 0, 0}, {0, 0, -1}, side, 2.0f * half);
            for (const f32 sx : {-1.0f, 1.0f}) {
                quad(s.bevel, {sx < 0.0f ? center[0] - half : center[0] + half - c, y0 + height, center[2] + half - c},
                     {1, 0, 0}, {0, 0, -1}, c, side);
            }
        }
    }

    /// Axis-aligned thin box resting on a surface: top strip and bevelled sides.
    void plate(const TrimStrip* strip, const V3& min, f32 size_x, f32 size_z, f32 height) {
        quad(strip, {min[0], min[1] + height, min[2] + size_z}, {1, 0, 0}, {0, 0, -1}, size_x, size_z);
        const V3 p[4] = {{min[0], min[1], min[2] + size_z}, {min[0] + size_x, min[1], min[2] + size_z},
                         {min[0] + size_x, min[1], min[2]}, min};
        const V3 r[4] = {{1, 0, 0}, {0, 0, -1}, {-1, 0, 0}, {0, 0, 1}};
        for (usize i = 0; i < 4; ++i) quad(s.bevel, p[i], r[i], kUp, i % 2 == 0 ? size_x : size_z, height);
    }

    /// Octagonal pipe from `a` along `dir`; the strip wraps the circumference exactly once.
    void pipe(const V3& a, const V3& dir, f32 length) {
        constexpr u32 kSides = 8;
        const f32 facet = h(s.pipe) / static_cast<f32>(kSides);
        const f32 step = 2.0f * std::numbers::pi_v<f32> / static_cast<f32>(kSides);
        const f32 radius = facet / (2.0f * std::sin(step * 0.5f));
        const V3 side = cross(kUp, dir);
        const auto rim = [&](u32 i) {
            const f32 t = step * static_cast<f32>(i);
            return add(add(a, side, radius * std::cos(t)), kUp, radius * std::sin(t));
        };
        for (u32 i = 0; i < kSides; ++i) {
            const V3 p0 = rim(i);
            const V3 p1 = rim(i + 1);
            const V3 up{(p1[0] - p0[0]) / facet, (p1[1] - p0[1]) / facet, (p1[2] - p0[2]) / facet};
            const usize first = mesh_.vertices.size();
            quad(s.pipe, add(p0, dir, length), neg(dir), up, length, facet, facet * static_cast<f32>(i));
            for (usize v = first; v < mesh_.vertices.size(); ++v) { // smooth round normals
                asset::Vertex& vert = mesh_.vertices[v];
                const V3 rel{vert.position[0] - a[0], vert.position[1] - a[1], vert.position[2] - a[2]};
                const V3 radial = add(rel, dir, -dot(rel, dir));
                const f32 len = (std::max)(std::sqrt(dot(radial, radial)), 1e-6f);
                vert.normal = {radial[0] / len, radial[1] / len, radial[2] / len};
            }
        }
    }

private:
    void cap(const V3& corner, const V3& inward, const V3& up, const V3& n, f32 height, f32 depth) {
        // End face of a moulding, looking along `inward`: runs the bevel strip along its height.
        const V3 out = neg(inward);
        const V3 across = cross(out, up); // cross(up, across) = out
        const V3 start = dot(across, n) > 0.0f ? corner : add(corner, n, depth);
        quad(s.bevel, start, up, across, height, depth);
    }

    asset::MeshAsset& mesh_;
    const asset::TrimSheet& sheet_;
};

[[nodiscard]] Result<Strips> resolve_strips(const asset::TrimSheet& sheet) {
    Strips s;
    const std::pair<const TrimStrip**, const char*> slots[] = {
        {&s.wall, "wall_panel"}, {&s.bevel, "bevel_edge"}, {&s.base, "baseboard"},  {&s.door, "door_frame"},
        {&s.pipe, "pipe"},       {&s.vent, "vent"},        {&s.bolt, "bolt_strip"}, {&s.floor, "floor_panel"}};
    for (const auto& [slot, role] : slots) {
        *slot = asset::find_trim_strip(sheet, role);
        if (*slot == nullptr) {
            return make_error(ErrorCode::InvalidArgument, "level_gen: the trim sheet has no strip for a role", role);
        }
    }
    return s;
}

void add_wall_side(Builder& b, const trim_detail::WallSide& w, const LevelLayout& layout, bool open_top) {
    const f32 u = layout.unit_size_m;
    const f32 h = layout.room_height_m;
    const V3 r = w.right;
    const V3 left = add(w.corner, r, -w.left_ext_m);
    const f32 length = u + w.left_ext_m + w.right_ext_m;
    const f32 door_l = w.left_ext_m + u * 0.5f - w.door_half_width_m;
    const f32 door_r = door_l + 2.0f * w.door_half_width_m;
    if (!w.has_door) {
        b.cladding(left, r, length, h, 0.0f);
    } else {
        b.cladding(left, r, door_l, h, 0.0f);
        b.cladding(add(left, r, door_r), r, length - door_r, h, 0.0f);
        b.cladding(add(add(left, r, door_l), kUp, w.door_height_m), r, door_r - door_l, h - w.door_height_m,
                   w.door_height_m);
    }
    const f32 fw = b.h(b.s.door);
    if (w.has_door) {
        const V3 jl = add(left, r, door_l);
        const V3 jr = add(left, r, door_r);
        // Strips run up the jambs and across the header; the header covers the jamb tops.
        b.moulding(b.s.door, jl, kUp, neg(r), w.door_height_m, fw, kFrameDepth);
        b.moulding(b.s.door, add(jr, r, fw), kUp, neg(r), w.door_height_m, fw, kFrameDepth);
        b.moulding(b.s.door, add(add(jl, r, -fw), kUp, w.door_height_m), r, kUp, door_r - door_l + 2.0f * fw,
                   (std::min)(fw, h - w.door_height_m), kFrameDepth);
    }
    if (!w.interior) return;
    const f32 base_h = b.h(b.s.base);
    if (w.has_door) {
        b.moulding(b.s.base, left, r, kUp, door_l - fw, base_h, kSkirtDepth);
        b.moulding(b.s.base, add(left, r, door_r + fw), r, kUp, length - door_r - fw, base_h, kSkirtDepth);
    } else {
        b.moulding(b.s.base, left, r, kUp, length, base_h, kSkirtDepth);
    }
    if (!open_top) {
        const f32 trim_h = b.h(b.s.bolt);
        b.moulding(b.s.bolt, add(left, kUp, h - trim_h), r, kUp, length, trim_h, kSkirtDepth);
    }
}

/// Reveal of a door opening (jamb and header thickness): door_frame strip between two bevels.
void add_door_reveal(Builder& b, const trim_detail::WallSide& w, const LevelLayout& layout) {
    const f32 depth = layout.wall_thickness_m + 2.0f * kFrameDepth;
    const f32 middle = (std::min)(b.h(b.s.door), depth);
    const f32 edge = 0.5f * (depth - middle);
    const V3 n = w.normal;
    const V3 mid = add(w.corner, w.right, layout.unit_size_m * 0.5f);
    const V3 front = add(mid, n, kFrameDepth);
    // (start on the viewer's side, strip direction, direction across the wall thickness)
    const auto band = [&](const V3& start, const V3& along, f32 length, bool from_front) {
        const V3 across = from_front ? neg(n) : n;
        V3 at = from_front ? start : add(start, n, -depth);
        for (const auto& [strip, size] : {std::pair{b.s.bevel, edge}, {b.s.door, middle}, {b.s.bevel, edge}}) {
            b.quad(strip, at, along, across, length, size);
            at = add(at, across, size);
        }
    };
    const f32 hw = w.door_half_width_m;
    // Outward normals: left jamb faces +right, right jamb faces -right, header faces down.
    band(add(front, w.right, -hw), kUp, w.door_height_m, dot(cross(kUp, neg(n)), w.right) > 0.0f);
    band(add(front, w.right, hw), kUp, w.door_height_m, dot(cross(kUp, neg(n)), w.right) < 0.0f);
    band(add(add(front, w.right, -hw), kUp, w.door_height_m), w.right, 2.0f * hw, dot(cross(w.right, neg(n)), kUp) < 0.0f);
    // Walkway threshold grate, no taller than the scene builder's 2 cm accent.
    const f32 t = (std::min)(layout.wall_thickness_m + 0.14f, b.h(b.s.vent));
    const V3 c = add(mid, n, -0.5f * layout.wall_thickness_m);
    const bool wall_along_x = std::abs(w.right[0]) > 0.5f;
    if (wall_along_x) {
        b.plate(b.s.vent, {c[0] - hw, c[1], c[2] - t * 0.5f}, 2.0f * hw, t, 0.02f);
    } else {
        // plate() runs strips along X, so this one is laid by hand along Z.
        const V3 along{0, 0, -1};
        const V3 p{c[0] - t * 0.5f, c[1] + 0.02f, c[2] + hw};
        b.quad(b.s.vent, add(p, {1, 0, 0}, t), along, {-1, 0, 0}, 2.0f * hw, t);
        b.quad(b.s.bevel, {p[0] + t, c[1], p[2]}, along, kUp, 2.0f * hw, 0.02f);
        b.quad(b.s.bevel, {p[0], c[1], c[2] - hw}, {0, 0, 1}, kUp, 2.0f * hw, 0.02f);
    }
}

void add_room(Builder& b, const PlacedRoom& r, const LevelLayout& layout, const GeneratorConfig& config) {
    const f32 h = layout.room_height_m;
    const f32 y = r.world_min[1];
    const f32 sx = r.world_max[0] - r.world_min[0];
    const f32 sz = r.world_max[2] - r.world_min[2];
    const f32 half_wall = layout.wall_thickness_m * 0.5f;
    const V3 x{1, 0, 0};
    const V3 z{0, 0, 1};
    const u32 seed = r.id * 2u + 101u;
    const bool open = config.ceiling_mode == "open";

    // Slabs. V is anchored to the world Z grid so neighbouring rooms continue the tile rows.
    const auto slab = [&](const TrimStrip* top, const TrimStrip* bottom, f32 y0, f32 y1) {
        b.quad(top, {r.world_min[0], y1, r.world_max[2]}, x, neg(z), sx, sz, -r.world_max[2], seed);
        b.quad(bottom, {r.world_min[0], y0, r.world_min[2]}, x, z, sx, sz, r.world_min[2], seed + 1u);
        b.quad(b.s.base, {r.world_min[0], y0, r.world_max[2]}, x, kUp, sx, y1 - y0);
        b.quad(b.s.base, {r.world_max[0], y0, r.world_min[2]}, neg(x), kUp, sx, y1 - y0);
        b.quad(b.s.base, {r.world_max[0], y0, r.world_max[2]}, neg(z), kUp, sz, y1 - y0);
        b.quad(b.s.base, {r.world_min[0], y0, r.world_min[2]}, z, kUp, sz, y1 - y0);
    };
    slab(b.s.floor, b.s.floor, y - kSlab, y);

    if (!open) {
        slab(b.s.wall, b.s.wall, y + h, y + h + kSlab);
        // Ventilation run along the room's long axis and two pipes on one side wall above the doors.
        const bool along_x = sx >= sz;
        const f32 span = (along_x ? sx : sz) - 2.0f * half_wall;
        const V3 dir = along_x ? x : z;
        const V3 across = cross(dir, kUp); // cross(dir, across) = -Y
        const f32 vent = b.h(b.s.vent);
        const V3 mid{r.world_center[0], y + h, r.world_center[2]};
        b.moulding(b.s.vent, add(add(mid, dir, -span * 0.5f), across, -vent * 0.5f), dir, across, span, vent, 0.04f);
        const f32 side = 0.5f * (along_x ? sz : sx) - half_wall;
        for (const f32 k : {0.0f, 1.0f}) {
            const V3 start = add(add(mid, dir, -span * 0.5f), across, side - 0.05f);
            b.pipe(add(start, kUp, -b.h(b.s.bolt) - 0.09f - 0.10f * k), dir, span);
        }
        const f32 f = 0.7f; // light housing around build_scene_document's point light
        const V3 fix{mid[0], mid[1] - 0.10f, mid[2]};
        b.quad(b.s.floor, {fix[0] - f * 0.5f, fix[1], fix[2] - f * 0.5f}, x, z, f, f, 0.15f);
        const V3 corner[4] = {{fix[0] - f * 0.5f, fix[1], fix[2] + f * 0.5f}, {fix[0] + f * 0.5f, fix[1], fix[2] + f * 0.5f},
                              {fix[0] + f * 0.5f, fix[1], fix[2] - f * 0.5f}, {fix[0] - f * 0.5f, fix[1], fix[2] - f * 0.5f}};
        const V3 run[4] = {x, neg(z), neg(x), z};
        for (usize i = 0; i < 4; ++i) b.quad(b.s.bolt, corner[i], run[i], kUp, f, 0.10f);
    }

    if (!config.add_props) return;
    // Same props as build_scene_document (their colliders stay).
    const V3 a{r.world_min[0] + 0.65f, y, r.world_min[2] + 0.65f};
    const V3 c{r.world_max[0] - 0.65f, y, r.world_max[2] - 0.65f};
    if (r.role == "goal") {
        b.plate(b.s.floor, {r.world_center[0] - 0.65f, y, r.world_center[2] - 0.65f}, 1.3f, 1.3f, 0.08f);
        b.column(a, 0.24f, y, h, true, open);
        b.column(c, 0.24f, y, h, true, open);
    } else if (r.role == "chamber" && r.world_size[0] >= 2 && r.world_size[2] >= 2) {
        b.column(a, 0.26f, y, h, true, open);
        b.column(c, 0.26f, y, h, true, open);
        if (r.world_size[0] >= 3 || r.world_size[2] >= 3) {
            b.column({r.world_min[0] + 0.72f, y, r.world_max[2] - 0.72f}, 0.40f, y, 0.80f, false, true);
        }
    } else if (r.role == "start" && r.world_size[0] >= 2 && r.world_size[2] >= 2) {
        b.plate(b.s.floor, {r.world_center[0] - 0.7f, y, r.world_center[2] - 0.7f}, 1.4f, 1.4f, 0.03f);
    }
}

} // namespace

Result<asset::MeshAsset> build_trim_mesh(const LevelLayout& layout, const GeneratorConfig& config,
                                         const asset::TrimSheet& sheet) {
    if (layout.rooms.empty()) {
        return make_error(ErrorCode::InvalidArgument, "level_gen: cannot build trim visuals from an empty layout.");
    }
    if (auto r = asset::validate_trim_sheet(sheet); !r) return std::unexpected(r.error());
    const auto strips = resolve_strips(sheet);
    if (!strips) return std::unexpected(strips.error());
    asset::MeshAsset mesh;
    mesh.name = "level_trim";
    Builder b(mesh, sheet, *strips);
    const bool open = config.ceiling_mode == "open";
    const auto sides = trim_detail::collect_wall_sides(layout);
    for (usize i = 0; i < sides.size(); ++i) {
        add_wall_side(b, sides[i], layout, open);
        if (i % 2 == 0 && sides[i].has_door) add_door_reveal(b, sides[i], layout); // once per wall
        if (open && i % 2 == 0) { // cutaway view: close the wall tops
            const auto& w = sides[i];
            const V3 top = add(add(w.corner, w.right, -w.left_ext_m), kUp, layout.room_height_m);
            b.quad(b.s.base, top, w.right, neg(w.normal), layout.unit_size_m + w.left_ext_m + w.right_ext_m,
                   layout.wall_thickness_m);
        }
    }
    for (const PlacedRoom& r : layout.rooms) add_room(b, r, layout, config);
    return mesh;
}

} // namespace yr::level_gen
