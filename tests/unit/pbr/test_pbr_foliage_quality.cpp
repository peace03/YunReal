// Foliage quality acceptance tests (JejuOlle foliage report item 4): coverage-preserving alpha
// test for thin leaves and impostor crowns, impostor CSM casters and their cross-fade with the
// LOD1 mesh casters. With YR_FOLIAGE_EVIDENCE_DIR set, the evidence case writes PNG screenshots
// (near leaves, far impostor crowns, impostor shadows) there.
#include "foliage_test_helpers.hpp"

#include "yunreal/asset/image_io.hpp"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>

using namespace yr;
using namespace yr::pbr_test;
using namespace yr::terrain_test;
using namespace yr::foliage_test;

namespace {

const auto kVoid = [](f32, f32) { return -500.0f; };
const auto kFlat = [](f32, f32) { return 0.0f; };

/// 256^2 "thin leaves" albedo: 1-texel blades (every third column, random 12-of-16 runs, ~25 %
/// opaque) with the engine's runtime mip chain (asset::generate_mip_chain, coverage-preserving).
rhi::TextureHandle make_leaf_texture(rhi::IRhiDevice& device) {
    constexpr u32 kSize = 256;
    asset::ImageRgba8 base{.width = kSize, .height = kSize};
    base.pixels.assign(static_cast<usize>(kSize) * kSize * 4u, 255u);
    for (u32 y = 0; y < kSize; ++y) {
        for (u32 x = 0; x < kSize; ++x) {
            u32 h = x * 73856093u;
            h ^= h >> 13u;
            h *= 0x5bd1e995u;
            h ^= h >> 15u;
            const bool blade = x % 3u == 0u && (y + h) % 16u < 12u;
            base.pixels[(static_cast<usize>(y) * kSize + x) * 4u + 3u] = blade ? 255u : 0u;
        }
    }
    const auto chain = asset::generate_mip_chain(base, false);
    auto tex = device.create_texture({.width = kSize, .height = kSize, .mip_levels = static_cast<u32>(chain.size()),
                                      .format = rhi::Format::RGBA8_UNORM, .debug_name = "test_foliage_thin_leaves"});
    REQUIRE(tex.has_value());
    for (u32 mip = 0; mip < chain.size(); ++mip) REQUIRE(device.upload_texture(*tex, chain[mip].pixels, mip).has_value());
    return *tex;
}

/// Per-pixel coverage of G-Buffer-only renders (reversed-Z depth != clear), averaged over
/// `frames` TAA frames (jittered, rotating noise) or a single still frame.
std::vector<f32> coverage_map(FoliageRig& rig, DepthReader& reader, render::PbrCameraData cam, u32 frames) {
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

f32 sum(const std::vector<f32>& v) {
    f64 s = 0.0;
    for (const f32 x : v) s += x;
    return static_cast<f32>(s);
}

render::PbrCameraData view_at_45(const FoliageRig& rig, f32 dist, f32 y = 1.0f) {
    const f32 a = glm::radians(45.0f);
    return camera_at(Vec3(dist * std::cos(a), y, dist * std::sin(a)), Vec3(0.0f, y, 0.0f), rig.width, rig.height);
}

render::PbrLightData sun(Vec3 dir) {
    render::PbrLightData l{};
    l.sun.color = {1.0f, 1.0f, 1.0f};
    l.sun.intensity_lux = 100000.0f;
    l.sun.cast_shadows = true;
    l.sun_direction = {dir.x, dir.y, dir.z};
    return l;
}

/// Ground pixels (same albedo with and without the casters) at least 50 % darker with them.
u32 shadowed_ground(FoliageRig& rig, const render::PbrCameraData& cam, const render::PbrLightData& lights,
                    const std::vector<render::FoliageInstance>& casters) {
    auto away = casters;
    for (auto& i : away) i.position[2] += 1000.0f; // past the cull distance: no casters
    rig.set_instances(away);
    rig.frame(cam, &lights);
    const auto lit = rig.device->readback_texture(rig.bundle.hdr_lit);
    const auto lit_albedo = rig.device->readback_texture(rig.bundle.targets.albedo);
    rig.set_instances(casters);
    rig.frame(cam, &lights);
    const auto shaded = rig.device->readback_texture(rig.bundle.hdr_lit);
    const auto albedo = rig.device->readback_texture(rig.bundle.targets.albedo);
    REQUIRE(lit.has_value());
    REQUIRE(shaded.has_value());
    REQUIRE(lit_albedo.has_value());
    REQUIRE(albedo.has_value());
    u32 n = 0;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            const usize o = (static_cast<usize>(y) * rig.width + x) * 4u;
            if (std::memcmp(lit_albedo->data() + o, albedo->data() + o, 4u) != 0) continue; // a plant covers it
            const f32 a = luminance(read_rgba16f(*lit, rig.width, x, y));
            const f32 b = luminance(read_rgba16f(*shaded, rig.width, x, y));
            n += (a > 0.0f && b < 0.5f * a) ? 1u : 0u;
        }
    }
    return n;
}

