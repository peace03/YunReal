// Foliage regressions from the game requests ECR-G11/G12/G13: the impostor CSM caster must shadow
// the ground right at the trunk base, a leaf whose winding is untrusted (spherical crown normals)
// must shade the side the camera sees (palm fronds seen from below read as blue glass), and a dense
// leaflet texture must keep its covered share under the TAA alpha test (palm fronds read stippled).
#include "foliage_test_helpers.hpp"

#include "yunreal/asset/image_io.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

using namespace yr;
using namespace yr::pbr_test;
using namespace yr::terrain_test;
using namespace yr::foliage_test;

namespace {

const auto kVoid = [](f32, f32) { return -500.0f; };
const auto kFlat = [](f32, f32) { return 0.0f; };

/// World point on the y = 0 ground seen through the center of pixel (x, y).
Vec3 ground_point(const render::PbrCameraData& cam, u32 x, u32 y) {
    const glm::mat4 inv = glm::make_mat4(cam.inv_view_proj.data());
    const f32 nx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(cam.width) * 2.0f - 1.0f;
    const f32 ny = 1.0f - (static_cast<f32>(y) + 0.5f) / static_cast<f32>(cam.height) * 2.0f;
    glm::vec4 a = inv * glm::vec4(nx, ny, 1.0f, 1.0f);
    glm::vec4 b = inv * glm::vec4(nx, ny, 0.5f, 1.0f);
    const Vec3 p0 = Vec3(a) / a.w;
    const Vec3 p1 = Vec3(b) / b.w;
    const f32 t = p0.y / (p0.y - p1.y);
    return p0 + (p1 - p0) * t;
}

struct ShadowShare {
    u32 ground = 0;   // visible ground pixels of the region
    u32 shadowed = 0; // of which at least 50 % darker with the plant
};

/// Ground pixels of the strip |x| < 0.35 m, z0 < z < z1 (plant at the origin) and how many of
/// them the plant shadows; pixels the plant itself covers (albedo changes) are skipped.
ShadowShare shadow_share(FoliageRig& rig, const render::PbrCameraData& cam, const render::PbrLightData& lights,
                         f32 z0, f32 z1) {
    const auto shot = [&](f32 dz) {
        rig.set_instances({render::FoliageInstance{.position = {0.0f, 0.0f, dz}}});
        rig.frame(cam, &lights);
        auto hdr = rig.device->readback_texture(rig.bundle.hdr_lit);
        auto alb = rig.device->readback_texture(rig.bundle.targets.albedo);
        REQUIRE(hdr.has_value());
        REQUIRE(alb.has_value());
        return std::pair{std::move(*hdr), std::move(*alb)};
    };
    const auto [lit, lit_albedo] = shot(1000.0f); // past the cull distance: no caster
    const auto [shaded, albedo] = shot(0.0f);
    ShadowShare s;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            const Vec3 g = ground_point(cam, x, y);
            if (std::abs(g.x) >= 0.35f || g.z <= z0 || g.z >= z1) continue;
            const usize o = (static_cast<usize>(y) * rig.width + x) * 4u;
            if (std::memcmp(lit_albedo.data() + o, albedo.data() + o, 4u) != 0) continue;
            const f32 a = luminance(read_rgba16f(lit, rig.width, x, y));
            const f32 b = luminance(read_rgba16f(shaded, rig.width, x, y));
            if (a <= 0.0f) continue;
            ++s.ground;
            s.shadowed += b < 0.5f * a ? 1u : 0u;
        }
    }
    return s;
}

} // namespace

