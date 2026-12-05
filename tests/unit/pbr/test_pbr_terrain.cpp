// ECR-G01 geometry clipmap acceptance tests: tiling, crack-free level seams, culling, GPU coverage
// under sub-cell camera motion, no popping across snap boundaries and terrain-only CSM shadows.
#include "terrain_test_helpers.hpp"

#include "yunreal/render/clip_cull.hpp"

#include <catch2/catch_approx.hpp>

#include <cmath>

using namespace yr;
using namespace yr::pbr_test;
using namespace yr::terrain_test;
namespace tc = yr::render::terrain;

namespace {

const std::vector<Vec2> kCameras = {{0.0f, 0.0f},       {123.37f, -45.9f}, {7.999f, 8.001f},
                                    {1000.25f, 2047.75f}, {-63.5f, 64.0f},  {511.99f, 512.01f}};

bool on_grid(f32 v, f32 step) {
    return std::abs(v / step - std::round(v / step)) < 1e-6f;
}

f32 rolling_hills(f32 x, f32 z) {
    return 20.0f * std::sin(x * 0.02f) * std::cos(z * 0.017f) + 5.0f * std::sin(x * 0.11f + z * 0.07f);
}

} // namespace

TEST_CASE("Clipmap levels tile their rings exactly once on a fixed grid", "[pbr][terrain][clipmap]") {
    constexpr u32 kLevels = 6;
    for (const Vec2 cam : kCameras) {
        INFO("camera " << cam.x << ", " << cam.y);
        const auto patches = tc::build_clipmap_patches(cam, 0.5f, kLevels);
        REQUIRE(patches.size() == 16u + 12u * (kLevels - 1u));
        f32 cell = 0.5f;
        Vec2 finer{};
        for (u32 level = 0; level < kLevels; ++level, cell *= 2.0f) {
            const Vec2 o(tc::level_origin(cam.x, cell), tc::level_origin(cam.y, cell));
            CHECK(on_grid(o.x, 2.0f * cell));
            CHECK(on_grid(o.y, 2.0f * cell));
            // The camera stays near the center: the outer edge is always > 62 cells away.
            CHECK(cam.x - o.x >= 64.0f * cell);
            CHECK(o.x + 128.0f * cell - cam.x > 62.0f * cell);
            std::vector<int> cover(tc::kLevelCells * tc::kLevelCells, 0);
            for (const auto& p : patches) {
                if (p.level != level) continue;
                REQUIRE(p.cell == cell);
                REQUIRE(p.quads_x <= tc::kPatchMaxQuads);
                REQUIRE(p.quads_z <= tc::kPatchMaxQuads);
                REQUIRE(on_grid(p.origin_x, cell));
                const int ix = static_cast<int>(std::lround((p.origin_x - o.x) / cell));
                const int iz = static_cast<int>(std::lround((p.origin_z - o.y) / cell));
                for (u32 z = 0; z < p.quads_z; ++z) {
                    for (u32 x = 0; x < p.quads_x; ++x) {
                        REQUIRE(ix + static_cast<int>(x) < static_cast<int>(tc::kLevelCells));
                        REQUIRE(iz + static_cast<int>(z) < static_cast<int>(tc::kLevelCells));
                        ++cover[static_cast<usize>(iz + static_cast<int>(z)) * tc::kLevelCells +
                                static_cast<usize>(ix + static_cast<int>(x))];
                    }
                }
            }
            const int hx = level == 0 ? -1 : static_cast<int>(std::lround((finer.x - o.x) / cell));
            const int hz = level == 0 ? -1 : static_cast<int>(std::lround((finer.y - o.y) / cell));
            if (level > 0) {
                CHECK((hx == 32 || hx == 33));
                CHECK((hz == 32 || hz == 33));
            }
            int bad = 0;
            for (int z = 0; z < static_cast<int>(tc::kLevelCells); ++z) {
                for (int x = 0; x < static_cast<int>(tc::kLevelCells); ++x) {
                    const bool in_hole = level > 0 && x >= hx && x < hx + 64 && z >= hz && z < hz + 64;
                    bad += cover[static_cast<usize>(z) * tc::kLevelCells + static_cast<usize>(x)] != (in_hole ? 0 : 1);
                }
            }
            CHECK(bad == 0);
            finer = o;
        }
    }
}

