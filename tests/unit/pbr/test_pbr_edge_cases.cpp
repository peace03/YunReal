#include "pbr_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

using namespace yr::pbr_test;

TEST_CASE("PbrPipeline validates CSM shadows, motion vectors, RGBA16F GTAO, and error guards",
          "[pbr][edge][vulkan]") {
    auto dev_ret = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
        .enable_gpu_timestamps = true,
    });
    REQUIRE(dev_ret.has_value());
    auto& device = **dev_ret;

    // 1. Calling methods prior to initialize returns clean Result errors without exceptions
    {
        yr::render::PbrPipeline uninit;
        auto cmd_ret = device.create_command_list();
        REQUIRE(cmd_ret.has_value());
        auto ibl_err = uninit.bake_ibl(device, **cmd_ret);
        REQUIRE_FALSE(ibl_err.has_value());
        REQUIRE(ibl_err.error().code == yr::ErrorCode::InvalidArgument);

        yr::render::RenderGraph graph;
        auto rdg_err = uninit.register_with_rdg(graph, {}, {}, {});
        REQUIRE_FALSE(rdg_err.has_value());
        REQUIRE(rdg_err.error().code == yr::ErrorCode::InvalidArgument);
    }

    // 2. Render with RGBA16_FLOAT GTAO, moving sphere (velocity), and compare shadow ON vs OFF
    constexpr yr::u32 kWidth = 96;
    constexpr yr::u32 kHeight = 96;

    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {
        .shadow_map_resolution = 512,
        .ibl_env_size = 32,
        .enable_gtao = true,
        .enable_csm = true,
    }).has_value());

    GbufferTargetBundle bundle = GbufferTargetBundle::create(
        device, kWidth, kHeight, yr::rhi::Format::RGBA16_FLOAT);

    const auto sphere_asset = yr::asset::create_procedural_uv_sphere(0.75f, 16, 24);
    const auto cube_asset = yr::asset::create_procedural_cube(1.0f);
    UploadedMesh sphere_gpu = upload_mesh(device, sphere_asset);
    UploadedMesh cube_gpu = upload_mesh(device, cube_asset);

    const yr::Mat4 sphere_cur = glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.8f, 0.0f));
    const yr::Mat4 sphere_prev = glm::translate(yr::Mat4(1.0f), yr::Vec3(-0.35f, 0.8f, 0.0f));
    const yr::Mat4 ground_mat =
        glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, -0.1f, 0.0f)) *
        glm::scale(yr::Mat4(1.0f), yr::Vec3(12.0f, 0.2f, 12.0f));

    std::vector<yr::render::PbrDrawItem> draws;
    draws.push_back({
        .model_matrix = to_array(sphere_cur),
        .prev_model_matrix = to_array(sphere_prev),
        .vertex_buffer = sphere_gpu.vb,
        .index_buffer = sphere_gpu.ib,
        .index_count = sphere_gpu.index_count,
        .material = {.base_color_factor = {0.8f, 0.7f, 0.6f, 1.0f}, .metallic_factor = 0.0f, .roughness_factor = 0.5f},
    });
    draws.push_back({
        .model_matrix = to_array(ground_mat),
        .prev_model_matrix = to_array(ground_mat),
        .vertex_buffer = cube_gpu.vb,
        .index_buffer = cube_gpu.ib,
        .index_count = cube_gpu.index_count,
        .material = {.base_color_factor = {0.75f, 0.75f, 0.75f, 1.0f}, .metallic_factor = 0.0f, .roughness_factor = 0.8f},
    });

    const yr::render::PbrCameraData camera = make_test_camera(kWidth, kHeight);
    yr::render::PbrLightData lights{};
    lights.sun.color = {1.0f, 1.0f, 1.0f};
    lights.sun.intensity_lux = 120000.0f;
    lights.sun.cast_shadows = true;
    // Shine from upper-left so sphere casts a visible shadow onto the right-side ground
    lights.sun_direction = {0.70f, -0.70f, 0.0f};

    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;

    yr::render::CsmCascadeData csm{};
    cmd.begin();
    auto ibl_res = pbr.bake_ibl(device, cmd, "sunset");
    REQUIRE(ibl_res.has_value());
    REQUIRE(pbr.render_shadow_cascades(device, cmd, camera, lights, draws, csm).has_value());
    REQUIRE(pbr.render_gbuffer(device, cmd, camera, draws, bundle.targets).has_value());
    REQUIRE(pbr.render_gtao(device, cmd, camera, bundle.targets.depth, bundle.targets.normal, bundle.targets.gtao).has_value());
    REQUIRE(pbr.render_deferred_lighting(
                device, cmd, camera, lights, bundle.targets, *ibl_res, csm, bundle.hdr_lit)
                .has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());
    device.wait_idle();

    auto vel_rb = device.readback_texture(bundle.targets.velocity);
    auto hdr_shadowed_rb = device.readback_texture(bundle.hdr_lit);
    REQUIRE(vel_rb.has_value());
    REQUIRE(hdr_shadowed_rb.has_value());

    // Moving sphere center should have positive horizontal screen-space velocity
    const auto center_vel = read_rg16f(*vel_rb, kWidth, kWidth / 2u, kHeight / 2u);
    REQUIRE(std::isfinite(center_vel[0]));
    REQUIRE(center_vel[0] > 0.02f);

    // Re-render deferred lighting with cast_shadows = false and verify CSM shadows darken the ground
    lights.sun.cast_shadows = false;
    cmd.begin();
    REQUIRE(pbr.render_deferred_lighting(
                device, cmd, camera, lights, bundle.targets, *ibl_res, csm, bundle.hdr_lit)
                .has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());
    device.wait_idle();

    auto hdr_unshadowed_rb = device.readback_texture(bundle.hdr_lit);
    REQUIRE(hdr_unshadowed_rb.has_value());

    yr::u32 darkened_pixels = 0;
    for (yr::u32 y = kHeight / 2u; y < kHeight; ++y) {
        for (yr::u32 x = 0; x < kWidth; ++x) {
            const yr::f32 l_sh = luminance(read_rgba16f(*hdr_shadowed_rb, kWidth, x, y));
            const yr::f32 l_no = luminance(read_rgba16f(*hdr_unshadowed_rb, kWidth, x, y));
            if (l_no > 0.1f && l_sh < l_no * 0.65f) {
                ++darkened_pixels;
            }
        }
    }
    REQUIRE(darkened_pixels > 20u);

    device.destroy_texture(ibl_res->brdf_lut);
    device.destroy_texture(ibl_res->prefilter_cubemap);
    device.destroy_texture(ibl_res->irradiance_cubemap);
    device.destroy_texture(ibl_res->env_cubemap);
    cube_gpu.destroy(device);
    sphere_gpu.destroy(device);
    bundle.destroy(device);
    pbr.destroy(device);
    device.wait_idle();

    REQUIRE(device.validation_error_count() == 0);
}

