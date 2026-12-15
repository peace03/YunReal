// Glass reflection controls of the transparent forward pass: PbrMaterialData::ssr_reflection
// (screen-space reflection of the opaque scene) and env_reflection (environment specular scale).
#include "pbr_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

using namespace yr::pbr_test;

namespace {

constexpr yr::u32 kSize = 128;

[[nodiscard]] yr::render::PbrDrawItem make_draw(const UploadedMesh& mesh,
                                                const yr::Mat4& model,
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

// G-Buffer (with the emissive MRT) -> deferred lighting -> transparent forward; returns hdr_lit.
[[nodiscard]] std::vector<yr::u8> render_hdr(yr::rhi::IRhiDevice& device,
                                             yr::render::PbrPipeline& pbr,
                                             const std::vector<yr::render::PbrDrawItem>& draws,
                                             const yr::render::PbrLightData& lights) {
    GbufferTargetBundle bundle = GbufferTargetBundle::create(device, kSize, kSize);
    auto emissive = device.create_texture({.width = kSize, .height = kSize, .format = yr::rhi::Format::RGBA16_FLOAT,
                                           .render_target = true, .debug_name = "glass_refl_emissive"});
    REQUIRE(emissive.has_value());
    bundle.targets.emissive = *emissive;
    const auto camera = make_test_camera(kSize, kSize);
    yr::render::CsmCascadeData csm{};
    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;
    cmd.begin();
    REQUIRE(pbr.render_gbuffer(device, cmd, camera, draws, bundle.targets).has_value());
    REQUIRE(pbr.render_deferred_lighting(device, cmd, camera, lights, bundle.targets, {}, csm, bundle.hdr_lit)
                .has_value());
    REQUIRE(pbr.render_transparent(device, cmd, camera, lights, draws, {}, bundle.targets.depth, bundle.hdr_lit)
                .has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());
    device.wait_idle();
    auto hdr = device.readback_texture(bundle.hdr_lit);
    REQUIRE(hdr.has_value());
    device.destroy_texture(bundle.targets.emissive);
    bundle.destroy(device);
    return std::move(*hdr);
}

[[nodiscard]] yr::f64 mean_luma(const std::vector<yr::u8>& hdr, yr::u32 x0, yr::u32 y0, yr::u32 x1, yr::u32 y1) {
    yr::f64 sum = 0.0;
    yr::u32 n = 0;
    for (yr::u32 y = y0; y <= y1; ++y) {
        for (yr::u32 x = x0; x <= x1; ++x) {
            sum += luminance(read_rgba16f(hdr, kSize, x, y));
            ++n;
        }
    }
    return sum / static_cast<yr::f64>(n);
}

} // namespace

TEST_CASE("Glass ssr_reflection mirrors on-screen geometry and env_reflection scales the sky",
          "[pbr][transparent][glass][vulkan]") {
    auto dev = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
    });
    if (!dev) {
        WARN("Skipping glass reflection test: headless Vulkan device failed: " << dev.error().message);
        return;
    }
    auto& device = **dev;
    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 256, .ibl_env_size = 64,
                                    .enable_gtao = false, .enable_csm = false})
                .has_value());
    UploadedMesh cube = upload_mesh(device, yr::asset::create_procedural_cube(1.0f));

    // A bright emissive block standing on a horizontal glass floor (camera at y 1.35, z 4).
    const auto block = make_draw(
        cube, glm::scale(glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.6f, -1.0f)), yr::Vec3(0.6f)),
        {.base_color_factor = {0.1f, 0.1f, 0.1f, 1.0f}, .emissive_factor = {30.0f, 30.0f, 30.0f}});
    auto glass = [&](yr::f32 ssr, yr::f32 env) {
        yr::render::PbrMaterialData m{.base_color_factor = {0.9f, 0.9f, 0.9f, 1.0f},
                                      .metallic_factor = 0.0f,
                                      .roughness_factor = 0.05f,
                                      .transmission = 1.0f,
                                      .ior = 1.5f,
                                      .absorption_distance = 1.0f};
        m.ssr_reflection = ssr;
        m.env_reflection = env;
        return make_draw(cube, glm::scale(yr::Mat4(1.0f), yr::Vec3(4.0f, 0.02f, 4.0f)), m);
    };
    yr::render::PbrLightData lights{};
    lights.sun.intensity_lux = 20000.0f;
    lights.sun.cast_shadows = false;
    lights.sun_direction = {0.6f, -0.5f, 0.6f}; // sun behind the camera: no glint toward it

    const auto plain = render_hdr(device, pbr, {block, glass(0.0f, 1.0f)}, lights);
    const auto mirrored = render_hdr(device, pbr, {block, glass(1.0f, 1.0f)}, lights);
    const auto occluded = render_hdr(device, pbr, {block, glass(0.0f, 0.0f)}, lights);

    // The block's mirror image lands on the floor below it, around screen row 95.
    const yr::f64 refl_plain = mean_luma(plain, 60, 90, 68, 100);
    const yr::f64 refl_ssr = mean_luma(mirrored, 60, 90, 68, 100);
    // A floor patch away from the block reflects only the environment.
    const yr::f64 side_plain = mean_luma(plain, 8, 110, 20, 120);
    const yr::f64 side_ssr = mean_luma(mirrored, 8, 110, 20, 120);
    const yr::f64 side_occluded = mean_luma(occluded, 8, 110, 20, 120);
    UNSCOPED_INFO("reflection plain " << refl_plain << " ssr " << refl_ssr << "; side plain " << side_plain
                                      << " ssr " << side_ssr << " occluded " << side_occluded);
    CHECK(std::isfinite(refl_ssr));
    CHECK(refl_ssr > refl_plain * 1.5 + 0.05);       // the emissive block shows in the glass
    CHECK(std::abs(side_ssr - side_plain) < side_plain * 0.25 + 1e-3); // misses keep the environment
    CHECK(side_occluded < side_plain);                // env_reflection 0 removes the sky mirror

    cube.destroy(device);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}