TEST_CASE("Clipmap level seams have no T-junction cracks after geomorphing", "[pbr][terrain][clipmap]") {
    constexpr u32 kLevels = 6;
    constexpr u32 kSamples = 1025;
    std::vector<f32> heights(static_cast<usize>(kSamples) * kSamples);
    for (u32 z = 0; z < kSamples; ++z) {
        for (u32 x = 0; x < kSamples; ++x) {
            heights[static_cast<usize>(z) * kSamples + x] = rolling_hills(static_cast<f32>(x), static_cast<f32>(z));
        }
    }
    const auto world = [&](Vec2 p) {
        return Vec3(p.x, tc::sample_heightfield(heights, kSamples, kSamples, 1.0f, p.x, p.y), p.y);
    };
    // Non power-of-two cells (0.3, 0.7) used to misjudge float vertex parity and crack the seams.
    for (const f32 base_cell : {0.5f, 0.3f, 0.7f}) {
        for (Vec2 cam : kCameras) {
            cam += Vec2(512.0f); // keep the inner levels over the heightfield
            INFO("base cell " << base_cell << " camera " << cam.x << ", " << cam.y);
            const auto patches = tc::build_clipmap_patches(cam, base_cell, kLevels);
            f32 max_err = 0.0f;
            u32 seam_vertices = 0;
            f32 cell = base_cell;
            for (u32 level = 0; level + 1 < kLevels; ++level, cell *= 2.0f) {
                // Outer edge test on integer grid indices (float positions are not exact for 0.3).
                const auto ox = std::lround(tc::level_origin(cam.x, cell) / cell);
                const auto oz = std::lround(tc::level_origin(cam.y, cell) / cell);
                for (const auto& p : patches) {
                    if (p.level != level) continue;
                    const auto px = std::lround(p.origin_x / cell);
                    const auto pz = std::lround(p.origin_z / cell);
                    for (u32 j = 0; j <= p.quads_z; ++j) {
                        for (u32 i = 0; i <= p.quads_x; ++i) {
                            const long gx = px + static_cast<long>(i) - ox;
                            const long gz = pz + static_cast<long>(j) - oz;
                            const bool outer = gx == 0 || gx == 128 || gz == 0 || gz == 128;
                            if (!outer) continue;
                            ++seam_vertices;
                            // Fully morphed: lands exactly on a vertex of the coarser grid...
                            const Vec2 m = tc::morph_vertex(p, i, j, cam);
                            const Vec2 coarse = glm::round(m / (2.0f * cell)) * (2.0f * cell);
                            // ...which the coarser level leaves unmorphed at its inner edge.
                            const tc::ClipmapPatch coarse_patch{coarse.x, coarse.y, 2.0f * cell, level + 1, 1, 1};
                            const Vec2 coarse_pos = tc::morph_vertex(coarse_patch, 0, 0, cam);
                            max_err = std::max(max_err, glm::length(world(m) - world(coarse_pos)));
                            max_err = std::max(max_err, glm::length(m - coarse_pos));
                        }
                    }
                }
            }
            CHECK(seam_vertices > 0u);
            CHECK(max_err == 0.0f); // bitwise identical seam vertices
        }
    }
}

TEST_CASE("Clipmap level count is clamped", "[pbr][terrain][clipmap]") {
    CHECK(tc::build_clipmap_patches(Vec2(0.0f), 0.5f, 40).size() == 16u + 12u * (tc::kMaxLevels - 1u));
    CHECK(tc::build_clipmap_patches(Vec2(0.0f), 0.5f, 0).empty());
}