TEST_CASE("PbrPipeline handles >2MiB paged UBO growth in one submission and small far_plane CSM",
          "[pbr][arena][csm]") {
    auto dev_ret = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
        .enable_gpu_timestamps = true,
    });
    if (!dev_ret) {
        SKIP("No headless Vulkan device available: " << dev_ret.error().message);
    }
    auto& device = *dev_ret.value();

    constexpr yr::u32 kWidth = 32;
    constexpr yr::u32 kHeight = 32;

    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 128, .ibl_env_size = 32}).has_value());

    const auto cube_mesh = yr::asset::create_procedural_cube(1.0f);
    auto cube_gpu = yr::pbr_test::upload_mesh(device, cube_mesh);
    auto bundle = yr::pbr_test::GbufferTargetBundle::create(device, kWidth, kHeight);

    auto camera = yr::pbr_test::make_test_camera(kWidth, kHeight);
    camera.far_plane = 50.0f; // Triggers CSM split synthesis / clamp with default > 50 splits

    const yr::render::PbrLightData lights{
        .sun = {.intensity_lux = 80000.0f, .cast_shadows = true},
        .sun_direction = {0.4f, -0.8f, 0.3f},
    };

    // 2200 draw items x (4 CSM cascades + 1 G-Buffer pass) = 11000 UBO slices (~2.7 MiB > 2 MiB)
    std::vector<yr::render::PbrDrawItem> draws;
    draws.resize(2200u,
                 yr::render::PbrDrawItem{
                     .vertex_buffer = cube_gpu.vb,
                     .index_buffer = cube_gpu.ib,
                     .index_count = cube_gpu.index_count,
                 });

    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;

    yr::render::CsmCascadeData csm{};
    cmd.begin();
    REQUIRE(pbr.render_shadow_cascades(device, cmd, camera, lights, draws, csm).has_value());
    REQUIRE(pbr.render_gbuffer(device, cmd, camera, draws, bundle.targets).has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());
    device.wait_idle();

    for (yr::u32 c = 0; c < csm.cascade_count; ++c) {
        REQUIRE(csm.split_depths[c] <= camera.far_plane + 1e-4f);
        if (c > 0u) {
            REQUIRE(csm.split_depths[c] > csm.split_depths[c - 1u]);
        }
    }

    cube_gpu.destroy(device);
    bundle.destroy(device);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}

