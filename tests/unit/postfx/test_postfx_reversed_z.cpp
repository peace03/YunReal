#include "../pbr/pbr_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/render/postfx_passes.hpp"

#include <cmath>
#include <memory>
#include <vector>

// Reversed-Z end to end: PBR G-Buffer (GreaterOrEqual, clear 0) -> GTAO -> deferred lighting ->
// transparent forward (manual depth test) -> PostFX sky / fog / TAA / tonemap, all compiled with
// YR_REVERSED_Z, on the runtime's finite-far range (near 0.15, far 3200).

using namespace yr::pbr_test;

namespace {

constexpr yr::u32 kSize = 128;
constexpr yr::f32 kNear = 0.15f;
constexpr yr::f32 kFar = 3200.0f;

yr::render::PbrCameraData make_camera(bool reversed_z) {
    const yr::Vec3 eye(0.0f, 1.35f, 4.0f);
    const yr::Mat4 view = glm::lookAtRH(eye, yr::Vec3(0.0f, 0.7f, 0.0f), yr::Vec3(0.0f, 1.0f, 0.0f));
    const yr::f32 fov = glm::radians(48.0f);
    const yr::Mat4 proj = reversed_z ? yr::ecs::perspective_reversed_z(fov, 1.0f, kNear, kFar)
                                     : glm::perspectiveRH_ZO(fov, 1.0f, kNear, kFar);
    const yr::Mat4 vp = proj * view;
    return yr::render::PbrCameraData{
        .view_proj = to_array(vp),
        .inv_view_proj = to_array(glm::inverse(vp)),
        .view = to_array(view),
        .proj = to_array(proj),
        .prev_view_proj = to_array(vp),
        .position = {eye.x, eye.y, eye.z},
        .near_plane = kNear,
        .far_plane = kFar,
        .width = kSize,
        .height = kSize,
        .jitter = {0.0f, 0.0f},
    };
}

[[nodiscard]] std::array<yr::u32, 2> project_px(const yr::render::PbrCameraData& cam, const yr::Vec3& p) {
    const yr::Vec4 clip = glm::make_mat4(cam.view_proj.data()) * yr::Vec4(p, 1.0f);
    const yr::f32 x = (clip.x / clip.w * 0.5f + 0.5f) * static_cast<yr::f32>(kSize);
    const yr::f32 y = (0.5f - clip.y / clip.w * 0.5f) * static_cast<yr::f32>(kSize);
    return {static_cast<yr::u32>(x), static_cast<yr::u32>(y)};
}

[[nodiscard]] yr::render::PbrDrawItem make_draw(const UploadedMesh& mesh, const yr::Mat4& model,
                                                const yr::render::PbrMaterialData& material) {
    return yr::render::PbrDrawItem{
        .model_matrix = to_array(model),
        .prev_model_matrix = to_array(model),
        .vertex_buffer = mesh.vb,
        .index_buffer = mesh.ib,
        .index_count = mesh.index_count,
        .material = material,
    };
}

// The RHI has no depth-format readback, so depth is verified through what reads it: the
// deferred/sky far test, transparent occlusion and the projection math test in yr_core_ecs_tests.
struct Frame {
    std::vector<yr::u8> hdr;
    [[nodiscard]] std::array<yr::f32, 4> at(std::array<yr::u32, 2> p) const { return read_rgba16f(hdr, kSize, p[0], p[1]); }
};

[[nodiscard]] bool all_finite(const std::vector<yr::u8>& rgba16f) {
    for (size_t i = 0; i + 1 < rgba16f.size(); i += 2) {
        yr::u16 h = 0;
        std::memcpy(&h, rgba16f.data() + i, 2);
        if ((h & 0x7C00u) == 0x7C00u) {
            return false;
        }
    }
    return true;
}

struct Scene {
    yr::rhi::IRhiDevice& device;
    UploadedMesh cube;
    UploadedMesh sphere;
    std::vector<yr::render::PbrDrawItem> opaque;
    yr::render::PbrDrawItem glass_front{};
    yr::render::PbrDrawItem glass_hidden{};
    yr::render::PbrLightData lights{};

