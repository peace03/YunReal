// ECR-G02 SVT acceptance tests: the terrain macro albedo is sampled through the indirection texture
// from the right physical page slice, missing pages fall back to their nearest resident ancestor
// (never black), and the 1/8-resolution depth feedback reports exactly the page ids in view.
#include "terrain_test_helpers.hpp"

#include <glm/gtc/type_ptr.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

using namespace yr;
using namespace yr::pbr_test;
using namespace yr::terrain_test;
namespace tvt = yr::render::terrain_vt;

namespace {

using Rgba = std::array<u8, 4>;
constexpr u32 kSamples = 256; // 255 m flat terrain at 1 m spacing
constexpr f32 kExtent = 255.0f;

/// Indirection + page cache built by hand: pages are uploaded into chosen slices and the table
/// points every absent page at its nearest resident ancestor (top-down, like the runtime).
struct VtRig {
    rhi::IRhiDevice* device = nullptr;
    rhi::TextureHandle indirection{};
    rhi::TextureHandle physical{};
    u32 pages = 0;
    u32 mips = 0;
    std::map<std::tuple<u32, u32, u32>, u32> resident; // (mip, x, y) -> slice

    void init(rhi::IRhiDevice& dev, u32 pages0, u32 slices) {
        device = &dev;
        pages = pages0;
        mips = static_cast<u32>(std::countr_zero(pages0)) + 1u;
        auto ind = dev.create_texture({.width = pages, .height = pages, .mip_levels = mips,
                                       .format = rhi::Format::RGBA8_UNORM, .debug_name = "test_vt_indirection"});
        REQUIRE(ind.has_value());
        indirection = *ind;
        auto phys = dev.create_texture({.width = tvt::kPagePayload, .height = tvt::kPagePayload,
                                        .format = rhi::Format::RGBA8_UNORM, .debug_name = "test_vt_physical",
                                        .array_size = slices});
        REQUIRE(phys.has_value());
        physical = *phys;
    }

    /// Page payload texel (i, j) in [0, 128); border texels repeat the clamped edge.
    void upload_page(u32 slice, const std::function<Rgba(u32, u32)>& fn) {
        std::vector<u8> bytes(static_cast<usize>(tvt::kPagePayload) * tvt::kPagePayload * 4u);
        for (u32 j = 0; j < tvt::kPagePayload; ++j) {
            for (u32 i = 0; i < tvt::kPagePayload; ++i) {
                const auto clamp_t = [](u32 t) { return std::min(t < tvt::kPageBorder ? 0u : t - tvt::kPageBorder, 127u); };
                const Rgba c = fn(clamp_t(i), clamp_t(j));
                std::copy(c.begin(), c.end(), bytes.begin() + (static_cast<usize>(j) * tvt::kPagePayload + i) * 4u);
            }
        }
        REQUIRE(device->upload_texture_slice(physical, bytes, 0, slice).has_value());
    }

    void commit() {
        std::vector<std::vector<Rgba>> table(mips);
        for (u32 m = mips; m-- > 0u;) {
            const u32 pm = pages >> m;
            table[m].resize(static_cast<usize>(pm) * pm);
            for (u32 y = 0; y < pm; ++y) {
                for (u32 x = 0; x < pm; ++x) {
                    const auto it = resident.find({m, x, y});
                    REQUIRE((it != resident.end() || m + 1u < mips)); // root must be resident
                    table[m][static_cast<usize>(y) * pm + x] =
                        it != resident.end() ? tvt::indirection_texel(it->second, m)
                                             : table[m + 1u][static_cast<usize>(y / 2u) * (pm / 2u) + x / 2u];
                }
            }
            REQUIRE(device->upload_texture(indirection, std::span<const u8>(table[m].data()->data(), table[m].size() * 4u), m)
                        .has_value());
        }
    }

    void apply(render::PbrTerrainData& t) const {
        t.vt_indirection = indirection;
        t.vt_physical = physical;
        t.vt_pages = pages;
        t.vt_mip_count = mips;
    }