TEST_CASE("Foliage impostor shadows reach the trunk base", "[pbr][foliage][impostor][vulkan][csm]") {
    FoliageRig rig;
    rig.width = 480;
    rig.height = 480;
    rig.plant_height = 6.0f;
    if (!rig.init_foliage(true, kFlat)) return;
    auto& sp = rig.data.species[0];
    auto baked = rig.pbr.bake_foliage_impostor(*rig.device, sp.lod0, sp.bounds);
    REQUIRE(baked.has_value());
    sp.impostor = *baked;
    sp.fade_width_m = 0.01f;
    sp.cull_distance_m = 500.0f;
    // A 6 m plant at the origin, low sun (30 deg) from -z: the shadow starts at the base and runs
    // toward +z. Camera straight above the start of the shadow.
    const auto cam = camera_at(Vec3(0.0f, 14.0f, 1.5f), Vec3(0.0f, 0.0f, 1.5f), rig.width, rig.height);
    render::PbrLightData lights{};
    lights.sun.color = {1.0f, 1.0f, 1.0f};
    lights.sun.intensity_lux = 100000.0f;
    lights.sun.cast_shadows = true;
    const Vec3 dir = glm::normalize(Vec3(0.0f, -0.5f, 0.866f));
    lights.sun_direction = {dir.x, dir.y, dir.z};

    sp.lod1_distance_m = 1000.0f;
    sp.impostor_distance_m = 1000.0f; // LOD mesh casters
    const auto mesh_base = shadow_share(rig, cam, lights, 0.05f, 0.9f);
    const auto mesh_body = shadow_share(rig, cam, lights, 1.5f, 4.0f);
    sp.lod1_distance_m = 0.0f;
    sp.impostor_distance_m = 0.01f; // impostor casters
    const auto imp_base = shadow_share(rig, cam, lights, 0.05f, 0.9f);
    const auto imp_body = shadow_share(rig, cam, lights, 1.5f, 4.0f);
    const auto s = rig.stats();
    const auto share = [](ShadowShare v) { return static_cast<f32>(v.shadowed) / static_cast<f32>(std::max(v.ground, 1u)); };
    INFO("trunk base 0.05-0.9 m: mesh " << mesh_base.shadowed << "/" << mesh_base.ground << ", impostor "
                                       << imp_base.shadowed << "/" << imp_base.ground);
    INFO("body 1.5-4 m: mesh " << mesh_body.shadowed << "/" << mesh_body.ground << ", impostor " << imp_body.shadowed
                               << "/" << imp_body.ground);
    WARN("impostor shadow share at the trunk base " << share(imp_base) << " (mesh " << share(mesh_base)
                                                    << "), body " << share(imp_body) << " (mesh " << share(mesh_body)
                                                    << ")");
    CHECK(s.lod_instances[2] == 1u);
    CHECK(mesh_base.ground > 100u);
    CHECK(share(mesh_base) > 0.75f); // the CSM bias leaves the first centimeters lit
    CHECK(share(mesh_body) > 0.9f);
    CHECK(share(imp_body) > 0.8f);
    CHECK(share(imp_base) > 0.8f); // regression: the caster pushed under the ground left this lit
    rig.device->wait_idle();
    rig.device->destroy_texture(sp.impostor.albedo_alpha);
    rig.device->destroy_texture(sp.impostor.normal_thickness);
    CHECK(rig.device->validation_error_count() == 0u);
}

