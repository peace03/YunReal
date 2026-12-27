// Phase J-3: skin recipe and the per-character data of render::SkinShading (skin_look.hpp).
#include "yunreal/animation/skin_look.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <unordered_map>

namespace yr::animation {

Result<SkinRecipe> parse_skin_recipe(std::string_view json) {
    SkinRecipe r{};
    const std::string text(json);
    if (auto ec = glz::read<glz::opts{.error_on_unknown_keys = true}>(r, text); ec) {
        return make_error(ErrorCode::ParseError, "Invalid .skin.json.", glz::format_error(ec, text));
    }
    if (auto ok = validate_skin_recipe(r); !ok) return std::unexpected(ok.error());
    return r;
}

Result<void> validate_skin_recipe(const SkinRecipe& r) {
    std::string bad;
    const auto in = [&](const char* what, f32 v, f32 lo, f32 hi) {
        if (bad.empty() && !(std::isfinite(v) && v >= lo && v <= hi)) bad = what;
    };
    const auto colour = [&](const char* what, const std::array<f32, 3>& c) {
        for (const f32 v : c) in(what, v, 0.0f, 1.0f);
    };
    if (r.version != 1) bad = "version";
    in("maps.tile_m", r.maps.tile_m, 0.01f, 1.0f);
    colour("tone.color", r.tone.color);
    colour("tone.lips", r.tone.lips);
    in("tone.map_strength", r.tone.map_strength, 0.0f, 2.0f);
    in("tone.blotches", r.tone.blotches, 0.0f, 1.0f);
    in("tone.redness", r.tone.redness, 0.0f, 1.0f);
    in("tone.lips_strength", r.tone.lips_strength, 0.0f, 1.0f);
    in("surface.roughness", r.surface.roughness, 0.1f, 1.0f);
    in("surface.roughness_map", r.surface.roughness_map, 0.0f, 3.0f);
    in("surface.bump", r.surface.bump, 0.0f, 4.0f);
    in("surface.oil", r.surface.oil, 0.0f, 1.0f);
    in("surface.specular", r.surface.specular, 0.0f, 2.0f);
    in("scatter.strength", r.scatter.strength, 0.0f, 1.0f);
    in("scatter.width", r.scatter.width, 0.1f, 4.0f);
    in("scatter.transmission", r.scatter.transmission, 0.0f, 2.0f);
    in("brows.strength", r.brows.strength, 0.0f, 1.0f);
    colour("brows.color", r.brows.color);
    in("brows.lash_line", r.brows.lash_line, 0.0f, 1.0f);
    colour("eyes.iris", r.eyes.iris);
    colour("eyes.iris_inner", r.eyes.iris_inner);
    colour("eyes.sclera", r.eyes.sclera);
    in("eyes.iris_radius_mm", r.eyes.iris_radius_mm, 3.0f, 9.0f);
    in("eyes.pupil", r.eyes.pupil, 0.1f, 0.8f);
    in("eyes.veins", r.eyes.veins, 0.0f, 1.0f);
    in("eyes.roughness", r.eyes.roughness, 0.02f, 0.5f);
    in("eyes.lid_shadow", r.eyes.lid_shadow, 0.0f, 1.0f);
    in("wrinkles.strength", r.wrinkles.strength, 0.0f, 2.0f);
    in("wrinkles.tension", r.wrinkles.tension, 0.0f, 1.0f);
    in("lashes.count", static_cast<f32>(r.lashes.count), 30.0f, 60.0f);
    in("lashes.length_mm", r.lashes.length_mm, 1.0f, 16.0f);
    in("lashes.lower_length_mm", r.lashes.lower_length_mm, 1.0f, 12.0f);
    in("lashes.curl_deg", r.lashes.curl_deg, 5.0f, 150.0f);
    in("lashes.width_mm", r.lashes.width_mm, 0.03f, 0.3f);
    colour("lashes.color", r.lashes.color);
    in("lashes.contact_ao", r.lashes.contact_ao, 0.0f, 1.0f);
    colour("portrait.flush_color", r.portrait.flush_color);
    for (const auto& [what, v] : {std::pair{"portrait.flush", r.portrait.flush}, {"portrait.lid_tint", r.portrait.lid_tint},
                                  {"portrait.crease_shade", r.portrait.crease_shade}, {"portrait.lip_gradient", r.portrait.lip_gradient},
                                  {"portrait.lip_lines", r.portrait.lip_lines}, {"portrait.lip_gloss", r.portrait.lip_gloss},
                                  {"portrait.tear", r.portrait.tear}, {"portrait.scalp_shade", r.portrait.scalp_shade}, {"portrait.limbus", r.portrait.limbus},
                                  {"brow_strands.opacity", r.brow_strands.opacity}, {"brow_strands.tint", r.brow_strands.tint}}) {
        in(what, v, 0.0f, 1.0f);
    }
    in("portrait.crease_mm", r.portrait.crease_mm, 0.0f, 8.0f);
    in("portrait.catchlight", r.portrait.catchlight, 0.0f, 2.0f);
    const BrowStrandRecipe& b = r.brow_strands;
    in("brow_strands.count", static_cast<f32>(b.count), 60.0f, 600.0f);
    in("brow_strands.height_mm", b.height_mm, 10.0f, 32.0f);
    in("brow_strands.arch_mm", b.arch_mm, -2.0f, 6.0f);
    in("brow_strands.tail_drop_mm", b.tail_drop_mm, -2.0f, 8.0f);
    in("brow_strands.tilt_mm", b.tilt_mm, -4.0f, 8.0f);
    in("brow_strands.inner", b.inner, -1.6f, 0.0f);
    in("brow_strands.outer", b.outer, 0.5f, 2.2f);
    in("brow_strands.thickness_mm", b.thickness_mm, 1.0f, 12.0f);
    in("brow_strands.length_mm", b.length_mm, 2.0f, 14.0f);
    in("brow_strands.width_mm", b.width_mm, 0.03f, 0.3f);
    colour("brow_strands.color", b.color);
    for (const f32 g : r.eyes.gaze_deg) in("eyes.gaze_deg", g, -35.0f, 35.0f);
    if (!bad.empty()) return make_error(ErrorCode::InvalidArgument, "Skin recipe value out of range.", bad);
    return {};
}

namespace {

/// Solves the normal equations of a least-squares fit (n unknowns) by Gaussian elimination.
template <usize N>
[[nodiscard]] bool solve(std::array<std::array<f64, N + 1>, N>& m, std::array<f64, N>& x) {
    for (usize c = 0; c < N; ++c) {
        usize p = c;
        for (usize r = c + 1; r < N; ++r) {
            if (std::abs(m[r][c]) > std::abs(m[p][c])) p = r;
        }
        if (std::abs(m[p][c]) < 1e-14) return false;
        std::swap(m[c], m[p]);
        for (usize r = 0; r < N; ++r) {
            if (r == c) continue;
            const f64 k = m[r][c] / m[c][c];
            for (usize q = c; q <= N; ++q) m[r][q] -= k * m[c][q];
        }
    }
    for (usize c = 0; c < N; ++c) x[c] = m[c][N] / m[c][c];
    return true;
}

template <usize N>
void add_row(std::array<std::array<f64, N + 1>, N>& m, const std::array<f64, N>& a, f64 b) {
    for (usize r = 0; r < N; ++r) {
        for (usize c = 0; c < N; ++c) m[r][c] += a[r] * a[c];
        m[r][N] += a[r] * b;
    }
}

[[nodiscard]] bool fit_margin(std::span<const Vec3> pts, f32 cx, std::array<f32, 3>& out) {
    constexpr f64 kMm = 1000.0;
    std::array<std::array<f64, 4>, 3> m{};
    for (const Vec3& p : pts) {
        const f64 x = static_cast<f64>(p.x - cx) * kMm;
        add_row<3>(m, {1.0, x, x * x}, static_cast<f64>(p.y));
    }
    std::array<f64, 3> c{};
    if (pts.size() < 4 || !solve<3>(m, c)) return false;
    out = {static_cast<f32>(c[0]), static_cast<f32>(c[1] * kMm), static_cast<f32>(c[2] * kMm * kMm)};
    return true;
}

} // namespace

Result<EyeOpening> fit_eye(std::span<const Vec3> positions, const SkinFaceInput& face, u32 side) {
    if (side > 1u || !(face.eye_half_width > 0.002f)) return make_error(ErrorCode::NotFound, "The face has no eye opening.");
    const Vec3 at = face.eye[side];
    struct Rim {
        Vec3 p;
        u32 v;
    };
    std::vector<Rim> found;
    f32 front = -1e9f;
    for (const u32 v : face.rims) {
        if (v >= positions.size()) continue;
        const Vec3 p = positions[v];
        if (std::abs(p.x - at.x) > 1.6f * face.eye_half_width || std::abs(p.y - at.y) > 1.6f * face.eye_half_width) continue;
        found.push_back({p, v});
        front = (std::max)(front, p.z);
    }
    // The socket's own back edge can be in the list: only the front of it is lid margin.
    std::erase_if(found, [&](const Rim& r) { return r.p.z < front - 0.65f * face.eye_half_width; });
    std::vector<Vec3> rim;
    for (const Rim& r : found) rim.push_back(r.p);
    if (rim.size() < 8) return make_error(ErrorCode::NotFound, "Too few eyelid margin vertices.");
    EyeOpening e;
    f32 x0 = 1e9f, x1 = -1e9f, y = 0.0f;
    for (const Vec3& p : rim) {
        x0 = (std::min)(x0, p.x);
        x1 = (std::max)(x1, p.x);
        y += p.y / static_cast<f32>(rim.size());
    }
    e.half_width = 0.5f * (x1 - x0);
    e.centre = {0.5f * (x0 + x1), y, front};
    // Upper and lower margin: split at the line through the two corners.
    const auto corner = [&](f32 x) { return *std::ranges::min_element(rim, {}, [&](const Vec3& p) { return std::abs(p.x - x); }); };
    const Vec3 a = corner(x0), b = corner(x1);
    std::vector<Vec3> up{a, b}, low{a, b};
    for (const Vec3& p : rim) {
        const f32 line = a.y + (b.y - a.y) * (p.x - x0) / (std::max)(x1 - x0, 1e-6f);
        (p.y >= line ? up : low).push_back(p);
    }
    // The same split as vertex chains; of vertices at one place along the lid the front one.
    std::ranges::sort(found, {}, [](const Rim& r) { return r.p.x; });
    std::vector<Vec3> up_at, low_at;
    for (const Rim& r : found) {
        const bool end = r.p == a || r.p == b;
        const bool above = r.p.y >= a.y + (b.y - a.y) * (r.p.x - x0) / (std::max)(x1 - x0, 1e-6f);
        const auto put = [&](std::vector<u32>& ids, std::vector<Vec3>& at) {
            if (!at.empty() && r.p.x - at.back().x < 0.04f * e.half_width) {
                if (r.p.z <= at.back().z) return;
                ids.back() = r.v;
                at.back() = r.p;
                return;
            }
            ids.push_back(r.v);
            at.push_back(r.p);
        };
        if (above || end) put(e.upper_rim, up_at);
        if (!above || end) put(e.lower_rim, low_at);
    }
    if (!fit_margin(up, e.centre.x, e.upper) || !fit_margin(low, e.centre.x, e.lower)) {
        return make_error(ErrorCode::NotFound, "The eyelid margins cannot be fitted.");
    }
    e.centre.y = 0.5f * (e.upper[0] + e.lower[0]);
    // Sphere through the margins: |p|^2 = 2 c.p + (r^2 - |c|^2), in millimetres around the opening.
    std::array<std::array<f64, 5>, 4> m{};
    for (const Vec3& p : rim) {
        const Vec3 q = (p - e.centre) * 1000.0f;
        add_row<4>(m, {2.0 * static_cast<f64>(q.x), 2.0 * static_cast<f64>(q.y), 2.0 * static_cast<f64>(q.z), 1.0},
                   static_cast<f64>(glm::dot(q, q)));
    }
    std::array<f64, 4> s{};
    const f32 wanted = 1.25f * e.half_width; // when the margins are too flat or too few to tell
    Vec3 ball(0.0f, 0.0f, -wanted);
    if (solve<4>(m, s)) {
        const Vec3 c = Vec3(static_cast<f32>(s[0]), static_cast<f32>(s[1]), static_cast<f32>(s[2])) * 0.001f;
        const f32 r = static_cast<f32>(std::sqrt((std::max)(s[3] + s[0] * s[0] + s[1] * s[1] + s[2] * s[2], 0.0))) * 0.001f;
        if (r > 0.8f * e.half_width && r < 2.0f * e.half_width && glm::length(Vec2(c.x, c.y)) < 0.6f * e.half_width) ball = c;
    }
    e.ball = e.centre + ball;
    f32 r = 1e9f;
    for (const Vec3& p : rim) r = (std::min)(r, glm::length(p - e.ball));
    e.radius = r - 0.0001f; // just behind the nearest margin vertex
    return e;
}

EyeMesh make_eye_mesh(std::span<const EyeOpening> eyes, f32 tuck) {
    constexpr u32 kRings = 20, kSides = 48;
    constexpr f32 kCap = 80.0f * std::numbers::pi_v<f32> / 180.0f;
    EyeMesh m;
    for (const EyeOpening& e : eyes) {
        const u32 base = static_cast<u32>(m.positions.size());
        for (u32 r = 0; r <= kRings; ++r) {
            const f32 t = kCap * static_cast<f32>(r) / static_cast<f32>(kRings);
            for (u32 s = 0; s < kSides; ++s) {
                const f32 a = 2.0f * std::numbers::pi_v<f32> * static_cast<f32>(s) / static_cast<f32>(kSides);
                const Vec3 n(std::sin(t) * std::cos(a), std::sin(t) * std::sin(a), std::cos(t));
                Vec3 p = e.ball + n * e.radius;
                if (tuck > 0.0f) {
                    const f32 dx = std::clamp(p.x - e.centre.x, -e.half_width, e.half_width), y2 = dx * dx;
                    const f32 past = (std::max)({std::abs(p.x - e.centre.x) - e.half_width, p.y - (e.upper[0] + e.upper[1] * dx + e.upper[2] * y2),
                                                 e.lower[0] + e.lower[1] * dx + e.lower[2] * y2 - p.y, 0.0f});
                    const f32 k = std::clamp((past / e.half_width - 0.07f) / 0.2f, 0.0f, 1.0f);
                    p = e.ball + n * (e.radius * (1.0f - tuck * k * k * (3.0f - 2.0f * k)));
                }
                m.positions.push_back(p);
                m.normals.push_back(n);
            }
        }
        for (u32 r = 0; r < kRings; ++r) {
            for (u32 s = 0; s < kSides; ++s) {
                const u32 i = base + r * kSides + s, j = base + r * kSides + (s + 1u) % kSides;
                for (const u32 v : {i, i + kSides, j, j, i + kSides, j + kSides}) m.indices.push_back(v);
            }
        }
    }
    return m;
}

std::vector<f32> skin_thickness(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices, f32 max_m) {
    std::vector<f32> out(positions.size(), max_m);
    if (normals.size() != positions.size() || !(max_m > 0.0f)) return out;
    const auto key = [&](const glm::ivec3& c) {
        return (static_cast<u64>(static_cast<u32>(c.x + 0x80000)) << 40u) ^ (static_cast<u64>(static_cast<u32>(c.y + 0x80000)) << 20u) ^
               static_cast<u64>(static_cast<u32>(c.z + 0x80000));
    };
    const auto cell = [&](const Vec3& p) { return glm::ivec3(glm::floor(p / max_m)); };
    std::unordered_map<u64, std::vector<u32>> grid;
    for (u32 i = 0; i < positions.size(); ++i) grid[key(cell(positions[i]))].push_back(i);
    for (u32 i = 0; i < positions.size(); ++i) {
        const glm::ivec3 c = cell(positions[i]);
        for (i32 k = 0; k < 27; ++k) {
            const auto it = grid.find(key(c + glm::ivec3(k % 3 - 1, (k / 3) % 3 - 1, k / 9 - 1)));
            if (it == grid.end()) continue;
            for (const u32 j : it->second) {
                const Vec3 d = positions[j] - positions[i];
                const f32 depth = -glm::dot(d, normals[i]);
                if (depth <= 1e-4f || depth >= out[i]) continue;
                // Opposite skin: straight behind (within 27 degrees) and facing away.
                if (depth * depth > 0.8f * glm::dot(d, d) && glm::dot(normals[i], normals[j]) < -0.3f) out[i] = depth;
            }
        }
    }
    // Neighbours agree: the search jumps between vertices of the far side.
    for (u32 pass = 0; pass < 2u; ++pass) {
        std::vector<f32> sum(out), count(out.size(), 1.0f);
        for (usize t = 0; t + 2 < indices.size(); t += 3) {
            for (u32 e = 0; e < 3u; ++e) {
                const u32 a = indices[t + e], b = indices[t + (e + 1u) % 3u];
                sum[a] += out[b];
                sum[b] += out[a];
                count[a] += 1.0f;
                count[b] += 1.0f;
            }
        }
        for (usize i = 0; i < out.size(); ++i) out[i] = sum[i] / count[i];
    }
    return out;
}

} // namespace yr::animation