void write_evidence(const FoliageRig& rig, const std::vector<f32>& hdr, const char* name) {
    const char* dir = std::getenv("YR_FOLIAGE_EVIDENCE_DIR");
    if (dir == nullptr || *dir == '\0') return;
    std::filesystem::create_directories(dir);
    f64 sum = 0.0;
    u32 lit = 0;
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            const usize o = (static_cast<usize>(y) * rig.width + x) * 4u;
            const f32 l = luminance({hdr[o], hdr[o + 1u], hdr[o + 2u], 1.0f});
            if (l > 0.0f && std::isfinite(l)) {
                sum += l;
                ++lit;
            }
        }
    }
    const f32 exposure = lit > 0u ? 0.35f / static_cast<f32>(sum / lit) : 1.0f;
    asset::ImageRgba8 img{.width = rig.width, .height = rig.height};
    img.pixels.resize(static_cast<usize>(rig.width) * rig.height * 4u);
    for (u32 y = 0; y < rig.height; ++y) {
        for (u32 x = 0; x < rig.width; ++x) {
            const f32* c = hdr.data() + (static_cast<usize>(y) * rig.width + x) * 4u;
            u8* p = img.pixels.data() + (static_cast<usize>(y) * rig.width + x) * 4u;
            for (u32 k = 0; k < 3u; ++k) {
                const f32 v = std::isfinite(c[k]) ? std::max(c[k], 0.0f) * exposure : 0.0f;
                p[k] = static_cast<u8>(std::lround(255.0f * std::pow(v / (1.0f + v), 1.0f / 2.2f)));
            }
            p[3] = 255u;
        }
    }
    REQUIRE(asset::write_png_rgba8((std::filesystem::path(dir) / name).string(), img).has_value());
}

} // namespace