    ~VtRig() {
        if (!device) return;
        device->wait_idle();
        device->destroy_texture(indirection);
        device->destroy_texture(physical);
    }
};

/// World XZ where pixel (px, py) of a reversed-Z camera hits the y = 0 plane.
Vec2 ground_hit(const render::PbrCameraData& cam, f32 px, f32 py) {
    const Mat4 inv = glm::make_mat4(cam.inv_view_proj.data());
    const Vec2 ndc((px / static_cast<f32>(cam.width)) * 2.0f - 1.0f, 1.0f - (py / static_cast<f32>(cam.height)) * 2.0f);
    const glm::vec4 a = inv * glm::vec4(ndc, 1.0f, 1.0f);
    const glm::vec4 b = inv * glm::vec4(ndc, 0.01f, 1.0f);
    const Vec3 pa = Vec3(a) / a.w;
    const Vec3 pb = Vec3(b) / b.w;
    const f32 t = pa.y / (pa.y - pb.y);
    return Vec2(pa.x + (pb.x - pa.x) * t, pa.z + (pb.z - pa.z) * t);
}

constexpr Rgba page_color(u32 m, u32 x, u32 y) {
    return {static_cast<u8>(40u + 50u * x), static_cast<u8>(40u + 50u * y), static_cast<u8>(60u + 60u * m), 255u};
}

bool is_black(const u8* px) { return std::max({px[0], px[1], px[2]}) < 16u; }

render::PbrTerrainData vt_terrain(TerrainRig& rig, const VtRig& vt) {
    auto d = terrain_data(rig.heights, kSamples, kSamples, 1.0f, Vec3(0.0f));
    vt.apply(d);
    return d;
}

std::vector<u8> render_albedo(TerrainRig& rig, const render::PbrCameraData& cam) {
    rig.gbuffer(cam);
    auto albedo = rig.device->readback_texture(rig.bundle.targets.albedo);
    REQUIRE(albedo.has_value());
    return std::move(*albedo);
}

} // namespace