namespace {

struct LeafShot {
    Vec3 rgb{-1.0f};     // mean lit color of the leaf center
    f32 normal_y = 0.0f; // mean G-Buffer normal y there
};

/// One horizontal thin leaf 2 m up, authored normal +y, seen from below with no sun: only ambient
/// light reaches it, so its color follows the shading normal. `trust_winding` false is a crown whose spherical normals contradict the faces.
LeafShot leaf_from_below(f32 translucency, bool trust_winding) {
    FoliageRig rig;
    if (!rig.init_foliage(false, kVoid, 0xFF'FF'FF'FFu, true)) return {};
    std::vector<render::FoliageVertex> v;
    for (const auto& [x, z, u, t] : {std::array<f32, 4>{-1.0f, -1.0f, 0.0f, 0.0f}, {1.0f, -1.0f, 1.0f, 0.0f},
                                     {1.0f, 1.0f, 1.0f, 1.0f}, {-1.0f, 1.0f, 0.0f, 1.0f}}) {
        v.push_back({.position = {x, 2.0f, z}, .normal = {0.0f, 1.0f, 0.0f}, .tangent = {1.0f, 0.0f, 0.0f, 1.0f},
                     .uv0 = {u, t}, .color = 0xFFFFFFFFu});
    }
    const std::vector<u32> idx = {0, 2, 1, 0, 3, 2}; // counter-clockwise seen from +y: the front faces up
    auto& sp = rig.data.species[0];
    rig.device->destroy_buffer(rig.vb); // the rig destroys its own buffers: swap them
    rig.device->destroy_buffer(rig.ib);
    rig.vb = rig.upload(std::span(reinterpret_cast<const u8*>(v.data()), v.size() * sizeof(v[0])), true, false);
    rig.ib = rig.upload(std::span(reinterpret_cast<const u8*>(idx.data()), idx.size() * 4u), false, true);
    sp.lod0.vertex_buffer = rig.vb;
    sp.lod0.index_buffer = rig.ib;
    sp.lod0.parts[0].index_count = 6;
    sp.lod0.parts[0].material.translucency = translucency;
    sp.lod0.parts[0].material.trust_winding = trust_winding;
    sp.bounds = {.center = {0.0f, 2.0f, 0.0f}, .radius = 1.5f, .height = 2.0f};
    rig.set_instances({render::FoliageInstance{}});
    render::PbrLightData lights{};
    lights.sun.intensity_lux = 0.0f;
    lights.sun.cast_shadows = false;
    lights.sun_direction = {0.0f, -1.0f, 0.0f};
    const auto cam = camera_at(Vec3(0.0f, 0.2f, -0.6f), Vec3(0.0f, 2.0f, 0.0f), rig.width, rig.height);
    rig.frame(cam, &lights);
    const auto hdr = rig.device->readback_texture(rig.bundle.hdr_lit);
    const auto nrm = rig.device->readback_texture(rig.bundle.targets.normal);
    REQUIRE(hdr.has_value());
    REQUIRE(nrm.has_value());
    LeafShot shot{.rgb = Vec3(0.0f)};
    for (u32 y = rig.height / 2u - 10u; y < rig.height / 2u + 10u; ++y) {
        for (u32 x = rig.width / 2u - 10u; x < rig.width / 2u + 10u; ++x) {
            const auto c = read_rgba16f(*hdr, rig.width, x, y);
            shot.rgb += Vec3(c[0], c[1], c[2]) / 400.0f;
            shot.normal_y += read_rgba16f(*nrm, rig.width, x, y)[1] / 400.0f;
        }
    }
    CHECK(rig.device->validation_error_count() == 0u);
    return shot;
}

} // namespace

TEST_CASE("Untrusted-winding foliage normals face the viewer", "[pbr][foliage][vulkan]") {
    // Palm fronds with spherical crown normals: the winding is untrusted, both faces draw with the
    // authored +y normal. Seen from below it must shade like the trusted back face, not the far side.
    const auto trusted = leaf_from_below(0.45f, true);
    const auto untrusted = leaf_from_below(0.45f, false);
    if (trusted.rgb.x < 0.0f || untrusted.rgb.x < 0.0f) return;
    INFO("normal y: trusted " << trusted.normal_y << ", untrusted " << untrusted.normal_y);
    INFO("rgb: trusted " << trusted.rgb.x << " " << trusted.rgb.y << " " << trusted.rgb.z << ", untrusted "
                         << untrusted.rgb.x << " " << untrusted.rgb.y << " " << untrusted.rgb.z);
    WARN("untrusted-winding leaf from below: normal y " << untrusted.normal_y << " (trusted " << trusted.normal_y
                                                        << ")");
    // Mirrored across the view plane (not negated): it leans toward this oblique camera.
    CHECK(untrusted.normal_y < -0.7f); // regression: +1 (facing away from the camera)
    // Lit by the ground hemisphere like the trusted back face, not by the sky above the far side
    // (the leaning normal sees a little more sky: same order, not the several times brighter far side).
    CHECK(untrusted.rgb.y < 2.0f * trusted.rgb.y);
}

namespace {

/// 512^2 palm frond (game tex_palm): a central band |u - 0.5| < 0.24 of oblique leaflets, 80 %
/// opaque with an ~11-texel period, clear outside; with the runtime mip chain. `body_mask`: an
/// opaque strip |u - 0.5| < 0.18, the leaflet band's inside (clear of its edge at every mip used).
rhi::TextureHandle make_frond_texture(rhi::IRhiDevice& device, bool body_mask) {
    constexpr u32 kSize = 512;
    asset::ImageRgba8 base{.width = kSize, .height = kSize};
    base.pixels.assign(static_cast<usize>(kSize) * kSize * 4u, 255u);
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = 0; x < kSize; ++x) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / kSize;
            const f32 v = (static_cast<f32>(y) + 0.5f) / kSize;
            const f32 dx = std::abs(u - 0.5f);
            const f32 phase = (dx * 1.2f + v) * 46.0f;
            const bool leaflet = std::abs(phase - std::floor(phase) - 0.5f) < 0.4f && dx < 0.24f;
            base.pixels[(static_cast<usize>(y) * kSize + x) * 4u + 3u] = (body_mask ? dx < 0.18f : leaflet) ? 255u : 0u;
        }
    }
    const auto chain = asset::generate_mip_chain(base, false);
    auto tex = device.create_texture({.width = kSize, .height = kSize, .mip_levels = static_cast<u32>(chain.size()),
                                      .format = rhi::Format::RGBA8_UNORM, .debug_name = "test_foliage_frond"});
    REQUIRE(tex.has_value());
    for (u32 mip = 0; mip < chain.size(); ++mip) REQUIRE(device.upload_texture(*tex, chain[mip].pixels, mip).has_value());
    return *tex;
}

