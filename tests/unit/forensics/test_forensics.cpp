// Item 205 (Phase D1-c): forensics CPU parts — keyframe pose cache (scrub determinism, ring buffer,
// late tracks), Voronoi pre-fracture (volume conservation, determinism, impact bias) and the
// overlay quad builder (near-plane clipping, labels behind the camera).
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "forensic_internal.hpp"
#include "yunreal/forensics/fracture.hpp"
#include "yunreal/forensics/pose_cache.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

using namespace yr;
using Catch::Approx;

namespace {

Mat4 pose_at(f32 t, u32 j) {
    const Quat q = glm::angleAxis(0.7f * t + 0.1f * static_cast<f32>(j), glm::normalize(Vec3(0.2f, 1.0f, 0.1f * j)));
    return glm::translate(Mat4(1.0f), Vec3(std::sin(t) + j, 0.1f * t, std::cos(t))) * glm::mat4_cast(q);
}

/// Records `seconds` of a 60 Hz render loop into `cache` (one rigid track, one 40-joint palette).
void record(forensics::PoseCache& cache, f32 seconds) {
    std::vector<Mat4> palette(40);
    for (u32 f = 0; f <= static_cast<u32>(seconds * 60.0f); ++f) {
        const f32 t = static_cast<f32>(f) / 60.0f;
        if (!cache.begin_key(t)) continue;
        cache.record(cache.track(7u, 0u), pose_at(t, 0u));
        for (u32 j = 0; j < palette.size(); ++j) palette[j] = pose_at(t, j + 1u);
        cache.record(cache.track(9u, 40u), pose_at(t, 99u), palette);
    }
}

bool mat_near(const Mat4& a, const Mat4& b, f32 eps) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (std::abs(a[c][r] - b[c][r]) > eps) return false;
    return true;
}

} // namespace

TEST_CASE("Pose cache: keys at record_hz, exact at keyframes, back-and-forth scrub is bit-identical",
          "[forensics][205]") {
    forensics::PoseCache cache;
    cache.reset({.record_hz = 30.0f, .duration_s = 20.0f});
    record(cache, 4.0f);
    const auto st = cache.stats();
    CHECK(st.keyframes == 121u); // 0 .. 4 s at 30 Hz
    CHECK(st.tracks == 2u);
    CHECK(st.joints == 40u);
    CHECK(st.first_time == 0.0f);

    Mat4 root(1.0f);
    std::vector<Mat4> pal(40);
    REQUIRE(cache.sample(static_cast<u32>(cache.find_track(9u)), 1.0f, root, pal));
    CHECK(mat_near(root, pose_at(1.0f, 99u), 1e-4f));
    CHECK(mat_near(pal[5], pose_at(1.0f, 6u), 1e-4f));

    // Scrub 0 -> 3.9 -> 0.4 -> 2.2 -> 0.4: the pose at 0.4 s hashes the same every time.
    const u64 h = cache.state_hash(0.4f);
    for (const f32 t : {3.9f, 0.4f, 2.2f, 0.0f, 0.4f}) {
        const u64 ht = cache.state_hash(t);
        if (t == 0.4f) CHECK(ht == h);
    }
    CHECK(cache.state_hash(0.4f) != cache.state_hash(0.41f));

    // Between keys: blend of the neighbours (close to the analytic pose at 30 Hz).
    REQUIRE(cache.sample(static_cast<u32>(cache.find_track(7u)), 1.0f + 1.0f / 60.0f, root, {}));
    CHECK(mat_near(root, pose_at(1.0f + 1.0f / 60.0f, 0u), 2e-2f));
}

TEST_CASE("Pose cache: ring buffer keeps the last duration_s, late tracks hold their first key",
          "[forensics][205]") {
    forensics::PoseCache cache;
    cache.reset({.record_hz = 10.0f, .duration_s = 2.0f});
    for (u32 f = 0; f <= 50; ++f) { // 5 s at 10 Hz
        const f32 t = 0.1f * static_cast<f32>(f);
        REQUIRE(cache.begin_key(t));
        cache.record(cache.track(1u, 0u), pose_at(t, 0u));
        if (t >= 4.0f) cache.record(cache.track(2u, 0u), pose_at(t, 3u)); // appears at 4 s
    }
    const auto st = cache.stats();
    CHECK(st.keyframes == st.capacity);
    CHECK(st.last_time == Approx(5.0f));
    CHECK(st.first_time == Approx(5.0f - 0.1f * static_cast<f32>(st.capacity - 1u)));
    Mat4 m(1.0f);
    REQUIRE(cache.sample(static_cast<u32>(cache.find_track(2u)), st.first_time, m, {}));
    CHECK(mat_near(m, pose_at(4.0f, 3u), 1e-4f)); // held backwards
    // Time going backwards (scene reload) restarts the cache.
    REQUIRE(cache.begin_key(0.0f));
    CHECK(cache.stats().keyframes == 1u);
}

