// Phase H-d: trim_sheet.json loading and validation, strip lookup and the constant-density quad.

#include "yunreal/asset/trim_sheet.hpp"

#include "mesh_glb_internal.hpp"
#include "yunreal/asset/asset_conditioner.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>

namespace yr::asset {

namespace {

constexpr std::string_view kRoles[] = {"wall_panel", "bevel_edge", "baseboard",  "door_frame",
                                       "pipe",       "vent",       "bolt_strip", "floor_panel"};

[[nodiscard]] std::filesystem::path utf8_path(std::string_view s) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

[[nodiscard]] std::unexpected<Error> bad(std::string message) {
    return make_error(ErrorCode::InvalidArgument, "trim_sheet: " + std::move(message));
}

/// The sheet is data: a file name inside its own folder, nothing else.
[[nodiscard]] bool sibling_file_name(std::string_view p) {
    return !p.empty() && p.find_first_of("/\\:") == std::string_view::npos && p != "." && p != "..";
}

[[nodiscard]] u32 hash_row(u32 seed, i32 row) noexcept {
    u32 h = seed * 0x9E3779B1u ^ static_cast<u32>(row) * 0x85EBCA77u;
    h = (h ^ (h >> 15u)) * 0x2C1B3C6Du;
    h = (h ^ (h >> 12u)) * 0x297A2D39u;
    return h ^ (h >> 15u);
}

} // namespace

bool trim_role_known(std::string_view role) noexcept {
    return std::ranges::find(kRoles, role) != std::end(kRoles);
}

Result<void> validate_trim_sheet(const TrimSheet& s) {
    if (s.texture_size[0] == 0 || s.texture_size[1] == 0 || s.texture_size[0] > 16384 || s.texture_size[1] > 16384) {
        return bad("texture_size must be 1-16384 px");
    }
    if (!std::isfinite(s.texels_per_meter) || s.texels_per_meter < 1.0f || s.texels_per_meter > 16384.0f) {
        return bad("texels_per_meter must be 1-16384");
    }
    if (!license_allowed(s.license.spdx)) return bad("license.spdx not in the allow list: '" + s.license.spdx + "'");
    if (!sibling_file_name(s.material)) return bad("material must be a file name next to the sheet");
    const std::pair<const TrimMap*, std::string_view> maps[] = {
        {&s.maps.albedo, ""}, {&s.maps.normal, ""}, {&s.maps.roughness, "g"}, {&s.maps.metallic, "b"}, {&s.maps.ao, "r"}};
    for (const auto& [map, channel] : maps) {
        if (!sibling_file_name(map->path)) return bad("every map (albedo, normal, roughness, metallic, ao) needs a file name");
        if (map->channel != channel) return bad("map channels must be ao r, roughness g, metallic b: " + map->path);
    }
    if (s.strips.empty() || s.strips.size() > 64) return bad("needs 1-64 strips");
    std::vector<const TrimStrip*> order;
    for (const TrimStrip& t : s.strips) {
        if (!trim_role_known(t.role)) return bad("unknown role '" + t.role + "'");
        if (!std::isfinite(t.v_min) || !std::isfinite(t.v_max) || t.v_min < 0.0f || t.v_max > 1.0f ||
            (t.v_max - t.v_min) * static_cast<f32>(s.texture_size[1]) < 1.0f) {
            return bad("strip '" + t.id + "' needs 0 <= v_min < v_max <= 1 and at least one pixel row");
        }
        if (!std::isfinite(t.pitch_m) || t.pitch_m < 0.0f || t.pitch_m > s.width_m()) {
            return bad("strip '" + t.id + "' pitch_m must be 0 to the sheet width");
        }
        for (const TrimStrip* o : order) {
            if (o->id == t.id) return bad("duplicate strip id '" + t.id + "'");
        }
        order.push_back(&t);
    }
    std::ranges::sort(order, {}, [](const TrimStrip* t) { return t->v_min; });
    const f32 gap = 2.0f * static_cast<f32>(s.gutter_px) / static_cast<f32>(s.texture_size[1]);
    for (usize i = 1; i < order.size(); ++i) {
        if (order[i]->v_min < order[i - 1]->v_max + gap - 1e-5f) {
            return bad("strips '" + order[i - 1]->id + "' and '" + order[i]->id + "' overlap or miss their gutters");
        }
    }
    return {};
}

Result<TrimSheet> parse_trim_sheet(std::string_view json) {
    TrimSheet sheet;
    if (const auto ec = glz::read_json(sheet, json)) {
        return make_error(ErrorCode::ParseError, "trim_sheet: " + glz::format_error(ec, json));
    }
    for (TrimStrip& t : sheet.strips) {
        if (t.id.empty()) t.id = t.role;
    }
    if (auto r = validate_trim_sheet(sheet); !r) return std::unexpected(r.error());
    return sheet;
}

Result<TrimSheet> load_trim_sheet(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return make_error(ErrorCode::IoError, "trim_sheet: cannot open the file");
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto sheet = parse_trim_sheet(text);
    if (!sheet) return sheet;
    const TrimMaps& m = sheet->maps;
    const std::string* files[] = {&sheet->material, &m.albedo.path, &m.normal.path,
                                  &m.roughness.path, &m.metallic.path, &m.ao.path};
    for (const std::string* file : files) {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path.parent_path() / utf8_path(*file), ec)) {
            return make_error(ErrorCode::NotFound, "trim_sheet: file not found next to the sheet", *file);
        }
    }
    return sheet;
}