TEST_CASE("aabb_outside_clip rejects only boxes wholly outside one clip plane", "[pbr][terrain][clipmap]") {
    const auto out = [](const Mat4& vp, Vec3 lo, Vec3 hi) {
        // The PBR draws' margin; the terrain passes 0 (checked below where it matters).
        return render::aabb_outside_clip(vp, lo, hi, render::kDrawCullMargin);
    };
    // Eye at the origin looking down -Z, 90 deg vertical FOV, square: the side planes are |x| = -z.
    const Mat4 persp = glm::perspectiveRH_ZO(glm::radians(90.0f), 1.0f, 0.1f, 100.0f);
    CHECK_FALSE(out(persp, Vec3(-1, -1, -11), Vec3(1, 1, -9)));      // ahead
    CHECK(out(persp, Vec3(11.5f, -1, -11), Vec3(13, 1, -9)));        // right of x = -z
    CHECK(out(persp, Vec3(-13, -1, -11), Vec3(-11.5f, 1, -9)));      // left
    CHECK(out(persp, Vec3(-1, 11.5f, -11), Vec3(1, 13, -9)));        // above
    CHECK_FALSE(out(persp, Vec3(9, -1, -11), Vec3(13, 1, -9)));      // straddles x = -z
    CHECK(out(persp, Vec3(-1, -1, 5), Vec3(1, 1, 9)));               // behind the eye
    CHECK_FALSE(out(persp, Vec3(-1, -1, -1), Vec3(1, 1, 1)));        // around the eye
    CHECK_FALSE(out(persp, Vec3(-1, -1, -500), Vec3(1, 1, -400)));   // past far: depth is never tested
    // Boundary at z = -10 (plane x = 10): touching is kept; a box beyond the plane by less than the
    // margin (0.05 % of w) is kept, only the zero-margin test drops it; 0.2 % beyond is dropped.
    CHECK_FALSE(out(persp, Vec3(10.0f, -1, -10), Vec3(13, 1, -10)));
    CHECK_FALSE(render::aabb_outside_clip(persp, Vec3(10.0f, -1, -10), Vec3(13, 1, -10), 0.0f));
    CHECK_FALSE(out(persp, Vec3(10.005f, -1, -10), Vec3(13, 1, -10)));
    CHECK(render::aabb_outside_clip(persp, Vec3(10.005f, -1, -10), Vec3(13, 1, -10), 0.0f));
    CHECK(out(persp, Vec3(10.02f, -1, -10), Vec3(13, 1, -10)));
    CHECK_FALSE(out(persp, Vec3(-13, -1, -10), Vec3(-10.005f, 1, -10)));
    CHECK_FALSE(out(persp, Vec3(-1, 10.005f, -10), Vec3(1, 13, -10)));
    // Orthographic (CSM): only X/Y reject; a box beyond the light's depth range still casts.
    const Mat4 ortho = glm::orthoRH_ZO(-10.0f, 10.0f, -10.0f, 10.0f, 0.0f, 50.0f);
    CHECK_FALSE(out(ortho, Vec3(-1, -1, -900), Vec3(1, 1, -800)));
    CHECK_FALSE(out(ortho, Vec3(-1, -1, 10), Vec3(1, 1, 20)));
    CHECK(out(ortho, Vec3(10.5f, -1, -5), Vec3(12, 1, -1)));
    CHECK(out(ortho, Vec3(-1, -12, -5), Vec3(1, -10.5f, -1)));
    CHECK_FALSE(out(ortho, Vec3(9.5f, -1, -5), Vec3(12, 1, -1)));
    CHECK_FALSE(out(ortho, Vec3(10.005f, -1, -5), Vec3(12, 1, -1))); // within the margin
    CHECK(render::aabb_outside_clip(ortho, Vec3(10.005f, -1, -5), Vec3(12, 1, -1), 0.0f));
}

