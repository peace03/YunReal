// Item 207 (D1-a review): input limits of SkinnedCharacter / VatCrowd and the O(count) crowd scatter.

#include "yunreal/animation/character_limits.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_map>

namespace yr::animation {

namespace {

[[nodiscard]] bool finite_in(f32 v, f32 lo, f32 hi) { return std::isfinite(v) && v >= lo && v <= hi; }

[[nodiscard]] u64 mix(u64 x) {
    x ^= x >> 33u;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33u;
    return x;
}

} // namespace

Result<void> validate_character_path(std::span<const std::array<f32, 3>> path) {
    if (path.size() > kMaxCharacterPathPoints) {
        return make_error(ErrorCode::InvalidArgument, "Character path has too many waypoints (max 1024).",
                          std::to_string(path.size()));
    }
    for (usize i = 0; i < path.size(); ++i) {
        for (const f32 v : path[i]) {
            if (!finite_in(v, -kMaxCharacterCoordinate, kMaxCharacterCoordinate)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "Character waypoint must be finite and within 1e5 m.", std::to_string(i));
            }
        }
    }
    return {};
}

Result<void> validate_skinned_character(const ecs::SkinnedCharacter& c) {
    if (auto r = validate_character_path(c.path); !r) return r;
    if (!finite_in(c.speed_mps, 0.0f, kMaxCharacterSpeedMps)) {
        return make_error(ErrorCode::InvalidArgument, "SkinnedCharacter.speed_mps must be finite in [0, 50].");
    }
    if (!finite_in(c.turn_rate_deg, 0.0f, 1.0e5f) || !finite_in(c.pause_s, 0.0f, 3600.0f) ||
        !finite_in(c.reach_contact_s, 0.0f, 3600.0f) || !finite_in(c.pose_time_s, -3600.0f, 3600.0f)) {
        return make_error(ErrorCode::InvalidArgument,
                          "SkinnedCharacter turn_rate_deg / pause_s / reach_contact_s / pose_time_s out of range.");
    }
    if (!finite_in(c.pose_correctives, 0.0f, 1.0f)) {
        return make_error(ErrorCode::InvalidArgument, "SkinnedCharacter.pose_correctives must be in [0, 1].");
    }
    return {};
}

Result<void> validate_vat_crowd(const ecs::VatCrowd& c) {
    if (c.count > kMaxVatCrowdCount) {
        return make_error(ErrorCode::InvalidArgument, "VatCrowd.count exceeds 4096.", std::to_string(c.count));
    }
    if (!finite_in(c.extent[0], 0.0f, kMaxVatCrowdExtent) || !finite_in(c.extent[1], 0.0f, kMaxVatCrowdExtent) ||
        !finite_in(c.min_spacing_m, 0.0f, kMaxVatCrowdExtent)) {
        return make_error(ErrorCode::InvalidArgument, "VatCrowd extent / min_spacing_m must be finite in [0, 1e4].");
    }
    if (!finite_in(c.fps, 1.0f, 120.0f) || !finite_in(c.playback, -kMaxVatPlayback, kMaxVatPlayback)) {
        return make_error(ErrorCode::InvalidArgument, "VatCrowd fps must be in [1, 120] and |playback| <= 100.");
    }
    return {};
}

CrowdScatter scatter_crowd(u32 count, std::array<f32, 2> extent, f32 min_spacing, u32 seed) {
    CrowdScatter out;
    if (!std::isfinite(extent[0]) || !std::isfinite(extent[1]) || !std::isfinite(min_spacing)) return out;
    const u32 n = (std::min)(count, kMaxVatCrowdCount);
    u64 rng = mix(seed + 0x9E3779B97F4A7C15ull);
    const auto rnd = [&rng] {
        rng = mix(rng + 0x9E3779B97F4A7C15ull);
        return static_cast<f32>(rng >> 40u) / 16777216.0f;
    };
    // Neighbour grid: cells a bit larger than the spacing, so any point closer than min_spacing is in
    // the 3x3 block around the candidate's cell; the accept test is the same exact distance compare.
    const bool spaced = min_spacing > 0.0f;
    const f32 reach = (std::max)(std::abs(extent[0]), std::abs(extent[1]));
    const f32 cell = (std::max)({min_spacing * 1.001f, reach / 1.0e6f, 1.0e-6f});
    const auto cell_of = [cell](f32 v) {
        return static_cast<i64>(std::clamp(std::floor(v / cell), -1.0e9f, 1.0e9f));
    };
    const auto key = [](i64 x, i64 z) { return (static_cast<u64>(x) << 32u) ^ static_cast<u64>(static_cast<u32>(z)); };
    std::unordered_map<u64, std::vector<u32>> grid;
    out.points.reserve(n);
    const u64 max_tries = static_cast<u64>(n) * 40u;
    for (u64 tries = 0; out.points.size() < n && tries < max_tries; ++tries) {
        const Vec2 q((rnd() * 2.0f - 1.0f) * extent[0], (rnd() * 2.0f - 1.0f) * extent[1]);
        const i64 cx = cell_of(q.x), cz = cell_of(q.y);
        bool blocked = false;
        if (spaced) {
            for (i64 dz = -1; dz <= 1 && !blocked; ++dz) {
                for (i64 dx = -1; dx <= 1 && !blocked; ++dx) {
                    const auto it = grid.find(key(cx + dx, cz + dz));
                    if (it == grid.end()) continue;
                    for (const u32 i : it->second) {
                        const Vec2 o(out.points[i][0], out.points[i][1]);
                        if (glm::length(o - q) < min_spacing) {
                            blocked = true;
                            break;
                        }
                    }
                }
            }
        }
        if (blocked) continue;
        if (spaced) grid[key(cx, cz)].push_back(static_cast<u32>(out.points.size()));
        out.points.push_back({q.x, q.y});
    }
    out.draws.reserve(out.points.size());
    for (usize i = 0; i < out.points.size(); ++i) {
        const f32 yaw = rnd();
        const f32 phase = rnd();
        out.draws.push_back({yaw, phase});
    }
    return out;
}

} // namespace yr::animation
