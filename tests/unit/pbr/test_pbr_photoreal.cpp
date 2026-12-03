#include "pbr_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <utility>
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

namespace {

/// Unit quad in the XY plane facing +Z (CCW seen from +Z), UV (0,0)-(1,1).
[[nodiscard]] yr::asset::MeshAsset make_facing_quad() {
    yr::asset::MeshAsset quad;
    quad.name = "test_quad";
    const std::array<std::array<yr::f32, 2>, 4> corners = {{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}};
    for (const auto& c : corners) {
        quad.vertices.push_back({.position = {c[0], c[1], 0.0f},
                                 .normal = {0.0f, 0.0f, 1.0f},
                                 .tangent = {1.0f, 0.0f, 0.0f, 1.0f},
                                 .uv0 = {c[0] * 0.5f + 0.5f, 0.5f - c[1] * 0.5f}});
    }
    quad.indices = {0, 1, 2, 0, 2, 3};
    return quad;
}

struct QuadFrame {
    std::vector<yr::u8> albedo;
    std::vector<yr::u8> normal;
    std::vector<yr::u8> rm;
    std::vector<yr::u8> hdr;
};

constexpr yr::u32 kQuadSize = 64;

[[nodiscard]] QuadFrame render_quad(yr::rhi::IRhiDevice& device,
                                    yr::render::PbrPipeline& pbr,
                                    const UploadedMesh& quad,
                                    const yr::Mat4& model,
                                    const yr::render::PbrMaterialData& material,
                                    const yr::render::PbrLightData& lights) {
    GbufferTargetBundle bundle = GbufferTargetBundle::create(device, kQuadSize, kQuadSize);
    const std::vector<yr::render::PbrDrawItem> draws{{
        .model_matrix = to_array(model),
        .prev_model_matrix = to_array(model),
        .vertex_buffer = quad.vb,
        .index_buffer = quad.ib,
        .index_count = quad.index_count,
        .material = material,
    }};
    const auto camera = make_test_camera(kQuadSize, kQuadSize);
    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;
    yr::render::CsmCascadeData csm{};
    cmd.begin();
    auto ibl = pbr.bake_ibl(device, cmd, "procedural_day");
    REQUIRE(ibl.has_value());
    REQUIRE(pbr.render_gbuffer(device, cmd, camera, draws, bundle.targets).has_value());
    REQUIRE(pbr.render_deferred_lighting(device, cmd, camera, lights, bundle.targets, *ibl, csm,
                                         bundle.hdr_lit)
                .has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());
    device.wait_idle();

    auto rb = [&](yr::rhi::TextureHandle t) {
        auto r = device.readback_texture(t);
        REQUIRE(r.has_value());
        return std::move(*r);
    };
    QuadFrame frame{.albedo = rb(bundle.targets.albedo),
                    .normal = rb(bundle.targets.normal),
                    .rm = rb(bundle.targets.roughness_metallic),
                    .hdr = rb(bundle.hdr_lit)};
    device.destroy_texture(ibl->brdf_lut);
    device.destroy_texture(ibl->prefilter_cubemap);
    device.destroy_texture(ibl->irradiance_cubemap);
    device.destroy_texture(ibl->env_cubemap);
    bundle.destroy(device);
    return frame;
}

[[nodiscard]] yr::render::PbrLightData sun_only(std::array<yr::f32, 3> travel_dir) {
    yr::render::PbrLightData lights{};
    lights.sun.intensity_lux = 100000.0f;
    lights.sun.cast_shadows = false;
    lights.sun_direction = travel_dir;
    return lights;
}

void init_quad_pipeline(yr::rhi::IRhiDevice& device, yr::render::PbrPipeline& pbr) {
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 256,
                                    .ibl_env_size = 32,
                                    .enable_gtao = false,
                                    .enable_csm = false})
                .has_value());
}

} // namespace

