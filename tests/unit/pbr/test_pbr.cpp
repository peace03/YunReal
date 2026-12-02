#include "pbr_test_helpers.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/shader_compiler.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

using namespace yr::pbr_test;

TEST_CASE("All PBR Slang shaders compile cleanly to SPIR-V", "[pbr][slang]") {
    const auto shader_dir = locate_pbr_shaders();
    REQUIRE_FALSE(shader_dir.empty());
    const auto common_dir = shader_dir.parent_path() / "common";

    auto compiler_res = yr::asset::create_slang_compiler();
    REQUIRE(compiler_res.has_value());
    auto& compiler = **compiler_res;

    struct ShaderEntry {
        const char* file;
        const char* entry;
    };
    const std::array<ShaderEntry, 17> entries = {{
        {"ibl_env.slang", "vs_main"},
        {"ibl_env.slang", "fs_main"},
        {"ibl_irradiance.slang", "vs_main"},
        {"ibl_irradiance.slang", "fs_main"},
        {"ibl_prefilter.slang", "vs_main"},
        {"ibl_prefilter.slang", "fs_main"},
        {"ibl_brdf_lut.slang", "cs_main"},
        {"shadow_csm.slang", "vs_main"},
        {"shadow_csm.slang", "fs_main"},
        {"gbuffer.slang", "vs_main"},
        {"gbuffer.slang", "fs_main"},
        {"gbuffer.slang", "fs_main_legacy"},
        {"transparent_forward.slang", "vs_main"},
        {"transparent_forward.slang", "fs_main"},
        {"gtao.slang", "cs_main"},
        {"deferred_lighting.slang", "vs_main"},
        {"deferred_lighting.slang", "fs_main"},
    }};

    for (const auto& item : entries) {
        const auto full_path = (shader_dir / item.file).string();
        auto res = compiler.compile({
            .source_path = full_path,
            .entry_point = item.entry,
            .target = yr::asset::ShaderTarget::SpirV,
            .include_dirs = {shader_dir.string(), common_dir.string()},
            .debug_info = true,
        });
        INFO("Compiling " << item.file << " (" << item.entry << ")");
        if (!res) {
            FAIL("Slang compile failed: " << res.error().message << " | " << res.error().detail);
        }
        REQUIRE_FALSE(res->bytecode.empty());
    }
}

TEST_CASE("PbrPipeline initialize, IBL bake BRDF LUT readback, and zero validation errors",
          "[pbr][ibl][vulkan]") {
    auto dev_ret = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
        .enable_gpu_timestamps = true,
    });
    REQUIRE(dev_ret.has_value());
    auto& device = **dev_ret;

    yr::render::PbrPipeline pbr;
    auto init_res = pbr.initialize(device, {
        .shadow_map_resolution = 512,
        .ibl_env_size = 64,
        .enable_gtao = true,
        .enable_csm = true,
    });
    REQUIRE(init_res.has_value());

    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;

    cmd.begin();
    auto ibl_res = pbr.bake_ibl(device, cmd, "daylight");
    REQUIRE(ibl_res.has_value());
    cmd.end();

    REQUIRE(device.submit(cmd).has_value());
    device.wait_idle();

    const auto& ibl = *ibl_res;
    REQUIRE(ibl.env_cubemap.is_valid());
    REQUIRE(ibl.irradiance_cubemap.is_valid());
    REQUIRE(ibl.prefilter_cubemap.is_valid());
    REQUIRE(ibl.brdf_lut.is_valid());

    auto brdf_bytes = device.readback_texture(ibl.brdf_lut);
    REQUIRE(brdf_bytes.has_value());
    constexpr yr::u32 kBrdfSize = 128;
    REQUIRE(brdf_bytes->size() == static_cast<size_t>(kBrdfSize) * kBrdfSize * 4u);

    yr::f32 sum_scale = 0.0f;
    yr::f32 sum_bias = 0.0f;
    for (yr::u32 y = 0; y < kBrdfSize; ++y) {
        for (yr::u32 x = 0; x < kBrdfSize; ++x) {
            const auto rg = read_rg16f(*brdf_bytes, kBrdfSize, x, y);
            REQUIRE(std::isfinite(rg[0]));
            REQUIRE(std::isfinite(rg[1]));
            REQUIRE(rg[0] >= 0.0f);
            REQUIRE(rg[0] <= 1.05f);
            REQUIRE(rg[1] >= 0.0f);
            REQUIRE(rg[1] <= 1.05f);
            sum_scale += rg[0];
            sum_bias += rg[1];
        }
    }

    const auto normal_smooth = read_rg16f(*brdf_bytes, kBrdfSize, kBrdfSize - 4u, 4u);
    const auto grazing_smooth = read_rg16f(*brdf_bytes, kBrdfSize, 4u, 4u);
    REQUIRE(normal_smooth[0] > 0.75f);
    REQUIRE(normal_smooth[1] < 0.1f);
    REQUIRE(grazing_smooth[1] > normal_smooth[1]);
    REQUIRE(sum_scale > 100.0f);
    REQUIRE(sum_bias > 10.0f);

    device.destroy_texture(ibl.brdf_lut);
    device.destroy_texture(ibl.prefilter_cubemap);
    device.destroy_texture(ibl.irradiance_cubemap);
    device.destroy_texture(ibl.env_cubemap);
    pbr.destroy(device);
    device.wait_idle();

    REQUIRE(device.validation_error_count() == 0);
}

