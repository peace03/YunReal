// Item 196 (Phase C3): AI hearing bridge over the acoustic BVH - walls and closed doors cut the
// heard level, an open doorway lets it around the edge; the distance-only comparison hears
// through walls (false positives).
#include "yunreal/audio/hearing.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdio>
#include <vector>

using namespace yr;
using namespace yr::audio;

namespace {

AcousticGeometry rooms(bool door_closed) {
    // Wall at z = 5 (3 m high, closed ceiling at 3 m) with a doorway |x| < 0.7, y < 2.
    std::vector<AcousticBox> b{
        {.center = {0.0f, -0.1f, 5.0f}, .half_extents = {5.0f, 0.1f, 10.0f}},
        {.center = {0.0f, 3.1f, 5.0f}, .half_extents = {5.0f, 0.1f, 10.0f}},
        {.center = {-2.85f, 1.5f, 5.0f}, .half_extents = {2.15f, 1.5f, 0.15f}},
        {.center = {2.85f, 1.5f, 5.0f}, .half_extents = {2.15f, 1.5f, 0.15f}},
        {.center = {0.0f, 2.5f, 5.0f}, .half_extents = {0.7f, 0.5f, 0.15f}},
    };
    if (door_closed) b.push_back({.center = {0.0f, 1.0f, 5.0f}, .half_extents = {0.72f, 1.0f, 0.05f}, .transmission_db = -35.0f});
    AcousticGeometry g;
    g.build(b);
    return g;
}

} // namespace

TEST_CASE("query_sound_attenuation: free field, wall, closed door, open doorway", "[ai_nav][c3][hearing]") {
    const AcousticGeometry empty;
    const auto free = query_sound_attenuation(empty, Vec3(0.0f, 0.1f, 0.0f), Vec3(0.0f, 1.7f, 8.0f), 60.0f);
    CHECK_FALSE(free.occluded);
    CHECK(free.level_db < 60.0f - 17.0f);
    CHECK(free.level_db > 60.0f - 19.0f);

    const AcousticGeometry closed = rooms(true);
    const AcousticGeometry open = rooms(false);
    const Vec3 listener(0.0f, 1.7f, 9.0f);
    const Vec3 behind_door(0.0f, 0.1f, 2.0f);
    const auto c = query_sound_attenuation(closed, behind_door, listener, 60.0f);
    const auto o = query_sound_attenuation(open, behind_door, listener, 60.0f);
    CHECK(c.occluded);
    CHECK(c.obstruction_db > 20.0f);
    CHECK_FALSE(o.occluded); // straight through the doorway
    CHECK(o.level_db > c.level_db + 20.0f);

    // Off to the side of an open doorway: diffracted around the jamb, apparent source at the opening.
    const Vec3 side(-3.5f, 0.1f, 2.0f);
    const auto d = query_sound_attenuation(open, side, listener, 60.0f);
    CHECK(d.occluded);
    CHECK(d.diffracted);
    CHECK(d.level_db > query_sound_attenuation(closed, side, listener, 60.0f).level_db);
    std::printf("C3METRIC hearing free=%.1f closed=%.1f(obs %.1f) open=%.1f side_open=%.1f(diff=%d) side_closed=%.1f\n",
                free.level_db, c.level_db, c.obstruction_db, o.level_db, d.level_db, d.diffracted ? 1 : 0,
                query_sound_attenuation(closed, side, listener, 60.0f).level_db);
}

TEST_CASE("Hearing: BVH vs distance-only false positives behind a closed door", "[ai_nav][c3][hearing]") {
    const AcousticGeometry closed = rooms(true);
    const Vec3 listener(0.0f, 1.7f, 9.0f);
    const f32 threshold = 20.0f;
    const f32 footstep = 52.0f; // walk
    u32 n = 0, heard_bvh = 0, heard_direct = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (int ix = -4; ix <= 4; ++ix) {
        for (int iz = -4; iz <= 4; ++iz) {
            const Vec3 src(static_cast<f32>(ix), 0.1f, static_cast<f32>(iz) * 0.5f + 2.5f);
            const auto q = query_sound_attenuation(closed, src, listener, footstep);
            const auto r = query_sound_attenuation(closed, src, listener, footstep, true);
            ++n;
            heard_bvh += q.level_db >= threshold ? 1u : 0u;
            heard_direct += r.level_db >= threshold ? 1u : 0u;
        }
    }
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("C3METRIC hearing_false_positive sources=%u heard_bvh=%u heard_direct=%u query_us=%.2f\n", n, heard_bvh,
                heard_direct, ms * 1000.0 / (2.0 * n));
    // Walking footsteps 3-7 m away behind a closed pressure door must not be heard through it.
    CHECK(heard_direct == n);
    CHECK(heard_bvh == 0);
}