TEST_CASE("Double-sided back faces flip their normal; single-sided back faces are culled",
          "[pbr][foliage][vulkan]") {
    auto device_ptr = make_sync_validated_device();
    auto& device = *device_ptr;
    yr::render::PbrPipeline pbr;
    init_quad_pipeline(device, pbr);
    UploadedMesh quad = upload_mesh(device, make_facing_quad());
    const auto lights = sun_only({0.3f, -0.8f, -0.5f});
    const yr::Mat4 at = glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.7f, 0.0f));
    const yr::Mat4 turned =
        at * glm::rotate(yr::Mat4(1.0f), glm::pi<yr::f32>(), yr::Vec3(0.0f, 1.0f, 0.0f));
    const yr::Mat4 mirrored = at * glm::scale(yr::Mat4(1.0f), yr::Vec3(-1.0f, 1.0f, 1.0f));
    constexpr yr::u32 c = kQuadSize / 2u;

    const yr::render::PbrMaterialData two_sided{.base_color_factor = {0.6f, 0.6f, 0.6f, 1.0f},
                                                .metallic_factor = 0.0f};
    yr::render::PbrMaterialData one_sided = two_sided;
    one_sided.double_sided = false;

    // Front face, mirrored (negative determinant) front face, and a double-sided back face all
    // land in the G-Buffer with a camera-facing (+Z) normal.
    const std::array<std::pair<yr::Mat4, yr::render::PbrMaterialData>, 3> visible = {{
        {at, one_sided}, {mirrored, one_sided}, {turned, two_sided}}};
    for (const auto& [model, material] : visible) {
        const QuadFrame f = render_quad(device, pbr, quad, model, material, lights);
        REQUIRE(read_rgba8(f.albedo, kQuadSize, c, c)[3] == 255u);
        CHECK(read_rgba16f(f.normal, kQuadSize, c, c)[2] > 0.9f);
        CHECK(read_rgba8(f.rm, kQuadSize, c, c)[3] == 255u); // translucency 0 keeps a = 1.0
    }
    const QuadFrame culled = render_quad(device, pbr, quad, turned, one_sided, lights);
    CHECK(read_rgba8(culled.albedo, kQuadSize, c, c)[3] == 0u);

    // Normal map tilted toward tangent +X: the back face mirrors the front's final normal, so
    // both sides face the camera and keep a consistent (non-zero) tilt from one TBN frame.
    auto tilt_tex = device.create_texture({.format = yr::rhi::Format::RGBA8_UNORM,
                                           .debug_name = "tilted_normal"});
    REQUIRE(tilt_tex.has_value());
    const std::array<yr::u8, 4> tilt_texel = {217, 128, 237, 255};
    REQUIRE(device.upload_texture(*tilt_tex, tilt_texel).has_value());
    yr::render::PbrMaterialData mapped = two_sided;
    mapped.normal_tex = *tilt_tex;
    const auto front_n = read_rgba16f(render_quad(device, pbr, quad, at, mapped, lights).normal,
                                      kQuadSize, c, c);
    const auto back_n = read_rgba16f(render_quad(device, pbr, quad, turned, mapped, lights).normal,
                                     kQuadSize, c, c);
    CHECK(front_n[2] > 0.6f);
    CHECK(back_n[2] > 0.6f);
    CHECK(std::abs(front_n[0]) > 0.2f);
    CHECK(std::abs(std::abs(back_n[0]) - std::abs(front_n[0])) < 0.05f);
    device.destroy_texture(*tilt_tex);

    quad.destroy(device);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}

