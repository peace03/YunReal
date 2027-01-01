// Head topology from the "Nobody" package (EddizEge/nobody, MIT): subdivided skin, eye balls, eyelid
// patch, welded normals, adjacency and the neck fade.
#include "portrait_mesh.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace yr::render::portrait {
namespace {

constexpr u32 kDefaultLevels = 3, kMaxLevels = 3;

struct Surface {
    std::vector<Quad> quads;
    u32 vertices = 0;
    std::vector<f64> values;
};

/// Catmull-Clark steps of `values` (dims per vertex) over a quad cage.
Surface subdivide(u32 levels, u32 vertices, std::vector<Quad> quads, CreaseMap creases, std::vector<f64> values, u32 dims) {
    for (u32 i = 0; i < levels; ++i) {
        const SubdivisionLevel level(vertices, std::move(quads), creases);
        values = level.carry(values, dims);
        vertices = level.fine_vertices();
        quads = level.fine_quads();
        creases = level.fine_creases();
    }
    return {std::move(quads), vertices, std::move(values)};
}

std::vector<Quad> to_quads(const std::vector<u16>& v) {
    std::vector<Quad> out(v.size() / 4);
    for (usize i = 0; i < v.size(); ++i) out[i / 4][i % 4] = v[i];
    return out;
}

bool bit_set(const std::vector<u8>& bits, usize i) {
    return ((bits[i >> 3] >> (i & 7u)) & 1u) != 0u;
}

/// Unnormalised face normals summed at the welded vertex, octahedral code in two 16-bit numbers.
std::vector<u32> rest_normals(const PortraitMesh& m) {
    std::vector<f32> sum(usize{m.skin_vertices} * 3);
    const f32* p = m.positions.data();
    for (usize t = 0; t < m.skin_triangles; ++t) {
        const u32* tri = &m.triangles[t * 3];
        std::array<f64, 3> e{}, f{};
        for (usize d = 0; d < 3; ++d) {
            e[d] = f64{p[tri[1] * 3 + d]} - p[tri[0] * 3 + d];
            f[d] = f64{p[tri[2] * 3 + d]} - p[tri[0] * 3 + d];
        }
        const std::array<f64, 3> n{e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0]};
        for (usize k = 0; k < 3; ++k) {
            f32* s = &sum[usize{m.welded[tri[k]]} * 3];
            for (usize d = 0; d < 3; ++d) s[d] = static_cast<f32>(s[d] + n[d]);
        }
    }
    std::vector<u32> out(usize{m.skin_vertices} * 2);
    for (usize i = 0; i < m.skin_vertices; ++i) {
        const f32* n = &sum[usize{m.welded[i]} * 3];
        const f64 x = n[0], y = n[1], z = n[2];
        f64 l = std::abs(x) + std::abs(y) + std::abs(z);
        if (l == 0.0) l = 1.0;
        const f64 u = z >= 0.0 ? x / l : (1.0 - std::abs(y / l)) * (x < 0.0 ? -1.0 : 1.0);
        const f64 v = z >= 0.0 ? y / l : (1.0 - std::abs(x / l)) * (y < 0.0 ? -1.0 : 1.0);
        out[i * 2] = static_cast<u16>(static_cast<i16>(32767.0 * u)) | (u32{static_cast<u16>(static_cast<i16>(32767.0 * v))} << 16);
        out[i * 2 + 1] = m.welded[i];
    }
    return out;
}

std::vector<u32> adjacency(const PortraitMesh& m) {
    const u32 n = m.vertices;
    const usize corners = usize{m.skin_triangles + m.eye_triangles} * 3;
    std::vector<u32> start(usize{n} + 1);
    for (usize i = 0; i < corners; ++i) ++start[m.welded[m.triangles[i]] + 1];
    for (usize i = 0; i < n; ++i) start[i + 1] += start[i];
    std::vector<u32> out(usize{n} + 1 + corners);
    for (usize i = 0; i <= n; ++i) out[i] = start[i] + n + 1;
    for (usize i = 0; i < corners; ++i) out[n + 1 + start[m.welded[m.triangles[i]]]++] = static_cast<u32>(i / 3);
    return out;
}