/// Per-pixel coverage (reversed-Z depth != clear) averaged over `frames` TAA frames (jittered,
/// rotating noise), or one still frame (no TAA: the plain cutoff).
std::vector<f32> frond_coverage(FoliageRig& rig, DepthReader& reader, render::PbrCameraData cam, u32 frames) {
    std::vector<f32> acc(static_cast<usize>(rig.width) * rig.height, 0.0f);
    for (u32 f = 0; f < frames; ++f) {
        cam.jitter = frames > 1u ? std::array<f32, 2>{0.25f * ((f % 4u) < 2u ? 1.0f : -1.0f),
                                                      0.25f * ((f % 2u) == 0u ? 1.0f : -1.0f)}
                                 : std::array<f32, 2>{0.0f, 0.0f};
        cam.frame_index = f;
        rig.gbuffer(cam, &reader);
        rig.device->wait_idle();
        const auto depth = reader.read(*rig.device);
        for (usize i = 0; i < acc.size(); ++i) acc[i] += (depth[i] > 0.0f ? 1.0f : 0.0f) / static_cast<f32>(frames);
    }
    return acc;
}

/// With YR_FOLIAGE_EVIDENCE_DIR set: the TAA coverage map as a grey PNG (white = always covered).
void write_coverage_png(const FoliageRig& rig, const std::vector<f32>& cov, const std::string& name) {
    const char* dir = std::getenv("YR_FOLIAGE_EVIDENCE_DIR");
    if (dir == nullptr || *dir == '\0') return;
    std::filesystem::create_directories(dir);
    asset::ImageRgba8 img{.width = rig.width, .height = rig.height};
    img.pixels.resize(static_cast<usize>(rig.width) * rig.height * 4u, 255u);
    for (usize i = 0; i < cov.size(); ++i) {
        const auto v = static_cast<u8>(std::lround(255.0f * std::clamp(cov[i], 0.0f, 1.0f)));
        img.pixels[i * 4u] = img.pixels[i * 4u + 1u] = img.pixels[i * 4u + 2u] = v;
    }
    REQUIRE(asset::write_png_rgba8((std::filesystem::path(dir) / name).string(), img).has_value());
}

} // namespace