TEST_CASE("PbrPipeline alpha-masked casters cut their CSM shadow like the G-Buffer cuts the surface",
          "[pbr][csm][alpha][vulkan]") {
    auto dev_ret = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
    });
    REQUIRE(dev_ret.has_value());
    auto& device = **dev_ret;

    constexpr yr::u32 kWidth = 96;
    constexpr yr::u32 kHeight = 96;
    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 512,
                                    .ibl_env_size = 32,
                                    .enable_gtao = false,
                                    .enable_csm = true})
                .has_value());
    GbufferTargetBundle bundle =
        GbufferTargetBundle::create(device, kWidth, kHeight, yr::rhi::Format::RGBA16_FLOAT);
    const auto cube_asset = yr::asset::create_procedural_cube(1.0f);
    UploadedMesh cube_gpu = upload_mesh(device, cube_asset);

    // 1x1 albedo texture whose alpha is the only thing the mask looks at.
    auto make_alpha_tex = [&](yr::u8 alpha) {
        auto tex = device.create_texture({.format = yr::rhi::Format::RGBA8_UNORM,
                                          .debug_name = "mask_test_albedo"});
        REQUIRE(tex.has_value());
        const std::array<yr::u8, 4> texel = {255, 255, 255, alpha};
        REQUIRE(device.upload_texture(*tex, texel).has_value());
        return *tex;
    };

    const yr::Mat4 caster_mat = glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 1.2f, 0.0f)) *
                                glm::scale(yr::Mat4(1.0f), yr::Vec3(1.2f));
    const yr::Mat4 ground_mat = glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, -0.1f, 0.0f)) *
                                glm::scale(yr::Mat4(1.0f), yr::Vec3(12.0f, 0.2f, 12.0f));

    yr::render::PbrCameraData camera = make_test_camera(kWidth, kHeight);
    yr::render::PbrLightData lights{};
    lights.sun.intensity_lux = 120000.0f;
    lights.sun.cast_shadows = true;
    lights.sun_direction = {0.70f, -0.70f, 0.0f};

    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;
    cmd.begin();
    auto ibl = pbr.bake_ibl(device, cmd, "sunset");
    REQUIRE(ibl.has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());

    // Counts ground pixels that are shadowed when the caster's texel alpha is `alpha`.
    auto shadowed_ground_pixels = [&](yr::u8 alpha) -> yr::u32 {
        const yr::rhi::TextureHandle tex = make_alpha_tex(alpha);
        std::vector<yr::render::PbrDrawItem> draws;
        draws.push_back({.model_matrix = to_array(caster_mat),
                         .prev_model_matrix = to_array(caster_mat),
                         .vertex_buffer = cube_gpu.vb,
                         .index_buffer = cube_gpu.ib,
                         .index_count = cube_gpu.index_count,
                         .material = {.base_color_factor = {0.8f, 0.7f, 0.6f, 1.0f},
                                      .albedo_tex = tex,
                                      .alpha_cutoff = 0.5f}});
        draws.push_back({.model_matrix = to_array(ground_mat),
                         .prev_model_matrix = to_array(ground_mat),
                         .vertex_buffer = cube_gpu.vb,
                         .index_buffer = cube_gpu.ib,
                         .index_count = cube_gpu.index_count,
                         .material = {.base_color_factor = {0.75f, 0.75f, 0.75f, 1.0f}}});

        yr::render::CsmCascadeData csm{};
        auto c = device.create_command_list();
        REQUIRE(c.has_value());
        auto& list = **c;
        list.begin();
        REQUIRE(pbr.render_shadow_cascades(device, list, camera, lights, draws, csm).has_value());
        REQUIRE(pbr.render_gbuffer(device, list, camera, draws, bundle.targets).has_value());
        REQUIRE(pbr.render_gtao(device, list, camera, bundle.targets.depth,
                                bundle.targets.normal, bundle.targets.gtao)
                    .has_value());
        REQUIRE(pbr.render_deferred_lighting(device, list, camera, lights, bundle.targets, *ibl,
                                             csm, bundle.hdr_lit)
                    .has_value());
        list.end();
        REQUIRE(device.submit(list).has_value());
        auto lit = device.readback_texture(bundle.hdr_lit);
        REQUIRE(lit.has_value());

        // Same frame without shadows as the reference for "darkened by shadow".
        lights.sun.cast_shadows = false;
        auto c2 = device.create_command_list();
        REQUIRE(c2.has_value());
        auto& list2 = **c2;
        list2.begin();
        REQUIRE(pbr.render_deferred_lighting(device, list2, camera, lights, bundle.targets, *ibl,
                                             csm, bundle.hdr_lit)
                    .has_value());
        list2.end();
        REQUIRE(device.submit(list2).has_value());
        auto unlit = device.readback_texture(bundle.hdr_lit);
        REQUIRE(unlit.has_value());
        lights.sun.cast_shadows = true;

        yr::u32 darkened = 0;
        for (yr::u32 y = kHeight / 2u; y < kHeight; ++y) {
            for (yr::u32 x = 0; x < kWidth; ++x) {
                const yr::f32 with = luminance(read_rgba16f(*lit, kWidth, x, y));
                const yr::f32 without = luminance(read_rgba16f(*unlit, kWidth, x, y));
                if (without > 0.1f && with < without * 0.65f) {
                    ++darkened;
                }
            }
        }
        device.destroy_texture(tex);
        return darkened;
    };

    const yr::u32 opaque_shadow = shadowed_ground_pixels(255); // alpha >= cutoff: solid caster
    const yr::u32 cut_shadow = shadowed_ground_pixels(0);      // alpha < cutoff: fully cut away
    CHECK(opaque_shadow > 20u);
    CHECK(cut_shadow < opaque_shadow / 4u);

    device.destroy_texture(ibl->brdf_lut);
    device.destroy_texture(ibl->prefilter_cubemap);
    device.destroy_texture(ibl->irradiance_cubemap);
    device.destroy_texture(ibl->env_cubemap);
    cube_gpu.destroy(device);
    bundle.destroy(device);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}
