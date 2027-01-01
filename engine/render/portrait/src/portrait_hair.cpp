// Strand tables and per-frame constants of the "Nobody" hair renderer (EddizEge/nobody, MIT; src/kil).
#include "portrait_hair.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace yr::render::portrait {
namespace {

constexpr std::array<std::string_view, kStrandWords> kColumns{"triangle", "barycentric", "direction", "angle", "extent", "curve",
                                                              "pigment",  "kind",        "form",      "area",  "rank",   "tuft"};
constexpr u32 kTriangle = 0, kDirection = 2, kKind = 7, kForm = 8, kRank = 10;
constexpr u32 kUpperLash = 3, kLowerLash = 4;
constexpr u32 kPointBits = 21; ///< word 8: number of the first point, close-up form above it

std::unexpected<Error> bad(std::string detail) {
    return make_error(ErrorCode::ParseError, "Invalid portrait hair package", std::move(detail));
}

/// Irradiance factor of a rectangle a x b (half sizes) seen from its axis at distance d.
f32 rectangle_factor(f32 a, f32 b, f32 d) {
    const f32 x = a / d, y = b / d;
    const f32 p = std::sqrt(1.0f + x * x), q = std::sqrt(1.0f + y * y);
    return 2.0f * ((x / p) * std::atan(y / p) + (y / q) * std::atan(x / q));
}

} // namespace

Result<HairData> load_hair(const PortraitPackage& package, u32 skin_triangles) {
    HairData out;
    std::vector<u32> rows;
    for (u32 c = 0; c < kStrandWords; ++c) {
        const auto column = package.read("strand_" + std::string(kColumns[c]));
        if (!column) return std::unexpected(column.error());
        const auto words = column->as<u32>();
        if (c == 0) rows.resize(words.size() * kStrandWords);
        if (words.empty() || words.size() * kStrandWords != rows.size()) return bad("strand columns differ in length");
        for (usize i = 0; i < words.size(); ++i) rows[i * kStrandWords + c] = words[i];
    }
    const auto close_up = package.read("close_up_strands");
    if (!close_up) return std::unexpected(close_up.error());
    const auto near_rows = close_up->as<u32>();
    const usize near_count = near_rows.size() / kStrandWords;
    if (near_rows.empty() || near_rows.size() % kStrandWords != 0) return bad("close-up rows");
    for (usize i = 1; i < near_count; ++i) { // row 0 holds the age weights
        if (near_rows[i * kStrandWords + kTriangle] >= skin_triangles) return bad("close-up strand outside the head");
    }

    out.strand_count = static_cast<u32>(rows.size() / kStrandWords);
    if (out.strand_count >= 1u << 20) return bad("too many strands");
    u32 point = 0;
    for (u32 i = 0; i < out.strand_count; ++i) {
        u32* row = &rows[usize{i} * kStrandWords];
        const u32 points = (row[kKind] >> 8) & 255u, kind = row[kKind] & 255u;
        if (row[kTriangle] >= skin_triangles || points < 2 || points > 63) return bad("strand " + std::to_string(i));
        if (row[kForm] >= 1u << (32 - kPointBits)) return bad("strand form");
        if (row[kForm] != 0 && (row[kRank] >> 16) >= near_count) return bad("close-up form missing");
        if (point + points >= 1u << kPointBits) return bad("too many strand points");
        row[kForm] = (row[kForm] << kPointBits) | point;
        for (u32 j = 0; j < points; ++j, ++point) {
            out.point_strand.push_back(i | (j << 20) | (points << 26));
            if (j + 1 < points) out.segments.push_back(point);
        }
        if (kind == kUpperLash || kind == kLowerLash) {
            if (out.lash_count == 0) out.first_lash = i;
            if (out.first_lash + out.lash_count != i) return bad("lashes are not in one run");
            ++out.lash_count;
        }
    }
    out.point_count = point;
    if (package.has("long_hair")) {
        const auto info = package.read("long_hair"), guides = package.read("hair_guides");
        if (!info) return std::unexpected(info.error());
        if (!guides) return std::unexpected(guides.error());
        const auto words = info->as<u32>();
        if (words.size() != out.long_hair.size()) return bad("long_hair size");
        std::ranges::copy(words, out.long_hair.begin());
        out.guides = guides->as<u32>();
        const auto [first, count, guide_points, most] = out.long_hair;
        const usize per_guide = usize{guide_points} * kGuideWords;
        if (guide_points < 2 || out.guides.empty() || out.guides.size() % per_guide != 0) return bad("hair guides");
        if (most > 63 || first > out.strand_count || count != out.strand_count - first) return bad("long strands are not the last rows");
        for (u32 i = first; i < out.strand_count; ++i) {
            if (rows[usize{i} * kStrandWords + kDirection] >= out.guides.size() / per_guide) return bad("strand without a guide");
        }
    }
    out.segment_count = static_cast<u32>(out.segments.size());
    // hair.slang finds close-up form k at strands[n - 1 - k].
    for (usize i = near_count; i-- > 0;) {
        rows.insert(rows.end(), near_rows.begin() + static_cast<std::ptrdiff_t>(i * kStrandWords),
                    near_rows.begin() + static_cast<std::ptrdiff_t>((i + 1) * kStrandWords));
    }
    out.strands = std::move(rows);
    const auto fuzz = package.read("fuzz_table");
    if (!fuzz) return std::unexpected(fuzz.error());
    out.fuzz = fuzz->as<u32>();
    if (out.fuzz.size() != skin_triangles) return bad("fuzz table size");
    return out;
}

