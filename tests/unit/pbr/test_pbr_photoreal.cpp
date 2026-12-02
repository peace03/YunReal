#include "pbr_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <memory>
#include <vector>

using namespace yr::pbr_test;

namespace {

[[nodiscard]] std::unique_ptr<yr::rhi::IRhiDevice> make_sync_validated_device() {
    // Synchronization validation reports SYNC-HAZARD-* as validation errors; the layer reads this
    // at instance creation, so it must be set before the device exists.
#ifdef _WIN32
    _putenv_s("VK_KHRONOS_VALIDATION_VALIDATE_SYNC", "true");
#else
    setenv("VK_KHRONOS_VALIDATION_VALIDATE_SYNC", "true", 1);
#endif
    auto dev = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
    });
    REQUIRE(dev.has_value());
    return std::move(*dev);
}

struct LumStats {
    yr::f32 mean = 0.0f;
    yr::u32 pixels = 0;
};

// Renders one sphere lit only by the baked IBL (no sun, no point lights, no AO) and returns the
// mean HDR luminance over its pixels.
[[nodiscard]] LumStats render_ibl_only_sphere(yr::rhi::IRhiDevice& device,
                                              yr::render::PbrPipeline& pbr,
                                              const UploadedMesh& sphere,
                                              const yr::render::PbrMaterialData& material) {
    constexpr yr::u32 kSize = 96;
    GbufferTargetBundle bundle = GbufferTargetBundle::create(device, kSize, kSize);
    const yr::Mat4 model = glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.85f, 0.0f));
    std::vector<yr::render::PbrDrawItem> draws{{
        .model_matrix = to_array(model),
        .prev_model_matrix = to_array(model),
        .vertex_buffer = sphere.vb,
        .index_buffer = sphere.ib,
        .index_count = sphere.index_count,
        .material = material,
    }};
    const auto camera = make_test_camera(kSize, kSize);
    yr::render::PbrLightData lights{};
    lights.sun.intensity_lux = 0.0f;
    lights.sun.cast_shadows = false;

    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;
    yr::render::CsmCascadeData csm{};
    cmd.begin();
    auto ibl = pbr.bake_ibl(device, cmd, "procedural_studio");
    REQUIRE(ibl.has_value());
    REQUIRE(pbr.render_gbuffer(device, cmd, camera, draws, bundle.targets).has_value());
    REQUIRE(pbr.render_deferred_lighting(device, cmd, camera, lights, bundle.targets, *ibl, csm,
                                         bundle.hdr_lit)
                .has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());
    device.wait_idle();

    auto albedo_rb = device.readback_texture(bundle.targets.albedo);
    auto hdr_rb = device.readback_texture(bundle.hdr_lit);
    REQUIRE(albedo_rb.has_value());
    REQUIRE(hdr_rb.has_value());
    LumStats stats{};
    yr::f32 sum = 0.0f;
    for (yr::u32 y = 0; y < kSize; ++y) {
        for (yr::u32 x = 0; x < kSize; ++x) {
            const auto hdr = read_rgba16f(*hdr_rb, kSize, x, y);
            REQUIRE(std::isfinite(luminance(hdr)));
            if (read_rgba8(*albedo_rb, kSize, x, y)[3] != 0u) {
                sum += luminance(hdr);
                ++stats.pixels;
            }
        }
    }
    stats.mean = stats.pixels > 0u ? sum / static_cast<yr::f32>(stats.pixels) : 0.0f;

    device.destroy_texture(ibl->brdf_lut);
    device.destroy_texture(ibl->prefilter_cubemap);
    device.destroy_texture(ibl->irradiance_cubemap);
    device.destroy_texture(ibl->env_cubemap);
    bundle.destroy(device);
    return stats;
}

} // namespace

TEST_CASE("IBL prefilter cubemap bakes at >= 256px even from a small env cubemap",
          "[pbr][ibl][vulkan]") {
    REQUIRE(yr::render::PbrPipelineDesc{}.ibl_env_size == 512u);
    REQUIRE(yr::render::PbrPipelineDesc{}.shadow_map_resolution == 2048u);

    auto device_ptr = make_sync_validated_device();
    auto& device = *device_ptr;
    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 256, .ibl_env_size = 32}).has_value());

    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    (*cmd_ret)->begin();
    auto ibl = pbr.bake_ibl(device, **cmd_ret, "procedural_day");
    REQUIRE(ibl.has_value());
    (*cmd_ret)->end();
    REQUIRE(device.submit(**cmd_ret).has_value());
    device.wait_idle();

    const yr::UVec2 prefilter = device.texture_extent(ibl->prefilter_cubemap);
    REQUIRE(prefilter.x >= 256u);
    REQUIRE(prefilter.y >= 256u);

    device.destroy_texture(ibl->brdf_lut);
    device.destroy_texture(ibl->prefilter_cubemap);
    device.destroy_texture(ibl->irradiance_cubemap);
    device.destroy_texture(ibl->env_cubemap);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}

