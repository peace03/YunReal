// Item 207 (D1-a review): input limits of SkinnedCharacter / VatCrowd (scene files and MCP
// character.drive) and the O(count) crowd scatter — malicious input (NaN, count = 1e6, huge paths)
// is rejected or clamped, and the grid scatter equals the former O(count^2) rejection sampling.

#include "yunreal/animation/character_limits.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <limits>
#include <vector>

using namespace yr;
using namespace yr::animation;

namespace {

constexpr f32 kNaN = std::numeric_limits<f32>::quiet_NaN();
constexpr f32 kInf = std::numeric_limits<f32>::infinity();

u64 mix(u64 x) {
    x ^= x >> 33u;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33u;
    return x;
}

/// The item 202 scatter (O(count^2) any_of), kept here as the reference.
CrowdScatter reference_scatter(u32 count, std::array<f32, 2> extent, f32 spacing, u32 seed) {
    u64 rng = mix(seed + 0x9E3779B97F4A7C15ull);
    const auto rnd = [&rng] {
        rng = mix(rng + 0x9E3779B97F4A7C15ull);
        return static_cast<f32>(rng >> 40u) / 16777216.0f;
    };
    CrowdScatter out;
    for (u32 tries = 0; out.points.size() < count && tries < count * 40u; ++tries) {
        const Vec2 q((rnd() * 2.0f - 1.0f) * extent[0], (rnd() * 2.0f - 1.0f) * extent[1]);
        bool blocked = false;
        for (const auto& o : out.points) blocked |= glm::length(Vec2(o[0], o[1]) - q) < spacing;
        if (!blocked) out.points.push_back({q.x, q.y});
    }
    for (usize i = 0; i < out.points.size(); ++i) {
        const f32 yaw = rnd();
        out.draws.push_back({yaw, rnd()});
    }
    return out;
}

} // namespace

TEST_CASE("Character limits: paths with NaN / inf / huge / too many waypoints are rejected", "[character][207]") {
    std::vector<std::array<f32, 3>> path{{0, 0, 0}, {1, 0, 2}};
    CHECK(validate_character_path(path));
    for (const f32 bad : {kNaN, kInf, -kInf, 2.0e5f}) {
        auto p = path;
        p[1][2] = bad;
        CHECK_FALSE(validate_character_path(p));
    }
    std::vector<std::array<f32, 3>> huge(kMaxCharacterPathPoints + 1, {0, 0, 0});
    CHECK_FALSE(validate_character_path(huge));
    huge.pop_back();
    CHECK(validate_character_path(huge));

    ecs::SkinnedCharacter c;
    c.path = path;
    CHECK(validate_skinned_character(c));
    using Field = f32 ecs::SkinnedCharacter::*;
    const std::vector<Field> fields{&ecs::SkinnedCharacter::speed_mps, &ecs::SkinnedCharacter::turn_rate_deg,
                                    &ecs::SkinnedCharacter::pause_s, &ecs::SkinnedCharacter::reach_contact_s,
                                    &ecs::SkinnedCharacter::pose_time_s};
    for (const Field field : fields) {
        for (const f32 bad : {kNaN, kInf, 1.0e30f}) {
            ecs::SkinnedCharacter b = c;
            b.*field = bad;
            CHECK_FALSE(validate_skinned_character(b));
        }
    }
    ecs::SkinnedCharacter neg = c;
    neg.speed_mps = -1.0f;
    CHECK_FALSE(validate_skinned_character(neg));
}

TEST_CASE("Character limits: VatCrowd count = 1e6 and non-finite extents are rejected", "[character][207]") {
    ecs::VatCrowd v;
    CHECK(validate_vat_crowd(v));
    v.count = 1'000'000;
    CHECK_FALSE(validate_vat_crowd(v));
    v.count = kMaxVatCrowdCount;
    CHECK(validate_vat_crowd(v));
    for (const f32 bad : {kNaN, kInf, -1.0f, 1.0e6f}) {
        ecs::VatCrowd b;
        b.extent[1] = bad;
        CHECK_FALSE(validate_vat_crowd(b));
        b = {};
        b.min_spacing_m = bad;
        CHECK_FALSE(validate_vat_crowd(b));
    }
    for (const f32 bad : {kNaN, kInf, 1.0e4f}) {
        ecs::VatCrowd b;
        b.playback = bad;
        CHECK_FALSE(validate_vat_crowd(b));
        b = {};
        b.fps = bad;
        CHECK_FALSE(validate_vat_crowd(b));
    }
}

TEST_CASE("Crowd scatter: grid neighbour test equals the O(n^2) reference", "[character][207]") {
    struct Case {
        u32 count;
        f32 ex, ez, spacing;
        u32 seed;
    };
    const std::vector<Case> cases{{32, 6.0f, 6.0f, 0.9f, 1}, {200, 12.0f, 8.0f, 0.9f, 7}, {600, 10.0f, 10.0f, 0.9f, 3},
                                  {64, 2.0f, 2.0f, 0.0f, 5}, {300, 30.0f, 0.5f, 1.7f, 11},
                                  // samples/skyline42: Residents (d1a scene), Crowd (vat200 bench)
                                  {24, 9.0f, 1.6f, 0.95f, 42}, {200, 12.0f, 8.0f, 0.85f, 7}};
    for (const auto& [count, ex, ez, spacing, seed] : cases) {
        const CrowdScatter a = scatter_crowd(count, {ex, ez}, spacing, seed);
        const CrowdScatter b = reference_scatter(count, {ex, ez}, spacing, seed);
        INFO("count " << count << " seed " << seed);
        REQUIRE(a.points.size() == b.points.size());
        CHECK(a.points == b.points);
        CHECK(a.draws == b.draws);
    }
}

TEST_CASE("Crowd scatter: count = 1e6 is clamped and stays fast", "[character][207]") {
    const auto t0 = std::chrono::steady_clock::now();
    const CrowdScatter s = scatter_crowd(1'000'000, {1.0e4f, 1.0e4f}, 0.9f, 1);
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CHECK(s.points.size() == kMaxVatCrowdCount);
    CHECK(s.draws.size() == s.points.size());
    CHECK(ms < 2000.0);
    // Dense: the attempt budget (40 per instance, u64) ends the loop, no hang and no overflow.
    const CrowdScatter dense = scatter_crowd(1'000'000, {1.0f, 1.0f}, 0.9f, 1);
    CHECK(dense.points.size() < 16u);
    CHECK(scatter_crowd(100, {kNaN, 1.0f}, 0.9f, 1).points.empty());
    CHECK(scatter_crowd(100, {1.0f, 1.0f}, kInf, 1).points.empty());
}