/// Distance to the open neck edge, 0 at the edge and 1 from 48 mm on (holes above 12 cm do not count).
std::vector<f32> neck_fade(const PortraitMesh& m) {
    std::vector<f32> out(m.vertices, 1.0f);
    const auto at = [&](u32 v) { return Vec3(m.positions[v * 3], m.positions[v * 3 + 1], m.positions[v * 3 + 2]); };
    std::unordered_map<u64, u32> uses;
    for (usize i = 0; i < usize{m.skin_triangles} * 3; ++i) {
        const u32 a = m.welded[m.triangles[i]];
        const u32 b = m.welded[m.triangles[i % 3 == 2 ? i - 2 : i + 1]];
        if (at(a).y <= -0.12f && at(b).y <= -0.12f) ++uses[edge_key(a, b)];
    }
    std::vector<Vec3> border;
    f32 top = -std::numeric_limits<f32>::max();
    for (const auto& [key, count] : uses) {
        if (count != 1) continue;
        border.push_back(at(static_cast<u32>(key >> 32)));
        top = std::max(top, border.back().y);
    }
    if (border.empty()) return out;
    for (u32 i = 0; i < m.skin_vertices; ++i) {
        const Vec3 p = at(i);
        if (p.y > -0.08f || p.y - top > 0.0481f) continue;
        f32 nearest = 1.0f;
        for (const Vec3& q : border) nearest = std::min(nearest, glm::dot(p - q, p - q));
        out[i] = std::clamp((std::sqrt(nearest) - 0.004f) / 0.044f, 0.0f, 1.0f);
    }
    return out;
}

} // namespace