TEST_CASE("Dense leaflet fronds keep their covered share under the TAA alpha test", "[pbr][foliage][vulkan]") {
    // ECR-G13: palm fronds (80 % opaque leaflet band on a 1 x 3 m card, UV 3:1) read as stippled
    // glass under TAA: past texture LOD 1 the alpha is tested against a noise as the covered share,
    // but the mip chain had rescaled it down (coverage preservation for a fixed 0.5 cutoff), so
    // only ~half of the leaf body survived.
    FoliageRig rig;
    rig.width = 960;
    rig.height = 540;
    rig.plant_height = 3.0f;
    if (!rig.init_foliage(false, kVoid)) return;
    const auto frond = make_frond_texture(*rig.device, false);
    const auto body = make_frond_texture(*rig.device, true);
    auto& sp = rig.data.species[0];
    sp.lod0.parts[0].index_count = 6; // the x-axis quad only (no second card behind the holes)
    sp.lod1_distance_m = 1000.0f;
    sp.cull_distance_m = 1000.0f;
    rig.set_instances({render::FoliageInstance{}});
    DepthReader reader;
    reader.init(*rig.device);
    struct View {
        f32 dist;
        f32 yaw_deg; // around the card's vertical axis, from its normal: foreshortens u
    };
    for (const View view : {View{3.0f, 0.0f}, View{8.0f, 0.0f}, View{16.0f, 0.0f}, View{6.0f, 65.0f}}) {
        const f32 a = glm::radians(view.yaw_deg);
        const auto cam = camera_at(Vec3(view.dist * std::sin(a), 1.5f, view.dist * std::cos(a)), Vec3(0.0f, 1.5f, 0.0f),
                                   rig.width, rig.height);
        sp.lod0.parts[0].material.albedo_tex = body;
        rig.pbr.set_foliage(rig.data);
        const auto mask = frond_coverage(rig, reader, cam, 1u);
        sp.lod0.parts[0].material.albedo_tex = frond;
        rig.pbr.set_foliage(rig.data);
        const auto taa = frond_coverage(rig, reader, cam, 16u);
        const auto fixed = frond_coverage(rig, reader, cam, 1u);
        f64 n = 0.0;
        f64 kept_taa = 0.0;
        f64 kept_fixed = 0.0;
        for (usize i = 0; i < mask.size(); ++i) {
            if (mask[i] < 0.5f) continue;
            n += 1.0;
            kept_taa += taa[i];
            kept_fixed += fixed[i];
        }
        const f32 share_taa = static_cast<f32>(kept_taa / std::max(n, 1.0));
        const f32 share_fixed = static_cast<f32>(kept_fixed / std::max(n, 1.0));
        write_coverage_png(rig, taa, "frond_" + std::to_string(static_cast<int>(view.dist)) + "m_yaw" +
                                         std::to_string(static_cast<int>(view.yaw_deg)) + ".png");
        WARN("frond body at " << view.dist << " m, yaw " << view.yaw_deg << ": " << n << " px, covered share TAA "
                              << share_taa << ", fixed cutoff " << share_fixed << " (texture 0.8)");
        CHECK(n > 300.0);
        CHECK(share_taa > 0.72f); // regression: 0.5-0.6 once the LOD passed 1
        CHECK(share_taa < 0.9f);  // the gaps stay (TAA blends the sub-pixel ones)
        CHECK(share_fixed > 0.72f);
    }
    reader.destroy(*rig.device);
    rig.device->wait_idle();
    rig.device->destroy_texture(frond);
    rig.device->destroy_texture(body);
    CHECK(rig.device->validation_error_count() == 0u);
}