TEST_CASE("Multiple-scattering IBL keeps a rough white metal as bright as a white diffuser",
          "[pbr][ibl][energy][vulkan]") {
    auto device_ptr = make_sync_validated_device();
    auto& device = *device_ptr;
    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 256,
                                    .ibl_env_size = 64,
                                    .enable_gtao = false,
                                    .enable_csm = false})
                .has_value());
    UploadedMesh sphere = upload_mesh(device, yr::asset::create_procedural_uv_sphere(0.85f, 32, 48));

    // Furnace-style check: with F0 = 1 a multi-scatter rough metal reflects all incident light, as
    // a white diffuser does. Single-scatter GGX alone loses ~30-40% at roughness 1.
    const LumStats metal = render_ibl_only_sphere(
        device, pbr, sphere,
        {.base_color_factor = {1.0f, 1.0f, 1.0f, 1.0f}, .metallic_factor = 1.0f, .roughness_factor = 1.0f});
    const LumStats diffuser = render_ibl_only_sphere(
        device, pbr, sphere,
        {.base_color_factor = {1.0f, 1.0f, 1.0f, 1.0f}, .metallic_factor = 0.0f, .roughness_factor = 1.0f});
    UNSCOPED_INFO("rough metal mean lum " << metal.mean << ", white diffuser mean lum " << diffuser.mean);

    REQUIRE(metal.pixels > 1000u);
    REQUIRE(diffuser.pixels == metal.pixels);
    REQUIRE(diffuser.mean > 0.05f);
    REQUIRE(metal.mean / diffuser.mean > 0.85f);
    REQUIRE(metal.mean / diffuser.mean < 1.2f);

    sphere.destroy(device);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}

TEST_CASE("PCSS, contact shadows and multi-bounce AO stay finite and validation-clean over frames",
          "[pbr][csm][pcss][gtao][vulkan]") {
    auto device_ptr = make_sync_validated_device();
    auto& device = *device_ptr;
    constexpr yr::u32 kSize = 128;
    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 1024,
                                    .ibl_env_size = 64,
                                    .enable_gtao = true,
                                    .enable_csm = true})
                .has_value());
    GbufferTargetBundle bundle = GbufferTargetBundle::create(device, kSize, kSize);
    UploadedMesh sphere = upload_mesh(device, yr::asset::create_procedural_uv_sphere(0.85f, 24, 32));
    UploadedMesh cube = upload_mesh(device, yr::asset::create_procedural_cube(1.0f));

    const yr::Mat4 sphere_model = glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.85f, 0.0f));
    const yr::Mat4 ground_model = glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, -0.1f, 0.0f)) *
                                  glm::scale(yr::Mat4(1.0f), yr::Vec3(10.0f, 0.2f, 10.0f));
    std::vector<yr::render::PbrDrawItem> draws{
        {.model_matrix = to_array(sphere_model),
         .prev_model_matrix = to_array(sphere_model),
         .vertex_buffer = sphere.vb,
         .index_buffer = sphere.ib,
         .index_count = sphere.index_count,
         .material = {.base_color_factor = {0.9f, 0.4f, 0.2f, 1.0f},
                      .metallic_factor = 1.0f,
                      .roughness_factor = 1.0f}},
        {.model_matrix = to_array(ground_model),
         .prev_model_matrix = to_array(ground_model),
         .vertex_buffer = cube.vb,
         .index_buffer = cube.ib,
         .index_count = cube.index_count,
         .material = {.base_color_factor = {0.6f, 0.6f, 0.6f, 1.0f},
                      .metallic_factor = 0.0f,
                      .roughness_factor = 0.8f}},
    };
    yr::render::PbrLightData lights{};
    lights.sun.intensity_lux = 100000.0f;
    lights.sun.cast_shadows = true;
    lights.sun_direction = {0.45f, -0.80f, -0.38f};

    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;
    cmd.begin();
    auto ibl = pbr.bake_ibl(device, cmd, "procedural_day");
    REQUIRE(ibl.has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());
    device.wait_idle();

    for (yr::u32 frame = 0; frame < 3u; ++frame) {
        auto camera = make_test_camera(kSize, kSize);
        camera.frame_index = frame;
        camera.gtao_radius = 0.8f + 0.2f * static_cast<yr::f32>(frame);
        camera.gtao_intensity = 1.5f;
        yr::render::CsmCascadeData csm{};
        cmd.begin();
        REQUIRE(pbr.render_shadow_cascades(device, cmd, camera, lights, draws, csm).has_value());
        REQUIRE(pbr.render_gbuffer(device, cmd, camera, draws, bundle.targets).has_value());
        REQUIRE(pbr.render_gtao(device, cmd, camera, bundle.targets.depth, bundle.targets.normal,
                                bundle.targets.gtao)
                    .has_value());
        REQUIRE(pbr.render_deferred_lighting(device, cmd, camera, lights, bundle.targets, *ibl, csm,
                                             bundle.hdr_lit)
                    .has_value());
        cmd.end();
        REQUIRE(device.submit(cmd).has_value());
        device.wait_idle();

        auto hdr_rb = device.readback_texture(bundle.hdr_lit);
        auto albedo_rb = device.readback_texture(bundle.targets.albedo);
        REQUIRE(hdr_rb.has_value());
        REQUIRE(albedo_rb.has_value());
        yr::f32 min_ground = 1e9f;
        yr::f32 max_ground = 0.0f;
        for (yr::u32 y = 0; y < kSize; ++y) {
            for (yr::u32 x = 0; x < kSize; ++x) {
                const auto hdr = read_rgba16f(*hdr_rb, kSize, x, y);
                for (yr::u32 c = 0; c < 3u; ++c) {
                    REQUIRE(std::isfinite(hdr[c]));
                    REQUIRE(hdr[c] >= 0.0f);
                }
                const auto alb = read_rgba8(*albedo_rb, kSize, x, y);
                if (alb[3] != 0u && alb[0] == alb[2]) { // grey ground
                    min_ground = (std::min)(min_ground, luminance(hdr));
                    max_ground = (std::max)(max_ground, luminance(hdr));
                }
            }
        }
        // The sphere's shadow must still darken the sun-lit ground.
        REQUIRE(max_ground > min_ground * 2.0f);
    }

    device.destroy_texture(ibl->brdf_lut);
    device.destroy_texture(ibl->prefilter_cubemap);
    device.destroy_texture(ibl->irradiance_cubemap);
    device.destroy_texture(ibl->env_cubemap);
    cube.destroy(device);
    sphere.destroy(device);
    bundle.destroy(device);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}