TEST_CASE("Thin alpha-tested leaves stay solid and keep their coverage with distance", "[pbr][foliage][vulkan]") {
    FoliageRig rig;
    rig.width = 960;
    rig.height = 540;
    if (!rig.init_foliage(false, kVoid)) return;
    const auto leaves = make_leaf_texture(*rig.device);
    auto& sp = rig.data.species[0];
    sp.lod1_distance_m = 1000.0f;
    sp.cull_distance_m = 1000.0f;
    rig.set_instances({render::FoliageInstance{}});
    DepthReader reader;
    reader.init(*rig.device);
    f32 taa_near = 0.0f;
    for (const f32 dist : {1.2f, 8.0f, 30.0f}) {
        const auto cam = view_at_45(rig, dist);
        sp.lod0.parts[0].material.albedo_tex = {};
        rig.pbr.set_foliage(rig.data);
        const f32 opaque = sum(coverage_map(rig, reader, cam, 1u));
        sp.lod0.parts[0].material.albedo_tex = leaves;
        rig.pbr.set_foliage(rig.data);
        const f32 fixed = sum(coverage_map(rig, reader, cam, 1u)) / opaque; // plain cutoff (no TAA)
        const auto taa_map = coverage_map(rig, reader, cam, 16u);
        const f32 taa = sum(taa_map) / opaque;
        f32 partial = 0.0f; // covered in some frames only: reads as see-through ("glassy") after TAA
        for (const f32 c : taa_map) partial += (c > 0.1f && c < 0.9f) ? c : 0.0f;
        partial /= std::max(sum(taa_map), 1.0f);
        WARN("thin leaves at " << dist << " m: opaque " << opaque << " px, coverage fixed cutoff " << fixed
                               << ", TAA " << taa << ", partial share " << partial);
        CHECK(opaque > 300.0f);
        if (dist < 2.0f) {
            taa_near = taa;
            // Near (mip 0): the TAA test keeps the cutoff's coverage. (The partial share of these
            // ~2 px blades is jitter-bound either way; it is reported, not checked.)
            CHECK(taa > 0.85f * fixed);
            CHECK(taa < 1.25f * fixed);
        } else {
            // Far: the leaf density stays close to the near one (no thinning out to nothing).
            CHECK(taa > 0.6f * taa_near);
            CHECK(taa < 2.0f * taa_near);
        }
    }
    reader.destroy(*rig.device);
    rig.device->wait_idle();
    rig.device->destroy_texture(leaves);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Impostor crowns keep the leaf density of the mesh", "[pbr][foliage][impostor][vulkan]") {
    FoliageRig rig;
    rig.width = 960;
    rig.height = 540;
    if (!rig.init_foliage(false, kVoid)) return;
    const auto leaves = make_leaf_texture(*rig.device);
    auto& sp = rig.data.species[0];
    sp.lod0.parts[0].material.albedo_tex = leaves;
    auto baked = rig.pbr.bake_foliage_impostor(*rig.device, sp.lod0, sp.bounds);
    REQUIRE(baked.has_value());
    sp.impostor = *baked;
    sp.fade_width_m = 0.01f;
    sp.cull_distance_m = 1000.0f;
    rig.set_instances({render::FoliageInstance{.scale = 2.0f, .yaw = 0.3f}});
    DepthReader reader;
    reader.init(*rig.device);
    for (const f32 dist : {12.0f, 40.0f, 80.0f}) {
        const auto cam = view_at_45(rig, dist, 2.0f);
        sp.lod1_distance_m = 1000.0f;
        sp.impostor_distance_m = 1000.0f;
        rig.pbr.set_foliage(rig.data);
        const f32 mesh = sum(coverage_map(rig, reader, cam, 16u));
        sp.lod1_distance_m = 0.0f;
        sp.impostor_distance_m = 0.01f;
        rig.pbr.set_foliage(rig.data);
        const f32 imp = sum(coverage_map(rig, reader, cam, 16u));
        const f32 r = imp / std::max(mesh, 1.0f);
        WARN("thin-leaf crown at " << dist << " m (TAA): mesh " << mesh << " px, impostor " << imp << " px, ratio "
                                   << r);
        CHECK(mesh > 20.0f);
        CHECK(r > 0.6f);
        CHECK(r < 1.6f);
    }
    reader.destroy(*rig.device);
    rig.device->wait_idle();
    rig.device->destroy_texture(sp.impostor.albedo_alpha);
    rig.device->destroy_texture(sp.impostor.normal_thickness);
    rig.device->destroy_texture(leaves);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Foliage impostors cast CSM shadows that cross-fade with the mesh casters",
          "[pbr][foliage][impostor][vulkan][csm]") {
    FoliageRig rig;
    if (!rig.init_foliage(true, kFlat)) return;
    auto& sp = rig.data.species[0];
    auto baked = rig.pbr.bake_foliage_impostor(*rig.device, sp.lod0, sp.bounds);
    REQUIRE(baked.has_value());
    sp.impostor = *baked;
    sp.lod1_distance_m = 10.0f;
    sp.fade_width_m = 4.0f;
    // A row of 3x plants (6 m tall) about 34-38 m from the camera; the sun shines from -z.
    auto row = grid(7, 1, 34.0f, 0.0f, 1.5f);
    for (auto& i : row) i.scale = 3.0f;
    const auto lights = sun(glm::normalize(Vec3(0.0f, -0.6f, 0.8f)));
    const auto cam = camera_at(Vec3(20.0f, 30.0f, -6.0f), Vec3(38.0f, 0.0f, 5.0f), rig.width, rig.height);
    sp.impostor_distance_m = 25.0f; // the whole row is impostor
    const u32 impostor_shadow = shadowed_ground(rig, cam, lights, row);
    const auto s = rig.stats();
    sp.impostor_distance_m = 1000.0f; // the whole row is LOD1 mesh
    const u32 mesh_shadow = shadowed_ground(rig, cam, lights, row);
    INFO("shadowed ground pixels: impostor " << impostor_shadow << ", mesh " << mesh_shadow << ", casters "
                                             << s.shadow_casters << ", shadow draws " << s.shadow_draw_calls);
    CHECK(s.lod_instances[2] > 0u);
    CHECK(s.lod_instances[1] == 0u);
    CHECK(s.shadow_casters > 0u);
    CHECK(mesh_shadow > 200u);
    CHECK(impostor_shadow > 0.6f * static_cast<f32>(mesh_shadow));
    CHECK(impostor_shadow < 1.6f * static_cast<f32>(mesh_shadow));

    // Sweep the mesh -> impostor transition across the row: the ground shadow never pops.
    std::vector<u32> sweep;
    for (f32 t = 30.0f; t <= 52.0f; t += 2.0f) {
        sp.impostor_distance_m = t;
        sweep.push_back(shadowed_ground(rig, cam, lights, row));
    }
    for (usize k = 0; k < sweep.size(); ++k) {
        INFO("transition " << 30.0f + 2.0f * static_cast<f32>(k) << " m: " << sweep[k] << " px (mesh " << mesh_shadow
                           << ")");
        CHECK(sweep[k] > 0.6f * static_cast<f32>(mesh_shadow));
        if (k > 0u) {
            const f32 step = std::abs(static_cast<f32>(sweep[k]) - static_cast<f32>(sweep[k - 1u]));
            CHECK(step < 0.25f * static_cast<f32>(mesh_shadow));
        }
    }
    rig.device->wait_idle();
    rig.device->destroy_texture(sp.impostor.albedo_alpha);
    rig.device->destroy_texture(sp.impostor.normal_thickness);
    CHECK(rig.device->validation_error_count() == 0u);
}