TEST_CASE("Clipmap patches are frustum culled and sorted front to back", "[pbr][terrain][clipmap]") {
    const Vec3 origin(-100.0f, 0.0f, -100.0f);
    const Vec2 cam_local(100.0f, 100.0f);
    const Vec3 eye = origin + Vec3(cam_local.x, 30.0f, cam_local.y);
    const auto camera = camera_at(eye, eye + Vec3(1.0f, -0.3f, 0.0f), 320, 180);
    const tc::ClipmapBounds bounds{.origin = origin, .extent = Vec2(400.0f, 400.0f), .min_height = -10.0f,
                                   .max_height = 10.0f};
    const auto all = tc::build_clipmap_patches(cam_local, 0.5f, 7);
    Mat4 vp;
    std::memcpy(&vp, camera.view_proj.data(), sizeof(vp));
    const auto kept = tc::cull_and_sort_patches(all, vp, bounds, cam_local);
    REQUIRE(!kept.empty());
    CHECK(kept.size() < all.size() / 2u);
    f32 prev = -1.0f;
    for (const auto& p : kept) {
        // Nothing entirely behind the camera (looking +x) or off the terrain (local < 0).
        CHECK(p.origin_x + static_cast<f32>(p.quads_x) * p.cell > cam_local.x - 2.0f * p.cell);
        CHECK(p.origin_x + static_cast<f32>(p.quads_x) * p.cell >= 0.0f);
        CHECK(p.origin_x <= bounds.extent.x);
        // Front to back: distance of the (terrain-clamped) patch center never decreases.
        const f32 cx = 0.5f * (std::max(p.origin_x - p.cell, 0.0f) +
                               std::min(p.origin_x + static_cast<f32>(p.quads_x) * p.cell, 400.0f));
        const f32 cz = 0.5f * (std::max(p.origin_z - p.cell, 0.0f) +
                               std::min(p.origin_z + static_cast<f32>(p.quads_z) * p.cell, 400.0f));
        const f32 d = glm::length(Vec2(cx, cz) - cam_local);
        CHECK(d >= prev - 1e-3f);
        prev = d;
    }
    CHECK(kept.front().level == 0u);

    CHECK(tc::detail_texels_per_meter(2048, 2.0f) == 1024.0f);
    const std::vector<f32> quad = {0.0f, 1.0f, 2.0f, 4.0f}; // 2x2 samples
    CHECK(tc::sample_heightfield(quad, 2, 2, 1.0f, 0.25f, 0.75f) == Catch::Approx(0.0f + 0.75f * 2.0f + 0.25f * 2.0f));
    CHECK(tc::sample_heightfield(quad, 2, 2, 1.0f, 0.75f, 0.25f) == Catch::Approx(0.75f * 1.0f + 0.25f * 3.0f));
    CHECK(tc::sample_heightfield(quad, 2, 2, 1.0f, 5.0f, 5.0f) == 4.0f); // clamped to the border
}

namespace {

/// Linear view distance of a reversed-Z depth sample.
f32 view_distance(const render::PbrCameraData& cam, u32 x, u32 y, f32 depth) {
    Mat4 inv_proj;
    std::memcpy(&inv_proj, cam.proj.data(), sizeof(inv_proj));
    inv_proj = glm::inverse(inv_proj);
    const Vec4 ndc((static_cast<f32>(x) + 0.5f) / static_cast<f32>(cam.width) * 2.0f - 1.0f,
                   1.0f - (static_cast<f32>(y) + 0.5f) / static_cast<f32>(cam.height) * 2.0f, depth, 1.0f);
    const Vec4 v = inv_proj * ndc;
    return glm::length(Vec3(v) / v.w);
}

} // namespace

