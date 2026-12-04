#pragma once
// SVT test rig shared by the terrain SVT tests: a hand-built indirection + page cache over a flat
// 255 m terrain, and pixel -> ground helpers.
#include "terrain_test_helpers.hpp"

#include <glm/gtc/type_ptr.hpp>

#include <array>
#include <bit>
#include <map>
#include <tuple>

namespace yr::terrain_vt_test {

using namespace yr::pbr_test;
using namespace yr::terrain_test;
namespace tvt = yr::render::terrain_vt;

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
inline Vec2 ground_hit(const render::PbrCameraData& cam, f32 px, f32 py) {
    const Mat4 inv = glm::make_mat4(cam.inv_view_proj.data());
    const Vec2 ndc((px / static_cast<f32>(cam.width)) * 2.0f - 1.0f, 1.0f - (py / static_cast<f32>(cam.height)) * 2.0f);
    const glm::vec4 a = inv * glm::vec4(ndc, 1.0f, 1.0f);
    const glm::vec4 b = inv * glm::vec4(ndc, 0.01f, 1.0f);
    const Vec3 pa = Vec3(a) / a.w;
    const Vec3 pb = Vec3(b) / b.w;
    const f32 t = pa.y / (pa.y - pb.y);
    return Vec2(pa.x + (pb.x - pa.x) * t, pa.z + (pb.z - pa.z) * t);
}

inline constexpr Rgba page_color(u32 m, u32 x, u32 y) {
    return {static_cast<u8>(40u + 50u * x), static_cast<u8>(40u + 50u * y), static_cast<u8>(60u + 60u * m), 255u};
}

inline bool is_black(const u8* px) { return std::max({px[0], px[1], px[2]}) < 16u; }

inline render::PbrTerrainData vt_terrain(TerrainRig& rig, const VtRig& vt) {
    auto d = terrain_data(rig.heights, kSamples, kSamples, 1.0f, Vec3(0.0f));
    vt.apply(d);
    return d;
}

inline std::vector<u8> render_albedo(TerrainRig& rig, const render::PbrCameraData& cam) {
    rig.gbuffer(cam);
    auto albedo = rig.device->readback_texture(rig.bundle.targets.albedo);
    REQUIRE(albedo.has_value());
    return std::move(*albedo);
}


} // namespace yr::terrain_vt_test