TEST_CASE("Foliage quality evidence: near leaves, far impostor crowns, shadows",
          "[pbr][foliage][impostor][vulkan][csm][evidence]") {
    FoliageRig rig;
    rig.width = 960;
    rig.height = 540;
    rig.plant_height = 4.0f;
    if (!rig.init_foliage(true, kFlat)) return;
    const auto leaves = make_leaf_texture(*rig.device);
    auto& sp = rig.data.species[0];
    sp.lod0.parts[0].material.albedo_tex = leaves;
    auto baked = rig.pbr.bake_foliage_impostor(*rig.device, sp.lod0, sp.bounds);
    REQUIRE(baked.has_value());
    sp.impostor = *baked;
    sp.lod1_distance_m = 15.0f;
    sp.impostor_distance_m = 30.0f;
    sp.fade_width_m = 4.0f;
    // A field 0..90 m along +x, 2 m spacing, varied yaw.
    auto field = grid(46, 21, 0.0f, -20.0f, 2.0f);
    for (usize i = 0; i < field.size(); ++i) field[i].yaw = static_cast<f32>(i % 17u) * 0.37f;
    rig.set_instances(field);
    const auto lights = sun(glm::normalize(Vec3(0.3f, -0.6f, 0.75f)));
    struct Shot {
        const char* name;
        Vec3 eye;
        Vec3 target;
    };
    const Shot shots[] = {
        {"near_leaves.png", Vec3(-2.6f, 2.2f, 0.6f), Vec3(1.0f, 2.2f, 0.0f)},
        {"far_crowns.png", Vec3(-6.0f, 3.0f, 1.0f), Vec3(60.0f, 2.0f, 1.0f)},
        {"impostor_shadows.png", Vec3(22.0f, 26.0f, -30.0f), Vec3(52.0f, 0.0f, -4.0f)},
    };
    for (const Shot& shot : shots) {
        // 16 jittered frames averaged in linear HDR: a stand-in for the TAA resolve.
        auto cam = camera_at(shot.eye, shot.target, rig.width, rig.height);
        constexpr u32 kFrames = 16;
        f64 foliage_ms = 0.0; // mean over the frames
        f64 shadow_ms = 0.0;
        std::vector<f32> acc(static_cast<usize>(rig.width) * rig.height * 4u, 0.0f);
        for (u32 f = 0; f < kFrames; ++f) {
            cam.jitter = {0.25f * ((f % 4u) < 2u ? 1.0f : -1.0f), 0.25f * ((f % 2u) == 0u ? 1.0f : -1.0f)};
            cam.frame_index = f;
            rig.frame(cam, &lights);
            for (const auto& t : rig.device->last_pass_timings()) {
                if (t.pass_name.starts_with("foliage_")) foliage_ms += t.gpu_time_ms / kFrames;
                if (t.pass_name.starts_with("foliage_shadow_")) shadow_ms += t.gpu_time_ms / kFrames;
            }
            const auto hdr = rig.device->readback_texture(rig.bundle.hdr_lit);
            REQUIRE(hdr.has_value());
            for (u32 y = 0; y < rig.height; ++y) {
                for (u32 x = 0; x < rig.width; ++x) {
                    const auto c = read_rgba16f(*hdr, rig.width, x, y);
                    for (u32 k = 0; k < 4u; ++k) {
                        acc[(static_cast<usize>(y) * rig.width + x) * 4u + k] += c[k] / static_cast<f32>(kFrames);
                    }
                }
            }
        }
        write_evidence(rig, acc, shot.name);
        const auto s = rig.stats();
        WARN(shot.name << ": foliage GPU " << foliage_ms << " ms (shadow " << shadow_ms << " ms), LOD "
                       << s.lod_instances[0] << "/" << s.lod_instances[1] << "/" << s.lod_instances[2]
                       << ", shadow casters " << s.shadow_casters << ", shadow draws " << s.shadow_draw_calls);
    }
    rig.device->wait_idle();
    rig.device->destroy_texture(sp.impostor.albedo_alpha);
    rig.device->destroy_texture(sp.impostor.normal_thickness);
    rig.device->destroy_texture(leaves);
    CHECK(rig.device->validation_error_count() == 0u);
}