    explicit Scene(yr::rhi::IRhiDevice& dev)
        : device(dev),
          cube(upload_mesh(dev, yr::asset::create_procedural_cube(1.0f))),
          sphere(upload_mesh(dev, yr::asset::create_procedural_uv_sphere(0.6f, 32, 48))) {
        // Grey sphere in front, plus a green emissive wall ~1.5 km away on the right half of the
        // frame: past the 0.9999 standard-Z sky cutoff, but plain geometry under Reversed-Z.
        opaque.push_back(make_draw(sphere, glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.7f, 0.0f)),
                                   {.base_color_factor = {0.7f, 0.7f, 0.7f, 1.0f},
                                    .metallic_factor = 0.0f,
                                    .roughness_factor = 0.6f}));
        opaque.push_back(make_draw(
            cube,
            glm::scale(glm::translate(yr::Mat4(1.0f), yr::Vec3(750.0f, 0.0f, -1500.0f)),
                       yr::Vec3(1400.0f, 4000.0f, 10.0f)),
            {.base_color_factor = {0.02f, 0.02f, 0.02f, 1.0f},
             .metallic_factor = 0.0f,
             .roughness_factor = 1.0f,
             .emissive_factor = {0.0f, 3.0f, 0.0f}}));
        const yr::render::PbrMaterialData blue_glass{
            .base_color_factor = {0.2f, 0.2f, 1.0f, 0.5f},
            .metallic_factor = 0.0f,
            .roughness_factor = 0.3f,
            .emissive_factor = {0.0f, 0.0f, 8.0f},
        };
        const yr::Mat4 small = glm::scale(yr::Mat4(1.0f), yr::Vec3(0.5f));
        glass_front = make_draw(sphere, glm::translate(yr::Mat4(1.0f), yr::Vec3(-0.9f, 0.7f, 1.5f)) * small,
                                blue_glass);
        glass_hidden = make_draw(sphere, glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.7f, -1.2f)) * small,
                                 blue_glass);
        lights.sun.intensity_lux = 60000.0f;
        lights.sun.cast_shadows = false;
        lights.sun_direction = {-0.3f, -0.6f, -0.7f};
    }

    ~Scene() {
        sphere.destroy(device);
        cube.destroy(device);
    }
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
};

struct Targets {
    GbufferTargetBundle gbuf;
    yr::rhi::TextureHandle hdr{}; // UAV-capable so PostFX can composite in place
    yr::rhi::TextureHandle ldr{};
};

[[nodiscard]] Targets make_targets(yr::rhi::IRhiDevice& device) {
    Targets t{.gbuf = GbufferTargetBundle::create(device, kSize, kSize)};
    auto hdr = device.create_texture({.width = kSize, .height = kSize, .format = yr::rhi::Format::RGBA16_FLOAT,
                                      .render_target = true, .uav = true, .debug_name = "revz_hdr"});
    auto ldr = device.create_texture({.width = kSize, .height = kSize, .format = yr::rhi::Format::RGBA8_UNORM,
                                      .render_target = true, .debug_name = "revz_ldr"});
    auto emissive = device.create_texture({.width = kSize, .height = kSize, .format = yr::rhi::Format::RGBA16_FLOAT,
                                           .render_target = true, .debug_name = "revz_gbuf_emissive"});
    REQUIRE(hdr.has_value());
    REQUIRE(ldr.has_value());
    REQUIRE(emissive.has_value());
    t.gbuf.targets.emissive = *emissive; // full-color HDR emission (the far wall is emissive)
    t.hdr = *hdr;
    t.ldr = *ldr;
    return t;
}

void destroy_targets(yr::rhi::IRhiDevice& device, Targets& t) {
    device.destroy_texture(t.ldr);
    device.destroy_texture(t.hdr);
    device.destroy_texture(t.gbuf.targets.emissive);
    t.gbuf.destroy(device);
}

// G-Buffer -> GTAO -> deferred -> transparent into `t.hdr`; returns the lit HDR.
[[nodiscard]] Frame render_pbr(yr::rhi::IRhiDevice& device, yr::render::PbrPipeline& pbr,
                               const yr::render::IblResources& ibl, const Scene& scene,
                               const std::vector<yr::render::PbrDrawItem>& draws,
                               const yr::render::PbrCameraData& camera, Targets& t) {
    yr::render::CsmCascadeData csm{};
    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;
    cmd.begin();
    REQUIRE(pbr.render_gbuffer(device, cmd, camera, draws, t.gbuf.targets).has_value());
    REQUIRE(pbr.render_gtao(device, cmd, camera, t.gbuf.targets.depth, t.gbuf.targets.normal, t.gbuf.targets.gtao)
                .has_value());
    REQUIRE(pbr.render_deferred_lighting(device, cmd, camera, scene.lights, t.gbuf.targets, ibl, csm, t.hdr)
                .has_value());
    REQUIRE(pbr.render_transparent(device, cmd, camera, scene.lights, draws, ibl, t.gbuf.targets.depth, t.hdr)
                .has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());
    device.wait_idle();
    auto hdr = device.readback_texture(t.hdr);
    REQUIRE(hdr.has_value());
    return Frame{.hdr = std::move(*hdr)};
}