HairFrame hair_frame_constants(const SceneConstants& s, const HairData& hair, const Mat4& head_pose) {
    const Mat4& vp = s.view_projection;
    const Vec3 x(vp[0].x, vp[1].x, vp[2].x), y(vp[0].y, vp[1].y, vp[2].y);
    const f32 w = s.screen.x, h = s.screen.y;
    const f32 focal = 0.5f * w * glm::dot(x, s.right); // pixels
    HairFrame k{};
    k[0] = Vec4(s.eye, focal);
    k[1] = Vec4(s.right, w);
    k[2] = Vec4(s.up, h);
    k[3] = Vec4(s.forward, -glm::dot(s.eye, s.forward) - 0.14f);
    k[4] = Vec4(std::bit_cast<f32>(hair.strand_count), std::bit_cast<f32>(hair.segment_count), std::bit_cast<f32>(hair.point_count), std::bit_cast<f32>(u32{3}));
    k[5] = Vec4(0.381f, 0.22f, 0.159f, 1000.0f * glm::length(s.eye) / focal);
    k[6] = Vec4(0.5f * w * (1.0f + glm::dot(x, s.forward)), 0.5f * h * (1.0f - glm::dot(y, s.forward)), 0.0f, 1.25f);
    k[7] = Vec4(3.5449f * s.backdrop * Vec3(0.0235f, 0.02355f, 0.02385f), 0.0f);
    k[9] = Vec4(s.backdrop / 0.488603f * -Vec3(0.0066f, 0.0077f, 0.0098f), 0.0f);
    for (usize i = 0; i < 3; ++i) {
        const auto& l = s.lights[i];
        const f32 r = glm::length(l.centre), u = glm::length(l.half_u), v = glm::length(l.half_v);
        k[16 + 2 * i] = Vec4(l.centre, (u * u + v * v) / (6.0f * r * r));
        k[17 + 2 * i] = Vec4(l.radiance * (0.65f * rectangle_factor(u, v, r) + 0.35f * rectangle_factor(0.55f * u, 0.55f * v, r)), r * r);
    }
    for (int i = 0; i < 9; ++i) k[7 + static_cast<usize>(i)].w = head_pose[i / 3][i % 3];
    k[22] = Vec4(Vec3(head_pose[3]), 0.0f);
    return k;
}

} // namespace yr::render::portrait