const TrimStrip* find_trim_strip(const TrimSheet& sheet, std::string_view role) noexcept {
    const auto it = std::ranges::find(sheet.strips, role, &TrimStrip::role);
    if (it != sheet.strips.end()) return &*it;
    return role == "floor_panel" ? find_trim_strip(sheet, "wall_panel") : nullptr;
}

const TrimStrip* pick_trim_strip(const TrimSheet& sheet, f32 height_m) noexcept {
    const TrimStrip* best = nullptr;
    for (const TrimStrip& t : sheet.strips) {
        if (!best) {
            best = &t;
            continue;
        }
        const f32 h = sheet.strip_height_m(t);
        const f32 b = sheet.strip_height_m(*best);
        const bool covers = h + 1e-4f >= height_m;
        const bool best_covers = b + 1e-4f >= height_m;
        if (covers != best_covers ? covers : (covers ? h < b : h > b)) best = &t;
    }
    return best;
}

void append_trim_quad(MeshAsset& mesh, const TrimSheet& sheet, const TrimStrip& strip, const TrimQuad& q) {
    if (!(q.length_m > 1e-4f) || !(q.height_m > 1e-4f)) return;
    const f32 strip_h = sheet.strip_height_m(strip);
    const f32 sheet_w = sheet.width_m();
    const f32 pitch = strip.pitch_m > 0.0f ? strip.pitch_m : sheet_w;
    const u32 pitches = static_cast<u32>((std::max)(std::floor(sheet_w / pitch + 1e-3f), 1.0f));
    const std::array<f32, 3> n{q.right[1] * q.up[2] - q.right[2] * q.up[1], q.right[2] * q.up[0] - q.right[0] * q.up[2],
                               q.right[0] * q.up[1] - q.right[1] * q.up[0]};
    const f32 end = q.v0_m + q.height_m;
    for (i32 row = static_cast<i32>(std::floor(q.v0_m / strip_h + 1e-4f));; ++row) {
        const f32 base = static_cast<f32>(row) * strip_h;
        const f32 lo = (std::max)(q.v0_m, base);
        const f32 hi = (std::min)(end, base + strip_h);
        if (lo >= end - 1e-4f) break;
        if (hi - lo < 1e-4f) continue;
        const f32 shift =
            q.shift_seed != 0 ? static_cast<f32>(hash_row(q.shift_seed, row) % pitches) * pitch : 0.0f;
        // Whole sheet widths do not change the sample: keep U small for float precision.
        const f32 u_m = q.u0_m + shift - std::floor((q.u0_m + shift) / sheet_w) * sheet_w;
        const u32 first = static_cast<u32>(mesh.vertices.size());
        for (const auto& [a, b] : {std::pair{0.0f, lo}, {q.length_m, lo}, {q.length_m, hi}, {0.0f, hi}}) {
            Vertex v{.normal = n, .tangent = {q.right[0], q.right[1], q.right[2], 1.0f}};
            for (usize i = 0; i < 3; ++i) v.position[i] = q.corner[i] + q.right[i] * a + q.up[i] * (b - q.v0_m);
            const f32 t = std::clamp((b - base) / strip_h, 0.0f, 1.0f);
            v.uv0 = {(u_m + a) / sheet_w, strip.v_max + (strip.v_min - strip.v_max) * t};
            mesh.vertices.push_back(v);
        }
        for (const u32 i : {0u, 1u, 2u, 0u, 2u, 3u}) mesh.indices.push_back(first + i);
    }
}