/// The base cage is the pool's; a person moves its points and adds a displacement to the subdivided surface.
Result<PortraitMesh> build_portrait_mesh(const PortraitPackage& package) {
    std::unordered_map<std::string, PackageArray> d;
    for (const char* name : {"cage_quads", "cage_uv_quads", "base_cage", "control_offset", "cage_uvs", "cage_creases", "quad_diagonals",
                             "displacement", "displacement_scale", "skin_zone_range", "skin_zones", "proxy_triangles",
                             "eye_ball_positions", "eye_ball_triangles", "lid_patch_vertices", "lid_patch_coarse",
                             "lid_patch_nodes", "lid_patch_covers", "lid_patch_triangles"}) {
        auto a = package.read(name);
        if (!a) return std::unexpected(a.error());
        d.emplace(name, std::move(*a));
    }
    const auto rows = [&](const char* name) { return d.at(name).shape[0]; };

    // A dense cage needs fewer steps; pools without the entry take three.
    u32 levels = kDefaultLevels;
    if (const auto entry = package.read("cage_levels"); entry) {
        const auto values = entry->as<u32>();
        levels = values.empty() ? 0 : values[0];
    }
    if (levels == 0 || levels > kMaxLevels) return make_error(ErrorCode::ParseError, "Portrait package: subdivision steps.");
    CreaseMap creases;
    const auto crease = d.at("cage_creases").as<u16>();
    for (usize i = 0; i + 2 < crease.size(); i += 3) creases[edge_key(crease[i], crease[i + 1])] = crease[i + 2] / 100.0;
    auto cage = d.at("base_cage").as<f32>();
    const auto offset = d.at("control_offset").as<f32>();
    if (offset.size() != cage.size()) return make_error(ErrorCode::ParseError, "Portrait package: control offsets do not match the base cage.");
    for (usize i = 0; i < cage.size(); ++i) cage[i] += offset[i];
    const Surface shape = subdivide(levels, rows("base_cage"), to_quads(d.at("cage_quads").as<u16>()), std::move(creases),
                                    {cage.begin(), cage.end()}, 3);
    std::vector<f64> cage_uv;
    for (const u16 v : d.at("cage_uvs").as<u16>()) cage_uv.push_back(v / 65535.0);
    // Same faces, but vertices split along the UV cuts: borders stay sharp, no creases.
    const Surface chart = subdivide(levels, rows("cage_uvs"), to_quads(d.at("cage_uv_quads").as<u16>()), {}, std::move(cage_uv), 2);
    if (chart.quads.size() != shape.quads.size() || rows("displacement") != shape.vertices || rows("skin_zones") != shape.vertices) {
        return make_error(ErrorCode::ParseError, "Portrait package: the cage does not match its tables.");
    }

    PortraitMesh m;
    m.skin_vertices = chart.vertices;
    m.vertices = chart.vertices + rows("eye_ball_positions");
    m.skin_triangles = static_cast<u32>(chart.quads.size() * 2);
    m.eye_triangles = rows("eye_ball_triangles");
    m.patch_vertices = rows("lid_patch_vertices");
    m.patch_coarse = rows("lid_patch_coarse");
    m.patch_triangles = rows("lid_patch_triangles");

    std::vector<u32> place(m.skin_vertices), first(shape.vertices, ~0u);
    for (usize f = 0; f < chart.quads.size(); ++f) {
        for (usize j = 0; j < 4; ++j) place[chart.quads[f][j]] = shape.quads[f][j];
    }
    for (u32 i = 0; i < m.skin_vertices; ++i) first[place[i]] = std::min(first[place[i]], i);
    m.welded.resize(m.vertices);
    for (u32 i = 0; i < m.vertices; ++i) m.welded[i] = i < m.skin_vertices ? first[place[i]] : i;

    const auto displacement = d.at("displacement").as<i16>();
    const f64 scale = d.at("displacement_scale").as<f32>()[0];
    const auto range = d.at("skin_zone_range").as<f32>();
    if (range.size() != m.zone_range.size()) return make_error(ErrorCode::ParseError, "Portrait package: skin zone range.");
    std::ranges::copy(range, m.zone_range.begin());
    const auto zones = d.at("skin_zones").as<u16>();
    m.positions.resize(usize{m.vertices} * 3);
    m.zones.resize(usize{m.vertices} * 8);
    m.uvs.assign(usize{m.vertices} * 2, -1.0f);
    for (usize i = 0; i < m.skin_vertices; ++i) {
        const usize w = place[i];
        for (usize k = 0; k < 3; ++k) {
            m.positions[i * 3 + k] = static_cast<f32>(shape.values[w * 3 + k] + displacement[w * 3 + k] * scale);
        }
        for (usize k = 0; k < 8; ++k) m.zones[i * 8 + k] = zones[w * 8 + k];
        for (usize k = 0; k < 2; ++k) m.uvs[i * 2 + k] = static_cast<f32>(chart.values[i * 2 + k]);
    }
    if (package.has("mouth_open_shift")) {
        const auto entry = package.read("mouth_open_shift");
        if (!entry) return std::unexpected(entry.error());
        const auto shift = entry->as<f32>();
        if (shift.size() != usize{shape.vertices} * 3) return make_error(ErrorCode::ParseError, "Portrait package: mouth_open_shift.");
        m.mouth_shift.resize(usize{m.skin_vertices} * 3);
        for (usize i = 0; i < m.skin_vertices; ++i) {
            for (usize k = 0; k < 3; ++k) m.mouth_shift[i * 3 + k] = shift[usize{place[i]} * 3 + k];
        }
    }
    const auto balls = d.at("eye_ball_positions").as<f32>();
    std::ranges::copy(balls, m.positions.begin() + static_cast<std::ptrdiff_t>(usize{m.skin_vertices} * 3));
    for (usize i = 0; i < balls.size() / 3; ++i) {
        m.eye_centres[i < balls.size() / 6 ? 0 : 1] += Vec3(balls[i * 3], balls[i * 3 + 1], balls[i * 3 + 2]) / static_cast<f32>(balls.size() / 6);
    }

    const auto& diagonals = d.at("quad_diagonals").bytes;
    m.triangles.reserve(usize{m.skin_triangles + m.eye_triangles} * 3);
    for (usize f = 0; f < chart.quads.size(); ++f) {
        const auto [a, b, c, e] = chart.quads[f];
        if (bit_set(diagonals, f)) m.triangles.insert(m.triangles.end(), {a, b, c, a, c, e});
        else m.triangles.insert(m.triangles.end(), {a, b, e, b, c, e});
    }
    m.proxy = d.at("proxy_triangles").as<u32>();
    for (const u16 v : d.at("eye_ball_triangles").as<u16>()) {
        m.triangles.push_back(m.skin_vertices + v);
        m.proxy.push_back(m.skin_vertices + v);
    }
    for (const u32 v : d.at("lid_patch_triangles").as<u32>()) m.patch_corner_ids.push_back(m.vertices + v);

    m.patch_corners = d.at("lid_patch_vertices").as<u32>();
    m.patch_coarse_corners = d.at("lid_patch_coarse").as<u32>();
    m.patch_nodes = d.at("lid_patch_nodes").as<u32>();
    m.patch_cover_bits.resize((m.skin_triangles + 31u) / 32u);
    const auto& covers = d.at("lid_patch_covers").bytes;
    for (usize i = 0; i < m.skin_triangles; ++i) {
        if (bit_set(covers, i)) m.patch_cover_bits[i >> 5] |= 1u << (i & 31u);
    }
    for (usize i = 0; i < m.patch_vertices; ++i) {
        if (m.patch_corners[i * 4] >= m.skin_triangles) {
            return make_error(ErrorCode::ParseError, "Portrait package: eyelid patch triangle out of range.");
        }
    }
    if (std::ranges::any_of(m.proxy, [&](u32 v) { return v >= m.vertices; })) {
        return make_error(ErrorCode::ParseError, "Portrait package: proxy vertex out of range.");
    }
    m.rest_normals = rest_normals(m);
    m.adjacency = adjacency(m);
    m.neck_fade = neck_fade(m);
    return m;
}

} // namespace yr::render::portrait