TEST_CASE("Shade side keeps ambient luminance when authored normals contradict the winding",
          "[pbr][foliage][vulkan]") {
    // ECR-11: lathe trunks wound clockwise (normals outward) rendered their far wall, nearly black.
    auto device_ptr = make_sync_validated_device();
    auto& device = *device_ptr;
    yr::render::PbrPipeline pbr;
    init_quad_pipeline(device, pbr);
    auto inverted_mesh = make_facing_quad();
    inverted_mesh.indices = {0, 2, 1, 0, 3, 2};
    UploadedMesh quad = upload_mesh(device, make_facing_quad());
    UploadedMesh inverted = upload_mesh(device, inverted_mesh);
    const auto back_light = sun_only({0.0f, -0.25f, 0.97f}); // camera sees the shade side
    const yr::Mat4 at = glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.7f, 0.0f));
    constexpr yr::u32 c = kQuadSize / 2u;

    yr::render::PbrMaterialData material{.base_color_factor = {0.6f, 0.6f, 0.6f, 1.0f},
                                         .metallic_factor = 0.0f};
    material.double_sided = false;
    const QuadFrame good = render_quad(device, pbr, quad, at, material, back_light);
    const yr::f32 floor = 0.9f * luminance(read_rgba16f(good.hdr, kQuadSize, c, c));
    REQUIRE(floor > 0.0f);

    material.trust_winding = false;
    // Mirrored (negative determinant) instances must keep the authored normal too.
    const yr::Mat4 mirrored = at * glm::scale(yr::Mat4(1.0f), yr::Vec3(-1.0f, 1.0f, 1.0f));
    for (const auto& [model, double_sided] :
         {std::pair{at, false}, std::pair{at, true}, std::pair{mirrored, false}}) {
        material.double_sided = double_sided;
        const QuadFrame f = render_quad(device, pbr, inverted, model, material, back_light);
        REQUIRE(read_rgba8(f.albedo, kQuadSize, c, c)[3] == 255u);   // not culled
        CHECK(read_rgba16f(f.normal, kQuadSize, c, c)[2] > 0.9f);   // authored normal kept
        CHECK(luminance(read_rgba16f(f.hdr, kQuadSize, c, c)) >= floor);
    }

    quad.destroy(device);
    inverted.destroy(device);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}

TEST_CASE("Translucent foliage transmits sun light from behind", "[pbr][foliage][vulkan]") {
    auto device_ptr = make_sync_validated_device();
    auto& device = *device_ptr;
    yr::render::PbrPipeline pbr;
    init_quad_pipeline(device, pbr);
    UploadedMesh quad = upload_mesh(device, make_facing_quad());
    const yr::Mat4 at = glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.7f, 0.0f));
    const auto back_light = sun_only({0.0f, -0.25f, 0.97f}); // sun behind the quad
    constexpr yr::u32 c = kQuadSize / 2u;

    yr::render::PbrMaterialData leaf{.base_color_factor = {0.3f, 0.6f, 0.2f, 1.0f},
                                     .metallic_factor = 0.0f,
                                     .roughness_factor = 0.7f};
    const QuadFrame opaque = render_quad(device, pbr, quad, at, leaf, back_light);
    leaf.translucency = 0.8f;
    const QuadFrame lit = render_quad(device, pbr, quad, at, leaf, back_light);

    CHECK(static_cast<int>(read_rgba8(lit.rm, kQuadSize, c, c)[3]) == 51); // 1 - 0.8
    const yr::f32 lum_opaque = luminance(read_rgba16f(opaque.hdr, kQuadSize, c, c));
    const yr::f32 lum_lit = luminance(read_rgba16f(lit.hdr, kQuadSize, c, c));
    REQUIRE(std::isfinite(lum_lit));
    CHECK(lum_lit > lum_opaque * 2.0f);

    quad.destroy(device);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}