TEST_CASE("Pose cache: scrub sampling cost and memory vs all-VAT", "[forensics][205][perf]") {
    forensics::PoseCache cache;
    cache.reset({.record_hz = 30.0f, .duration_s = 20.0f});
    record(cache, 20.0f);
    std::vector<Mat4> pal(40);
    Mat4 root(1.0f);
    const auto t0 = std::chrono::steady_clock::now();
    constexpr int kIters = 2000;
    for (int i = 0; i < kIters; ++i) {
        const f32 t = 0.01f * static_cast<f32>(i % 1900);
        (void)cache.sample(0u, t, root, {});
        (void)cache.sample(1u, t, root, pal);
    }
    const f64 us = std::chrono::duration<f64, std::micro>(std::chrono::steady_clock::now() - t0).count() / kIters;
    INFO("sample us per frame (1 rigid + 1x40 joints): " << us);
    CHECK(us < 100.0); // 0.1 ms budget (debug builds included)
    const auto st = cache.stats();
    CHECK(st.bytes < forensics::vat_bytes(8000u, st.keyframes)); // an 8k-vertex character as VAT
}

TEST_CASE("Fracture: Voronoi pieces conserve the volume and are deterministic", "[forensics][205]") {
    const auto src = forensics::make_box_source(Vec3(0.6f, 0.9f, 0.006f));
    auto a = forensics::fracture_voronoi(src, {.pieces = 64, .seed = 3, .impact_point = Vec3(0.1f, 0.2f, 0.0f),
                                               .impact_bias = 0.6f});
    REQUIRE(a.has_value());
    CHECK(a->pieces.size() == 64u);
    CHECK(a->source_volume == Approx(1.2f * 1.8f * 0.012f).epsilon(1e-4));
    CHECK(a->pieces_volume == Approx(a->source_volume).epsilon(1e-3));
    for (const auto& p : a->pieces) {
        CHECK(p.volume > 0.0f);
        CHECK(p.index_count % 3u == 0u);
        CHECK(p.hull.size() >= 4u);
        CHECK(std::abs(p.center.x) <= 0.6f + 1e-4f);
        CHECK(std::abs(p.center.z) <= 0.006f + 1e-4f);
    }
    auto b = forensics::fracture_voronoi(src, {.pieces = 64, .seed = 3, .impact_point = Vec3(0.1f, 0.2f, 0.0f),
                                               .impact_bias = 0.6f});
    REQUIRE(b.has_value());
    REQUIRE(a->vertices.size() == b->vertices.size());
    CHECK(std::equal(a->indices.begin(), a->indices.end(), b->indices.begin()));
    bool same = true;
    for (usize i = 0; i < a->vertices.size(); ++i) same = same && a->vertices[i].position == b->vertices[i].position;
    CHECK(same);

    // Impact bias: pieces near the impact are smaller than far ones (radial glass pattern).
    f32 near_v = 0.0f, far_v = 0.0f;
    u32 near_n = 0, far_n = 0;
    for (const auto& p : a->pieces) {
        const f32 d = glm::length(Vec2(p.center.x - 0.1f, p.center.y - 0.2f));
        if (d < 0.3f) {
            near_v += p.volume;
            ++near_n;
        } else if (d > 0.7f) {
            far_v += p.volume;
            ++far_n;
        }
    }
    REQUIRE(near_n > 0u);
    REQUIRE(far_n > 0u);
    CHECK(near_v / static_cast<f32>(near_n) < far_v / static_cast<f32>(far_n));
}

TEST_CASE("Fracture: a non-box mesh source is intersected (octahedron)", "[forensics][205]") {
    forensics::FractureSource src;
    src.positions = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    src.indices = {0, 2, 4, 2, 1, 4, 1, 3, 4, 3, 0, 4, 2, 0, 5, 1, 2, 5, 3, 1, 5, 0, 3, 5};
    auto r = forensics::fracture_voronoi(src, {.pieces = 12, .seed = 5});
    REQUIRE(r.has_value());
    CHECK(r->source_volume == Approx(4.0f / 3.0f).epsilon(1e-3));
    CHECK(r->pieces_volume == Approx(r->source_volume).epsilon(1e-3));
    CHECK_FALSE(forensics::fracture_voronoi(src, {.pieces = 0}).has_value());
}

TEST_CASE("Overlay builder: segments clip at the near plane, labels behind the camera are skipped",
          "[forensics][205]") {
    forensics::ForensicFrame frame;
    frame.lines.push_back({.points = {{0.0f, 0.0f, -5.0f}, {0.0f, 0.0f, 5.0f}, {1.0f, 0.0f, -6.0f}}});
    frame.labels.push_back({.anchor = {0.0f, 0.5f, -4.0f}, .text = "AB", .detail = "C"});
    frame.labels.push_back({.anchor = {0.0f, 0.5f, 4.0f}, .text = "BEHIND"});
    const Mat4 view = glm::lookAt(Vec3(0.0f), Vec3(0.0f, 0.0f, -1.0f), Vec3(0.0f, 1.0f, 0.0f));
    const Mat4 proj = glm::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f);
    asset::MsdfAtlas atlas; // no font: glyphs are skipped, panels still drawn
    forensics::detail::OverlayBuildStats st;
    const auto quads = forensics::detail::build_overlay_quads(frame, atlas, proj * view, view, 1280, 720, st);
    CHECK(st.segments == 2u); // the second segment is clipped, not dropped
    CHECK_FALSE(quads.empty());
    u32 panels = 0;
    for (const auto& q : quads) {
        if (q.meta[0] == forensics::detail::kQuadPanel) ++panels;
        for (const f32 v : q.a) CHECK(std::isfinite(v));
    }
    CHECK(panels >= 1u);
    CHECK(panels <= 2u); // anchor dot + panel of the visible label only
}