TEST_CASE("Terrain-only G-Buffer stays crack-free under sub-cell camera motion", "[pbr][terrain][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, 1025, 1.0f, Vec3(-512.0f, -20.0f, -512.0f), rolling_hills)) return;
    const std::vector<std::pair<Vec3, Vec3>> views = {
        {Vec3(0.0f, 180.0f, 0.0f), Vec3(0.0f, 0.0f, 0.0f)},     // top-down across levels 0-3
        // Oblique toward the far levels; steep enough that the top rows still hit the terrain.
        {Vec3(0.0f, 60.0f, 0.0f), Vec3(100.0f, -80.0f, 40.0f)},
    };
    for (const auto& [eye0, target0] : views) {
        for (int k = 0; k < 6; ++k) {
            const Vec3 step(0.37f * static_cast<f32>(k), 0.0f, 0.23f * static_cast<f32>(k));
            const auto cam = camera_at(eye0 + step, target0 + step, rig.width, rig.height);
            rig.gbuffer(cam);
            const auto albedo = rig.device->readback_texture(rig.bundle.targets.albedo);
            REQUIRE(albedo.has_value());
            u32 holes = 0;
            for (usize p = 3; p < albedo->size(); p += 4) {
                holes += (*albedo)[p] == 0u ? 1u : 0u; // cleared alpha 0: no terrain covered the pixel
            }
            INFO("view eye " << eye0.x << "," << eye0.y << " step " << k);
            CHECK(holes == 0u);
            CHECK(rig.pbr.last_terrain_patch_count() > 0u);
            CHECK(rig.pbr.last_terrain_patch_count() < 16u + 12u * 6u);
        }
    }
    bool timed = false;
    for (const auto& t : rig.device->last_pass_timings()) {
        timed = timed || t.pass_name == "terrain_gbuffer";
    }
    CHECK(timed);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain G-Buffer stays crack-free with non power-of-two clipmap cells", "[pbr][terrain][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, 1025, 1.0f, Vec3(-512.0f, -20.0f, -512.0f), rolling_hills)) return;
    for (const f32 cell : {0.3f, 0.7f}) {
        auto t = terrain_data(rig.heights, 1025, 1025, 1.0f, Vec3(-512.0f, -20.0f, -512.0f));
        t.clipmap_cell_m = cell;
        rig.pbr.set_terrain(t);
        for (int k = 0; k < 4; ++k) {
            const Vec3 step(0.37f * static_cast<f32>(k), 0.0f, 0.23f * static_cast<f32>(k));
            const auto cam = camera_at(Vec3(0.0f, 60.0f, 0.0f) + step, Vec3(100.0f, -80.0f, 40.0f) + step, rig.width,
                                       rig.height);
            rig.gbuffer(cam);
            const auto albedo = rig.device->readback_texture(rig.bundle.targets.albedo);
            REQUIRE(albedo.has_value());
            u32 holes = 0;
            for (usize p = 3; p < albedo->size(); p += 4) {
                holes += (*albedo)[p] == 0u ? 1u : 0u;
            }
            INFO("cell " << cell << " step " << k);
            CHECK(holes == 0u);
        }
    }
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Crossing clipmap snap boundaries does not pop the terrain", "[pbr][terrain][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, 1025, 1.0f, Vec3(-512.0f, -20.0f, -512.0f), rolling_hills)) return;
    DepthReader reader;
    reader.init(*rig.device);
    // Local x = 64 m is a snap boundary of every level (snaps every 2 cells = 1..64 m).
    const Vec3 dir(120.0f, -150.0f, 50.0f);
    const auto frame = [&](f32 x) {
        const Vec3 eye(-448.0f + x, 50.0f, 3.0f);
        const auto cam = camera_at(eye, eye + dir, rig.width, rig.height);
        rig.gbuffer(cam, &reader);
        auto depth = reader.read(*rig.device);
        std::vector<f32> dist(depth.size());
        for (u32 y = 0; y < rig.height; ++y) {
            for (u32 px = 0; px < rig.width; ++px) {
                const usize i = static_cast<usize>(y) * rig.width + px;
                dist[i] = depth[i] > 0.0f ? view_distance(cam, px, y, depth[i]) : -1.0f;
            }
        }
        return dist;
    };
    const auto before = frame(64.0f - 0.005f);
    const auto after = frame(64.0f + 0.005f); // 1 cm move across the snap
    u32 popped = 0;
    f32 worst = 0.0f;
    for (usize i = 0; i < before.size(); ++i) {
        REQUIRE(before[i] > 0.0f);
        REQUIRE(after[i] > 0.0f);
        const f32 rel = std::abs(before[i] - after[i]) / before[i];
        worst = std::max(worst, rel);
        popped += rel > 0.005f ? 1u : 0u;
    }
    INFO("worst relative depth change " << worst << ", pixels over 0.5%: " << popped);
    CHECK(popped <= static_cast<u32>(before.size() / 500u)); // silhouettes only (< 0.2 %)
    reader.destroy(*rig.device);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain-only scenes cast CSM shadows from ridges without acne", "[pbr][terrain][vulkan][csm]") {
    TerrainRig rig;
    // Flat ground with a 25 m ridge at world x in [0, 6].
    const auto ridge = [](f32 x, f32) { return (x >= 256.0f && x <= 262.0f) ? 25.0f : 0.0f; };
    if (!rig.init(true, 513, 1.0f, Vec3(-256.0f, 0.0f, -256.0f), ridge)) return;
    const Vec3 eye(-10.0f, 120.0f, 0.0f);
    const auto cam = camera_at(eye, Vec3(-10.0f, 0.0f, 0.0f), rig.width, rig.height);
    render::PbrLightData lights{};
    lights.sun.color = {1.0f, 1.0f, 1.0f};
    lights.sun.intensity_lux = 100000.0f;
    lights.sun.cast_shadows = true;
    lights.sun_direction = {-0.82f, -0.57f, 0.0f}; // from +x, ~35 degrees up: shadow toward -x

    auto cmd = rig.device->create_command_list();
    REQUIRE(cmd.has_value());
    render::CsmCascadeData csm{};
    (*cmd)->begin();
    REQUIRE(rig.pbr.render_shadow_cascades(*rig.device, **cmd, cam, lights, {}, csm).has_value());
    REQUIRE(rig.pbr.render_gbuffer(*rig.device, **cmd, cam, {}, rig.bundle.targets).has_value());
    REQUIRE(rig.pbr.render_deferred_lighting(*rig.device, **cmd, cam, lights, rig.bundle.targets, {}, csm,
                                             rig.bundle.hdr_lit)
                .has_value());
    (*cmd)->end();
    REQUIRE(rig.device->submit(**cmd).has_value());
    const auto hdr = rig.device->readback_texture(rig.bundle.hdr_lit);
    REQUIRE(hdr.has_value());

    // Top-down view, screen right = +x: column of world x at the center row.
    const f32 half_w = 120.0f * std::tan(glm::radians(30.0f)) * static_cast<f32>(rig.width) / static_cast<f32>(rig.height);
    const auto lum_at = [&](f32 world_x, u32 row) {
        const auto px = static_cast<u32>((world_x - eye.x + half_w) / (2.0f * half_w) * static_cast<f32>(rig.width));
        return luminance(read_rgba16f(*hdr, rig.width, px, row));
    };
    const u32 mid = rig.height / 2u;
    const f32 shadowed = lum_at(-15.0f, mid);
    const f32 lit_west = lum_at(-80.0f, mid);
    const f32 lit_east = lum_at(40.0f, mid);
    INFO("shadowed " << shadowed << " lit west " << lit_west << " lit east " << lit_east);
    CHECK(lit_west > 0.0f);
    CHECK(shadowed < 0.3f * lit_west);
    CHECK(lit_east > 0.7f * lit_west);
    // Acne: the sunlit flat ground is uniformly lit.
    f32 lo = 1e30f;
    f32 hi = 0.0f;
    for (u32 row = mid - 20u; row <= mid + 20u; row += 4u) {
        for (f32 x = -110.0f; x <= -55.0f; x += 3.0f) {
            const f32 l = lum_at(x, row);
            lo = std::min(lo, l);
            hi = std::max(hi, l);
        }
    }
    INFO("lit ground min " << lo << " max " << hi);
    CHECK(lo > 0.85f * hi);
    bool shadow_timed = false;
    for (const auto& t : rig.device->last_pass_timings()) {
        shadow_timed = shadow_timed || t.pass_name.starts_with("terrain_shadow_");
    }
    CHECK(shadow_timed);
    CHECK(rig.device->validation_error_count() == 0u);
}