TrimMeshStats measure_trim_mesh(const MeshAsset& mesh, const TrimSheet& sheet, f32 scale) {
    TrimMeshStats stats{.density_min = HUGE_VALF};
    for (const TrimStrip& t : sheet.strips) stats.area_m2.emplace_back(t.id, 0.0f);
    for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const Vertex* v[3] = {&mesh.vertices[mesh.indices[i]], &mesh.vertices[mesh.indices[i + 1]],
                              &mesh.vertices[mesh.indices[i + 2]]};
        f64 e[2][3];
        f64 d[2][2];
        for (usize k = 0; k < 2; ++k) {
            for (usize a = 0; a < 3; ++a) e[k][a] = (static_cast<f64>(v[k + 1]->position[a]) - v[0]->position[a]) * scale;
            for (usize a = 0; a < 2; ++a) d[k][a] = (static_cast<f64>(v[k + 1]->uv0[a]) - v[0]->uv0[a]) * sheet.texture_size[a];
        }
        const auto dot = [&](usize a, usize b) { return e[a][0] * e[b][0] + e[a][1] * e[b][1] + e[a][2] * e[b][2]; };
        const f64 x1 = std::sqrt(dot(0, 0));
        const f64 x2 = x1 > 0.0 ? dot(0, 1) / x1 : 0.0;
        const f64 y2 = std::sqrt((std::max)(dot(1, 1) - x2 * x2, 0.0));
        ++stats.triangles;
        // Slivers from row cuts carry no visible texels and only float noise.
        if (x1 * y2 < 1e-5 || y2 < 1e-3 || x1 < 1e-3) continue;
        // Texture gradient on the triangle plane, then its two singular values (texels per meter).
        const f64 ax = d[0][0] / x1, ay = d[0][1] / x1;
        const f64 bx = (d[1][0] - ax * x2) / y2, by = (d[1][1] - ay * x2) / y2;
        const f64 sum = ax * ax + ay * ay + bx * bx + by * by;
        const f64 det = std::abs(ax * by - ay * bx);
        const f64 root = std::sqrt((std::max)(sum * sum * 0.25 - det * det, 0.0));
        stats.density_max = (std::max)(stats.density_max, static_cast<f32>(std::sqrt(sum * 0.5 + root)));
        stats.density_min = (std::min)(stats.density_min, static_cast<f32>(std::sqrt((std::max)(sum * 0.5 - root, 0.0))));
        const auto [lo, hi] = std::minmax({v[0]->uv0[1], v[1]->uv0[1], v[2]->uv0[1]});
        bool inside = false;
        for (usize s = 0; s < sheet.strips.size() && !inside; ++s) {
            inside = lo >= sheet.strips[s].v_min - 1e-5f && hi <= sheet.strips[s].v_max + 1e-5f;
            if (inside) stats.area_m2[s].second += static_cast<f32>(x1 * y2 * 0.5);
        }
        stats.outside_strip += inside ? 0u : 1u;
    }
    if (stats.density_max == 0.0f) stats.density_min = 0.0f;
    return stats;
}

Result<void> write_trim_glb(const MeshAsset& mesh, const std::filesystem::path& path) {
    const GlbMesh part{.name = mesh.name, .mesh = &mesh, .material = 0};
    const GlbMaterial material{.name = "trim_sheet"};
    auto glb = write_mesh_glb({&part, 1}, {&material, 1}, 128u * 1024u * 1024u);
    if (!glb) return std::unexpected(glb.error());
    std::error_code ec;
    if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(glb->bytes.data()), static_cast<std::streamsize>(glb->bytes.size()));
    if (!out) return make_error(ErrorCode::IoError, "trim_sheet: cannot write the .glb");
    return {};
}

} // namespace yr::asset