[[nodiscard]] yr::render::IblResources bake(yr::rhi::IRhiDevice& device, yr::render::PbrPipeline& pbr) {
    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    (*cmd_ret)->begin();
    auto baked = pbr.bake_ibl(device, **cmd_ret, "procedural_day");
    REQUIRE(baked.has_value());
    (*cmd_ret)->end();
    REQUIRE(device.submit(**cmd_ret).has_value());
    device.wait_idle();
    return *baked;
}

void destroy_ibl(yr::rhi::IRhiDevice& device, const yr::render::IblResources& ibl) {
    device.destroy_texture(ibl.brdf_lut);
    device.destroy_texture(ibl.prefilter_cubemap);
    device.destroy_texture(ibl.irradiance_cubemap);
    device.destroy_texture(ibl.env_cubemap);
}

[[nodiscard]] yr::f32 rel_diff(const std::array<yr::f32, 4>& a, const std::array<yr::f32, 4>& b) {
    const yr::f32 la = luminance(a);
    const yr::f32 lb = luminance(b);
    return std::abs(la - lb) / (std::max)(lb, 1e-3f);
}

} // namespace

TEST_CASE("Reversed-Z PBR + transparent + PostFX render sky, foreground and 1.5 km geometry",
          "[postfx][pbr][vulkan][reversed_z]") {
    auto dev = yr::rhi::create_rhi_device(
        {.backend = yr::rhi::BackendKind::Vulkan, .headless = true, .enable_validation = true});
    if (!dev) {
        WARN("Skipping Vulkan Reversed-Z test: " << dev.error().message);
        return;
    }
    auto& device = **dev;
    const yr::render::PbrPipelineDesc base{.shadow_map_resolution = 256, .ibl_env_size = 64,
                                           .enable_gtao = true, .enable_csm = false};
    yr::render::PbrPipeline pbr_std;
    yr::render::PbrPipeline pbr_rev;
    REQUIRE(pbr_std.initialize(device, base).has_value());
    auto rev_desc = base;
    rev_desc.reversed_z = true;
    REQUIRE(pbr_rev.initialize(device, rev_desc).has_value());
    const auto ibl = bake(device, pbr_rev);

    {
        Scene scene(device);
        Targets t = make_targets(device);
        const auto cam_std = make_camera(false);
        const auto cam_rev = make_camera(true);
        auto with_glass = scene.opaque;
        with_glass.push_back(scene.glass_front);
        with_glass.push_back(scene.glass_hidden);

        const Frame std_opaque = render_pbr(device, pbr_std, ibl, scene, scene.opaque, cam_std, t);
        const Frame rev_opaque = render_pbr(device, pbr_rev, ibl, scene, scene.opaque, cam_rev, t);
        const Frame rev_glass = render_pbr(device, pbr_rev, ibl, scene, with_glass, cam_rev, t);
        CHECK(all_finite(rev_opaque.hdr));
        CHECK(all_finite(rev_glass.hdr));

        const auto px_sphere = project_px(cam_rev, {0.0f, 0.7f, 0.0f});
        const auto px_far = project_px(cam_rev, {450.0f, 0.0f, -1495.0f});
        const std::array<yr::u32, 2> px_sky{8u, 24u};
        const auto px_glass = project_px(cam_rev, {-0.9f, 0.7f, 1.5f});

        // Deferred lighting: the foreground matches standard Z; the far wall is lit, not sky.
        const auto sphere_std = std_opaque.at(px_sphere);
        const auto sphere_rev = rev_opaque.at(px_sphere);
        INFO("sphere luma std " << luminance(sphere_std) << " rev " << luminance(sphere_rev));
        CHECK(luminance(sphere_rev) > 0.05f);
        CHECK(rel_diff(sphere_rev, sphere_std) < 0.03f);
        const auto far_rev = rev_opaque.at(px_far);
        INFO("far wall rgb " << far_rev[0] << ", " << far_rev[1] << ", " << far_rev[2]);
        CHECK(far_rev[1] > 2.0f);
        CHECK(far_rev[1] > 4.0f * (std::max)(far_rev[0], far_rev[2]));
        // Standard Z on the same range quantizes the 1.5 km wall past its 0.9999 sky cutoff.
        CHECK(std_opaque.at(px_far)[1] < 0.5f * far_rev[1]);
        const auto sky_rev = rev_opaque.at(px_sky);

        // Transparent manual depth test: the front glass shows, the one behind the sphere does not.
        const auto glass_on = rev_glass.at(px_glass);
        const auto glass_off = rev_opaque.at(px_glass);
        INFO("front glass b " << glass_on[2] << " vs background b " << glass_off[2]);
        CHECK(glass_on[2] > glass_off[2] + 1.0f);
        CHECK(rel_diff(rev_glass.at(px_sphere), sphere_rev) < 1e-3f);

        // PostFX compiled for Reversed-Z on top of the same frame.
        yr::render::PostFxPipeline postfx;
        REQUIRE(postfx.initialize(device, kSize, kSize, true).has_value());
        yr::render::PostFxInputs inputs{.camera = cam_rev,
                                        .hdr_lit = t.hdr,
                                        .depth = t.gbuf.targets.depth,
                                        .velocity = t.gbuf.targets.velocity,
                                        .out_ldr_lit = t.ldr};
        yr::render::PostFxSettings settings{};
        settings.sun_direction = {0.3f, 0.6f, -0.74f};
        settings.volume.taa_enabled = false;
        settings.volume.bloom_enabled = false;
        settings.volume.volumetric_fog_enabled = false;

        auto cmd_ret = device.create_command_list();
        REQUIRE(cmd_ret.has_value());
        auto& cmd = **cmd_ret;
        cmd.begin();
        REQUIRE(postfx.execute_sky(device, cmd, settings, inputs).has_value());
        cmd.end();
        REQUIRE(device.submit(cmd).has_value());
        device.wait_idle();
        auto sky_hdr = device.readback_texture(t.hdr);
        REQUIRE(sky_hdr.has_value());
        CHECK(all_finite(*sky_hdr));
        const auto sky_px = read_rgba16f(*sky_hdr, kSize, px_sky[0], px_sky[1]);
        const auto far_px = read_rgba16f(*sky_hdr, kSize, px_far[0], px_far[1]);
        const auto sphere_px = read_rgba16f(*sky_hdr, kSize, px_sphere[0], px_sphere[1]);
        INFO("after sky: sky rgb " << sky_px[0] << ", " << sky_px[1] << ", " << sky_px[2] << " far g " << far_px[1]);
        CHECK(sky_px[2] > sky_px[0]); // procedural atmosphere replaced the sky texel
        CHECK(rel_diff(sky_px, sky_rev) > 0.01f);
        CHECK(far_px[1] > (std::max)(far_px[0], far_px[2])); // aerial perspective only hazes it
        CHECK(rel_diff(sphere_px, sphere_rev) < 0.05f);

        // Full chain with fog + TAA (two frames for history) stays finite and keeps the regions apart.
        settings.volume.taa_enabled = true;
        settings.volume.volumetric_fog_enabled = true;
        settings.volume.fog_density = 0.002f;
        for (yr::u32 f = 0; f < 2; ++f) {
            settings.frame_index = f;
            cmd.begin();
            REQUIRE(postfx.execute_all(device, cmd, settings, inputs).has_value());
            cmd.end();
            REQUIRE(device.submit(cmd).has_value());
            device.wait_idle();
        }
        auto taa = device.readback_texture(postfx.taa_output());
        REQUIRE(taa.has_value());
        CHECK(all_finite(*taa));
        auto ldr = device.readback_texture(t.ldr);
        REQUIRE(ldr.has_value());
        const auto ldr_sky = read_rgba8(*ldr, kSize, px_sky[0], px_sky[1]);
        const auto ldr_far = read_rgba8(*ldr, kSize, px_far[0], px_far[1]);
        INFO("ldr sky " << int(ldr_sky[0]) << "," << int(ldr_sky[1]) << "," << int(ldr_sky[2]) << " far "
                        << int(ldr_far[0]) << "," << int(ldr_far[1]) << "," << int(ldr_far[2]));
        CHECK(ldr_sky[2] > ldr_sky[0]);
        CHECK(ldr_far[1] > ldr_far[0]);
        CHECK(ldr_far[1] > ldr_far[2]);

        postfx.destroy(device);
        destroy_targets(device, t);
    }
    destroy_ibl(device, ibl);
    pbr_rev.destroy(device);
    pbr_std.destroy(device);
    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}