TEST_CASE("Detail tiling multiplies the detail map; triplanar only acts on steep slopes",
          "[pbr][terrain][vulkan]") {
    auto device_ptr = make_sync_validated_device();
    auto& device = *device_ptr;
    yr::render::PbrPipeline pbr;
    init_quad_pipeline(device, pbr);
    UploadedMesh quad = upload_mesh(device, make_facing_quad());
    const auto lights = sun_only({0.3f, -0.8f, -0.5f});
    auto make_tex = [&](yr::u32 w, yr::u32 h, const std::vector<yr::u8>& px) {
        auto tex = device.create_texture({.width = w,
                                          .height = h,
                                          .format = yr::rhi::Format::RGBA8_UNORM,
                                          .debug_name = "terrain_test_tex"});
        REQUIRE(tex.has_value());
        REQUIRE(device.upload_texture(*tex, px).has_value());
        return *tex;
    };
    const auto grey = make_tex(1, 1, {128, 128, 128, 255});
    const auto quads = make_tex(2, 2, {255, 0, 0, 255, 0, 255, 0, 255,
                                       0, 0, 255, 255, 255, 255, 255, 255});
    const yr::Mat4 wall = glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.7f, 0.0f));
    const yr::Mat4 floor =
        glm::rotate(yr::Mat4(1.0f), -glm::half_pi<yr::f32>(), yr::Vec3(1.0f, 0.0f, 0.0f)) *
        glm::scale(yr::Mat4(1.0f), yr::Vec3(3.0f)); // reaches the bottom rows of the view
    constexpr yr::u32 c = kQuadSize / 2u;

    // Detail layer: a mid-grey detail albedo halves the base colour at full strength.
    const yr::render::PbrMaterialData base{.base_color_factor = {0.8f, 0.8f, 0.8f, 1.0f},
                                           .metallic_factor = 0.0f};
    const QuadFrame plain = render_quad(device, pbr, quad, wall, base, lights);
    yr::render::PbrMaterialData detailed = base;
    detailed.detail_albedo_tex = grey;
    detailed.detail_strength = 1.0f;
    const QuadFrame with_detail = render_quad(device, pbr, quad, wall, detailed, lights);
    const int plain_r = read_rgba8(plain.albedo, kQuadSize, c, c)[0];
    const int detail_r = read_rgba8(with_detail.albedo, kQuadSize, c, c)[0];
    CHECK(std::abs(detail_r * 2 - plain_r) <= 4);

    // Triplanar: a vertical wall re-projects its albedo in world space, a flat floor does not.
    auto albedo_diff = [](const QuadFrame& a, const QuadFrame& b) {
        int diff = 0;
        for (std::size_t i = 0; i < a.albedo.size(); ++i) {
            diff += std::abs(static_cast<int>(a.albedo[i]) - static_cast<int>(b.albedo[i]));
        }
        return diff;
    };
    const yr::render::PbrMaterialData rock{.base_color_factor = {1.0f, 1.0f, 1.0f, 1.0f},
                                           .metallic_factor = 0.0f,
                                           .albedo_tex = quads};
    yr::render::PbrMaterialData rock_tri = rock;
    rock_tri.triplanar_strength = 1.0f;
    const QuadFrame wall_uv = render_quad(device, pbr, quad, wall, rock, lights);
    const QuadFrame wall_tri = render_quad(device, pbr, quad, wall, rock_tri, lights);
    CHECK(albedo_diff(wall_uv, wall_tri) > 1000);
    const QuadFrame floor_uv = render_quad(device, pbr, quad, floor, rock, lights);
    const QuadFrame floor_tri = render_quad(device, pbr, quad, floor, rock_tri, lights);
    REQUIRE(read_rgba8(floor_uv.albedo, kQuadSize, c, kQuadSize - 8u)[3] == 255u);
    CHECK(albedo_diff(floor_uv, floor_tri) == 0);
    for (yr::u32 y = 0; y < kQuadSize; ++y) {
        for (yr::u32 x = 0; x < kQuadSize; ++x) {
            REQUIRE(std::isfinite(luminance(read_rgba16f(wall_tri.hdr, kQuadSize, x, y))));
        }
    }

    device.destroy_texture(quads);
    device.destroy_texture(grey);
    quad.destroy(device);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}