TEST_CASE("Terrain SVT samples the physical page the indirection texture points at", "[pbr][terrain][vt][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, kSamples, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    VtRig vt;
    vt.init(*rig.device, 4, 21); // 512 px virtual: 4x4 + 2x2 + 1 pages, all resident
    u32 slice = 0;
    for (u32 m = 0; m < vt.mips; ++m) {
        for (u32 y = 0; y < (4u >> m); ++y) {
            for (u32 x = 0; x < (4u >> m); ++x) {
                vt.upload_page(slice, [&](u32, u32) { return page_color(m, x, y); });
                vt.resident[{m, x, y}] = slice++;
            }
        }
    }
    vt.commit();
    rig.pbr.set_terrain(vt_terrain(rig, vt));

    // Close view (magnified: mip 0) across the page (0,2) / (1,2) boundary at x = 63.75 m.
    const auto near_cam = camera_at(Vec3(76.5f, 40.0f, 153.0f), Vec3(76.5f, 0.0f, 153.0f), rig.width, rig.height);
    const auto px = render_albedo(rig, near_cam);
    usize checked = 0, wrong = 0, uncovered = 0;
    std::set<std::pair<u32, u32>> seen;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            const u8* c = &px[(static_cast<usize>(y) * rig.width + x) * 4u];
            if (c[3] == 0u) { ++uncovered; continue; }
            const Vec2 w = ground_hit(near_cam, static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f);
            const Vec2 page_f = w / kExtent * 4.0f;
            const Vec2 frac = (page_f - glm::floor(page_f)) * (kExtent / 4.0f);
            if (std::min({frac.x, frac.y, kExtent / 4.0f - frac.x, kExtent / 4.0f - frac.y}) < 0.75f) continue;
            const Rgba e = page_color(0, static_cast<u32>(page_f.x), static_cast<u32>(page_f.y));
            ++checked;
            seen.insert({static_cast<u32>(page_f.x), static_cast<u32>(page_f.y)});
            wrong += (std::abs(c[0] - e[0]) > 1 || std::abs(c[1] - e[1]) > 1 || std::abs(c[2] - e[2]) > 1) ? 1u : 0u;
        }
    }
    INFO("checked " << checked << " wrong " << wrong << " uncovered " << uncovered);
    CHECK(uncovered == 0u);
    CHECK(checked > static_cast<usize>(rig.width) * rig.height * 8u / 10u);
    CHECK(wrong == 0u);
    CHECK(seen.size() == 2u); // both pages of the boundary are in view

    // Far view (minified 5 texels/pixel): every covered pixel uses the mip-2 root page.
    const auto far_cam = camera_at(Vec3(127.5f, 400.0f, 127.5f), Vec3(127.5f, 0.0f, 127.5f), rig.width, rig.height);
    const auto far_px = render_albedo(rig, far_cam);
    usize covered = 0, not_root = 0;
    for (usize i = 0; i < far_px.size(); i += 4u) {
        if (far_px[i + 3] == 0u) continue;
        ++covered;
        not_root += std::abs(far_px[i + 2] - page_color(2, 0, 0)[2]) > 1 ? 1u : 0u;
    }
    INFO("far covered " << covered << " not root " << not_root);
    CHECK(covered > 1000u);
    CHECK(not_root == 0u);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain SVT falls back to the nearest resident ancestor page, never black",
          "[pbr][terrain][vt][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, kSamples, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    VtRig vt;
    vt.init(*rig.device, 4, 4);
    // Root (mip 2) holds a gradient over the whole terrain.
    vt.upload_page(0, [](u32 i, u32 j) { return Rgba{static_cast<u8>(60u + i), static_cast<u8>(60u + j), 200u, 255u}; });
    vt.resident[{2, 0, 0}] = 0;
    vt.commit();
    rig.pbr.set_terrain(vt_terrain(rig, vt));
    const auto cam = camera_at(Vec3(76.5f, 40.0f, 153.0f), Vec3(76.5f, 0.0f, 153.0f), rig.width, rig.height);

    const auto count_black = [&](const std::vector<u8>& px) {
        usize black = 0;
        for (usize i = 0; i < px.size(); i += 4u) black += (px[i + 3] == 0u || is_black(&px[i])) ? 1u : 0u;
        return black;
    };
    const auto root_only = render_albedo(rig, cam);
    CHECK(count_black(root_only) == 0u);
    // Center pixel: uv (0.3, 0.6) of the root gradient (bilinear, texel centers at +0.5).
    const usize center = (static_cast<usize>(rig.height / 2u) * rig.width + rig.width / 2u) * 4u;
    CHECK(std::abs(static_cast<f32>(root_only[center]) - (60.0f + 0.3f * 128.0f - 0.5f)) < 2.5f);
    CHECK(std::abs(static_cast<f32>(root_only[center + 1]) - (60.0f + 0.6f * 128.0f - 0.5f)) < 2.5f);

    // Mip-0 page (1,2) red and mip-1 page (0,1) green: mip-0 page (0,2) now samples its green parent.
    vt.upload_page(1, [](u32, u32) { return Rgba{250, 30, 30, 255}; });
    vt.upload_page(2, [](u32, u32) { return Rgba{30, 250, 30, 255}; });
    vt.resident[{0, 1, 2}] = 1;
    vt.resident[{1, 0, 1}] = 2;
    vt.commit();
    const auto streamed = render_albedo(rig, cam);
    CHECK(count_black(streamed) == 0u);
    usize red = 0, green = 0, wrong = 0;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            const u8* c = &streamed[(static_cast<usize>(y) * rig.width + x) * 4u];
            const f32 wx = ground_hit(cam, static_cast<f32>(x) + 0.5f, static_cast<f32>(y) + 0.5f).x;
            if (std::abs(wx - kExtent / 4.0f) < 0.75f) continue; // page boundary
            const bool want_red = wx > kExtent / 4.0f;
            const bool is_red = c[0] > 200u && c[1] < 60u;
            const bool is_green = c[1] > 200u && c[0] < 60u;
            red += is_red ? 1u : 0u;
            green += is_green ? 1u : 0u;
            wrong += (want_red ? !is_red : !is_green) ? 1u : 0u;
        }
    }
    INFO("red " << red << " green " << green << " wrong " << wrong);
    CHECK(red > 1000u);
    CHECK(green > 1000u);
    CHECK(wrong == 0u);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain SVT depth feedback reports the page ids in view", "[pbr][terrain][vt][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, kSamples, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    VtRig vt;
    vt.init(*rig.device, 32, 2); // 4096 px virtual, 6 mips; only the root is resident
    vt.upload_page(0, [](u32, u32) { return Rgba{128, 128, 128, 255}; });
    vt.resident[{5, 0, 0}] = 0;
    vt.commit();
    rig.pbr.set_terrain(vt_terrain(rig, vt));
    CHECK(rig.pbr.take_terrain_vt_feedback(*rig.device).empty()); // nothing rendered yet

    // Top-down at 60 m: 16 texels/m over 2.6 px/m = 6.2 texels per pixel -> mip 2 (8 x 8 pages).
    const auto cam = camera_at(Vec3(100.0f, 60.0f, 140.0f), Vec3(100.0f, 0.0f, 140.0f), rig.width, rig.height);
    rig.gbuffer(cam);
    const auto ids = rig.pbr.take_terrain_vt_feedback(*rig.device);
    REQUIRE_FALSE(ids.empty());
    CHECK(rig.pbr.take_terrain_vt_feedback(*rig.device).empty()); // each readback is reported once

    const Vec2 lo = ground_hit(cam, 0.0f, 0.0f);
    const Vec2 hi = ground_hit(cam, static_cast<f32>(rig.width), static_cast<f32>(rig.height));
    const Vec2 mn = glm::min(lo, hi), mx = glm::max(lo, hi);
    constexpr f32 kPage = kExtent / 8.0f;
    const auto page_range = [&](f32 a, f32 b) {
        return std::pair<u32, u32>(static_cast<u32>(std::floor(a / kPage)), static_cast<u32>(std::floor(b / kPage)));
    };
    const auto [x0, x1] = page_range(mn.x, mx.x);
    const auto [y0, y1] = page_range(mn.y, mx.y);
    std::set<u32> reported(ids.begin(), ids.end());
    for (const u32 id : ids) {
        INFO("id mip " << tvt::page_mip(id) << " x " << tvt::page_x(id) << " y " << tvt::page_y(id));
        CHECK(tvt::page_mip(id) == 2u);
        CHECK((tvt::page_x(id) >= x0 && tvt::page_x(id) <= x1));
        CHECK((tvt::page_y(id) >= y0 && tvt::page_y(id) <= y1));
    }
    // Pages well inside the view (5 m margin, > 8 px) are all reported.
    const auto [cx0, cx1] = page_range(mn.x + 5.0f, mx.x - 5.0f);
    const auto [cy0, cy1] = page_range(mn.y + 5.0f, mx.y - 5.0f);
    usize core = 0;
    for (u32 y = cy0; y <= cy1; ++y) {
        for (u32 x = cx0; x <= cx1; ++x) {
            ++core;
            INFO("core page " << x << "," << y);
            CHECK(reported.contains(tvt::pack_page_id(2, x, y)));
        }
    }
    CHECK(core >= 6u);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain SVT feedback ring survives slots whose command list is never submitted",
          "[pbr][terrain][vt][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, kSamples, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    VtRig vt;
    vt.init(*rig.device, 32, 2);
    vt.upload_page(0, [](u32, u32) { return Rgba{128, 128, 128, 255}; });
    vt.resident[{5, 0, 0}] = 0;
    vt.commit();
    rig.pbr.set_terrain(vt_terrain(rig, vt));
    const auto cam = camera_at(Vec3(100.0f, 60.0f, 140.0f), Vec3(100.0f, 0.0f, 140.0f), rig.width, rig.height);
    const auto record_and_drop = [&] {
        auto cmd = rig.device->create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        REQUIRE(rig.pbr.render_gbuffer(*rig.device, **cmd, cam, {}, rig.bundle.targets).has_value());
        (*cmd)->end(); // discarded: never submitted
    };

    rig.gbuffer(cam);
    REQUIRE_FALSE(rig.pbr.take_terrain_vt_feedback(*rig.device).empty());
    // The freed slot still holds that completed copy; a new unsubmitted copy must not report it.
    record_and_drop();
    CHECK(rig.pbr.take_terrain_vt_feedback(*rig.device).empty());

    // Fill the whole ring with dropped copies, then render normally: feedback resumes.
    record_and_drop();
    record_and_drop();
    bool resumed = false;
    for (int frame = 0; frame < 40 && !resumed; ++frame) {
        rig.gbuffer(cam);
        resumed = !rig.pbr.take_terrain_vt_feedback(*rig.device).empty();
    }
    CHECK(resumed);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain SVT feedback requests no pages inside terrain holes", "[pbr][terrain][vt][holes][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, kSamples, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    VtRig vt;
    vt.init(*rig.device, 32, 2);
    vt.upload_page(0, [](u32, u32) { return Rgba{128, 128, 128, 255}; });
    vt.resident[{5, 0, 0}] = 0;
    vt.commit();
    auto d = vt_terrain(rig, vt);
    // Mip 2 pages are 31.9 m wide: pages x 0-2 lie inside the hole, page 3 straddles its edge.
    d.holes[0] = {0.0f, 0.0f, 96.0f, kExtent};
    d.hole_count = 1;
    rig.pbr.set_terrain(d);
    const auto cam = camera_at(Vec3(100.0f, 60.0f, 140.0f), Vec3(100.0f, 0.0f, 140.0f), rig.width, rig.height);
    rig.gbuffer(cam);
    const auto ids = rig.pbr.take_terrain_vt_feedback(*rig.device);
    REQUIRE_FALSE(ids.empty());
    for (const u32 id : ids) {
        INFO("id mip " << tvt::page_mip(id) << " x " << tvt::page_x(id) << " y " << tvt::page_y(id));
        CHECK(tvt::page_x(id) >= 3u);
    }
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Terrain macro tint reads the SVT macro albedo", "[pbr][terrain][vt][tint][vulkan]") {
    TerrainRig rig;
    if (!rig.init(false, kSamples, 1.0f, Vec3(0.0f), [](f32, f32) { return 0.0f; })) return;
    VtRig vt;
    vt.init(*rig.device, 32, 2);
    vt.upload_page(0, [](u32, u32) { return Rgba{60, 180, 90, 255}; });
    vt.resident[{5, 0, 0}] = 0;
    vt.commit();
    std::vector<rhi::TextureHandle> layers;
    const auto solid_array = [&](Rgba c) {
        auto tex = rig.device->create_texture({.width = 4, .height = 4, .format = rhi::Format::RGBA8_UNORM,
                                               .debug_name = "test_tint_layers", .array_size = 2});
        REQUIRE(tex.has_value());
        std::vector<u8> texels(4u * 4u * 4u);
        for (usize i = 0; i < texels.size(); ++i) texels[i] = c[i % 4u];
        for (u32 s = 0; s < 2u; ++s) REQUIRE(rig.device->upload_texture_slice(*tex, texels, 0, s).has_value());
        layers.push_back(*tex);
        return *tex;
    };
    auto d = vt_terrain(rig, vt);
    d.layer_count = 1;
    d.cliff_layer = 7;
    d.layer_albedo_height = solid_array({200, 100, 50, 128});
    d.layer_normal = solid_array({128, 128, 255, 255});
    d.layer_orm = solid_array({255, 230, 0, 255});
    const auto cam = camera_at(Vec3(128.0f, 6.0f, 128.0f), Vec3(128.0f, 0.0f, 98.0f), rig.width, rig.height);
    const auto near_px = [&](f32 strength, f32 blur) {
        d.macro_tint_strength = strength;
        d.macro_tint_blur_m = blur;
        rig.pbr.set_terrain(d);
        const auto albedo = render_albedo(rig, cam);
        const u8* p = albedo.data() + (static_cast<usize>(rig.height - 2u) * rig.width + rig.width / 2u) * 4u;
        return Rgba{p[0], p[1], p[2], p[3]};
    };
    const auto near = [](Rgba a, Rgba b) {
        INFO(int(a[0]) << "," << int(a[1]) << "," << int(a[2]) << " vs " << int(b[0]) << "," << int(b[1]) << ","
                       << int(b[2]));
        return std::abs(a[0] - b[0]) <= 3 && std::abs(a[1] - b[1]) <= 3 && std::abs(a[2] - b[2]) <= 3;
    };
    CHECK(near(near_px(0.0f, 0.0f), {200, 100, 50, 255}));  // off: the layer color
    CHECK(near(near_px(1.0f, 0.0f), {60, 180, 90, 255}));   // full: the layer averages to the macro
    CHECK(near(near_px(1.0f, 16.0f), {60, 180, 90, 255}));  // coarser macro mip, same solid color
    CHECK(near(near_px(0.5f, 0.0f), {130, 140, 70, 255}));  // layer * lerp(1, macro / layer, 0.5)
    CHECK(rig.device->validation_error_count() == 0u);
    rig.device->wait_idle();
    for (const auto t : layers) rig.device->destroy_texture(t);
}