TEST_CASE("Full Deferred PBR pipeline (CSM -> G-Buffer -> GTAO -> Deferred Lighting) renders physically valid pixels",
          "[pbr][deferred][vulkan]") {
    auto dev_ret = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
        .enable_gpu_timestamps = true,
    });
    REQUIRE(dev_ret.has_value());
    auto& device = **dev_ret;

    constexpr yr::u32 kWidth = 128;
    constexpr yr::u32 kHeight = 128;

    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {
        .shadow_map_resolution = 512,
        .ibl_env_size = 64,
        .enable_gtao = true,
        .enable_csm = true,
    }).has_value());

    GbufferTargetBundle bundle = GbufferTargetBundle::create(device, kWidth, kHeight);

    const yr::asset::MeshAsset sphere_asset = yr::asset::create_procedural_uv_sphere(0.85f, 24, 32);
    const yr::asset::MeshAsset cube_asset = yr::asset::create_procedural_cube(1.0f);
    UploadedMesh sphere_gpu = upload_mesh(device, sphere_asset);
    UploadedMesh cube_gpu = upload_mesh(device, cube_asset);

    const yr::Mat4 sphere_model = glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.85f, 0.0f));
    const yr::Mat4 ground_model =
        glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, -0.1f, 0.0f)) *
        glm::scale(yr::Mat4(1.0f), yr::Vec3(10.0f, 0.2f, 10.0f));

    std::vector<yr::render::PbrDrawItem> draws;
    draws.push_back({
        .model_matrix = to_array(sphere_model),
        .prev_model_matrix = to_array(sphere_model),
        .vertex_buffer = sphere_gpu.vb,
        .index_buffer = sphere_gpu.ib,
        .index_count = sphere_gpu.index_count,
        .material = {
            .base_color_factor = {0.88f, 0.36f, 0.22f, 1.0f},
            .metallic_factor = 0.1f,
            .roughness_factor = 0.35f,
        },
    });
    draws.push_back({
        .model_matrix = to_array(ground_model),
        .prev_model_matrix = to_array(ground_model),
        .vertex_buffer = cube_gpu.vb,
        .index_buffer = cube_gpu.ib,
        .index_count = cube_gpu.index_count,
        .material = {
            .base_color_factor = {0.55f, 0.55f, 0.55f, 1.0f},
            .metallic_factor = 0.0f,
            .roughness_factor = 0.75f,
        },
    });

    const yr::render::PbrCameraData camera = make_test_camera(kWidth, kHeight);
    yr::render::PbrLightData lights{};
    lights.sun.color = {1.0f, 0.96f, 0.90f};
    lights.sun.intensity_lux = 120000.0f;
    lights.sun.cast_shadows = true;
    lights.sun_direction = {0.45f, -0.80f, -0.38f};
    lights.point_lights.push_back({.color = {0.3f, 0.6f, 1.0f}, .intensity_lumens = 1200.0f, .radius = 8.0f});
    lights.point_light_positions.push_back({-1.6f, 1.5f, 1.8f});

    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;

    yr::render::CsmCascadeData csm{};
    cmd.begin();
    auto ibl_res = pbr.bake_ibl(device, cmd, "daylight");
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

    auto albedo_rb = device.readback_texture(bundle.targets.albedo);
    auto normal_rb = device.readback_texture(bundle.targets.normal);
    auto gtao_rb = device.readback_texture(bundle.targets.gtao);
    auto hdr_rb = device.readback_texture(bundle.hdr_lit);
    REQUIRE(albedo_rb.has_value());
    REQUIRE(normal_rb.has_value());
    REQUIRE(gtao_rb.has_value());
    REQUIRE(hdr_rb.has_value());

    const auto sky_albedo = read_rgba8(*albedo_rb, kWidth, 4u, 4u);
    REQUIRE(sky_albedo[3] == 0u);
    const auto center_albedo = read_rgba8(*albedo_rb, kWidth, kWidth / 2u, kHeight / 2u);
    REQUIRE(center_albedo[3] == 255u);
    REQUIRE(center_albedo[0] > 180u);
    REQUIRE(center_albedo[0] > center_albedo[2]);

    const auto sky_normal = read_rgba16f(*normal_rb, kWidth, 4u, 4u);
    REQUIRE(sky_normal[3] == Catch::Approx(0.0f).margin(0.01f));
    const auto center_normal = read_rgba16f(*normal_rb, kWidth, kWidth / 2u, kHeight / 2u);
    const yr::f32 n_len = std::sqrt(
        center_normal[0] * center_normal[0] +
        center_normal[1] * center_normal[1] +
        center_normal[2] * center_normal[2]);
    REQUIRE(center_normal[3] == Catch::Approx(1.0f).margin(0.02f));
    REQUIRE(n_len == Catch::Approx(1.0f).margin(0.05f));
    REQUIRE(center_normal[2] > 0.5f);

    yr::f32 min_ao = 1.0f;
    for (yr::u32 y = 0; y < kHeight; ++y) {
        for (yr::u32 x = 0; x < kWidth; ++x) {
            yr::u16 raw = 0;
            std::memcpy(&raw, gtao_rb->data() + (static_cast<size_t>(y) * kWidth + x) * 2u, 2u);
            const yr::f32 ao = half_to_float(raw);
            REQUIRE(std::isfinite(ao));
            REQUIRE(ao >= 0.0f);
            REQUIRE(ao <= 1.05f);
            min_ao = (std::min)(min_ao, ao);
        }
    }
    REQUIRE(min_ao < 0.98f);

    yr::f32 max_sphere_lum = 0.0f;
    yr::f32 min_sphere_lum = 1e9f;
    yr::u32 sphere_pixels = 0;
    yr::f32 bg_lum_sum = 0.0f;
    yr::u32 bg_pixels = 0;

    for (yr::u32 y = 0; y < kHeight; ++y) {
        for (yr::u32 x = 0; x < kWidth; ++x) {
            const auto hdr = read_rgba16f(*hdr_rb, kWidth, x, y);
            REQUIRE(std::isfinite(hdr[0]));
            REQUIRE(std::isfinite(hdr[1]));
            REQUIRE(std::isfinite(hdr[2]));
            REQUIRE(hdr[0] >= 0.0f);
            REQUIRE(hdr[1] >= 0.0f);
            REQUIRE(hdr[2] >= 0.0f);

            const yr::f32 lum = luminance(hdr);
            const auto alb = read_rgba8(*albedo_rb, kWidth, x, y);
            if (alb[3] == 0u) {
                bg_lum_sum += lum;
                ++bg_pixels;
            } else if (alb[0] > 180u && alb[0] > alb[2] + 50u) {
                max_sphere_lum = (std::max)(max_sphere_lum, lum);
                min_sphere_lum = (std::min)(min_sphere_lum, lum);
                ++sphere_pixels;
            }
        }
    }

    REQUIRE(sphere_pixels > 500u);
    REQUIRE(bg_pixels > 500u);
    const yr::f32 avg_bg_lum = bg_lum_sum / static_cast<yr::f32>(bg_pixels);
    REQUIRE(max_sphere_lum > 0.35f);
    REQUIRE(max_sphere_lum > avg_bg_lum * 2.0f);
    REQUIRE(max_sphere_lum > min_sphere_lum * 2.0f);

    yr::render::RenderGraph graph;
    auto rdg_res = pbr.register_with_rdg(graph, camera, lights, draws);
    REQUIRE(rdg_res.has_value());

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
