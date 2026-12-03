#include "pbr_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <vector>

using namespace yr::pbr_test;

namespace {

constexpr yr::u32 kSize = 128;

[[nodiscard]] std::unique_ptr<yr::rhi::IRhiDevice> make_sync_validated_device() {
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

[[nodiscard]] yr::rhi::TextureHandle make_emissive_target(yr::rhi::IRhiDevice& device) {
    auto tex = device.create_texture({
        .width = kSize,
        .height = kSize,
        .format = yr::rhi::Format::RGBA16_FLOAT,
        .render_target = true,
        .debug_name = "test_gbuf_emissive",
    });
    REQUIRE(tex.has_value());
    return *tex;
}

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

struct Frame {
    std::vector<yr::u8> hdr;
    std::vector<yr::u8> albedo;
    [[nodiscard]] std::array<yr::f32, 4> at(yr::u32 x, yr::u32 y) const { return read_rgba16f(hdr, kSize, x, y); }
    [[nodiscard]] bool covered(yr::u32 x, yr::u32 y) const { return read_rgba8(albedo, kSize, x, y)[3] != 0u; }
};

// Full frame: G-Buffer (with the emissive MRT) -> deferred lighting -> transparent forward.
[[nodiscard]] Frame render_frame(yr::rhi::IRhiDevice& device,
                                 yr::render::PbrPipeline& pbr,
                                 const yr::render::IblResources& ibl,
                                 const std::vector<yr::render::PbrDrawItem>& draws,
                                 const yr::render::PbrLightData& lights,
                                 bool emissive_mrt = true) {
    GbufferTargetBundle bundle = GbufferTargetBundle::create(device, kSize, kSize);
    if (emissive_mrt) {
        bundle.targets.emissive = make_emissive_target(device);
    }
    const auto camera = make_test_camera(kSize, kSize);
    yr::render::CsmCascadeData csm{};

    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;
    cmd.begin();
    REQUIRE(pbr.render_gbuffer(device, cmd, camera, draws, bundle.targets).has_value());
    REQUIRE(pbr.render_deferred_lighting(device, cmd, camera, lights, bundle.targets, ibl, csm, bundle.hdr_lit)
                .has_value());
    REQUIRE(pbr.render_transparent(device, cmd, camera, lights, draws, ibl, bundle.targets.depth, bundle.hdr_lit)
                .has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());
    device.wait_idle();

    auto hdr = device.readback_texture(bundle.hdr_lit);
    auto albedo = device.readback_texture(bundle.targets.albedo);
    REQUIRE(hdr.has_value());
    REQUIRE(albedo.has_value());
    if (bundle.targets.emissive.is_valid()) {
        device.destroy_texture(bundle.targets.emissive);
    }
    bundle.destroy(device);
    return Frame{.hdr = std::move(*hdr), .albedo = std::move(*albedo)};
}

[[nodiscard]] yr::u32 count_non_finite(const Frame& f) {
    yr::u32 bad = 0;
    for (yr::u32 y = 0; y < kSize; ++y) {
        for (yr::u32 x = 0; x < kSize; ++x) {
            const auto c = f.at(x, y);
            for (yr::f32 v : c) {
                bad += std::isfinite(v) ? 0u : 1u;
            }
        }
    }
    return bad;
}

void destroy_ibl(yr::rhi::IRhiDevice& device, const yr::render::IblResources& ibl) {
    device.destroy_texture(ibl.brdf_lut);
    device.destroy_texture(ibl.prefilter_cubemap);
    device.destroy_texture(ibl.irradiance_cubemap);
    device.destroy_texture(ibl.env_cubemap);
}

} // namespace

TEST_CASE("Full-color HDR emissive MRT keeps a cyan neon far above 1.0 in hdr_lit",
          "[pbr][emissive][vulkan]") {
    auto device_ptr = make_sync_validated_device();
    auto& device = *device_ptr;
    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 256, .ibl_env_size = 64,
                                    .enable_gtao = false, .enable_csm = false})
                .has_value());
    UploadedMesh sphere = upload_mesh(device, yr::asset::create_procedural_uv_sphere(0.85f, 32, 48));

    // Dark surface, cyan HDR neon: albedo x scalar strength could never exceed 0.1 here.
    const yr::render::PbrMaterialData neon{
        .base_color_factor = {0.1f, 0.1f, 0.1f, 1.0f},
        .metallic_factor = 0.0f,
        .roughness_factor = 0.8f,
        .emissive_factor = {0.0f, 5.0f, 10.0f},
    };
    const std::vector<yr::render::PbrDrawItem> draws{
        make_draw(sphere, glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.7f, 0.0f)), neon)};
    yr::render::PbrLightData lights{};
    lights.sun.intensity_lux = 0.0f;
    lights.sun.cast_shadows = false;

    const Frame hdr_mrt = render_frame(device, pbr, {}, draws, lights, true);
    const Frame legacy = render_frame(device, pbr, {}, draws, lights, false);
    REQUIRE(hdr_mrt.covered(kSize / 2, kSize / 2));
    const auto c = hdr_mrt.at(kSize / 2, kSize / 2);
    const auto old = legacy.at(kSize / 2, kSize / 2);
    UNSCOPED_INFO("HDR MRT rgb " << c[0] << ", " << c[1] << ", " << c[2] << " | legacy rgb " << old[0] << ", "
                                 << old[1] << ", " << old[2]);
    CHECK(c[1] > 4.0f);
    CHECK(c[2] > 9.0f);
    CHECK(c[0] < 1.0f);
    // Without the MRT the deferred pass falls back to albedo x saturated scalar.
    CHECK(old[2] < 1.0f);
    CHECK(count_non_finite(hdr_mrt) == 0u);
    CHECK(count_non_finite(legacy) == 0u);

    sphere.destroy(device);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}

TEST_CASE("Transparent forward pass refracts, Fresnel-reflects and highlights a glass sphere",
          "[pbr][transparent][vulkan]") {
    auto device_ptr = make_sync_validated_device();
    auto& device = *device_ptr;
    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 256, .ibl_env_size = 64,
                                    .enable_gtao = false, .enable_csm = false})
                .has_value());
    yr::render::IblResources ibl{};
    {
        auto cmd_ret = device.create_command_list();
        REQUIRE(cmd_ret.has_value());
        (*cmd_ret)->begin();
        auto baked = pbr.bake_ibl(device, **cmd_ret, "procedural_studio");
        REQUIRE(baked.has_value());
        ibl = *baked;
        (*cmd_ret)->end();
        REQUIRE(device.submit(**cmd_ret).has_value());
    }

    UploadedMesh cube = upload_mesh(device, yr::asset::create_procedural_cube(1.0f));
    UploadedMesh sphere = upload_mesh(device, yr::asset::create_procedural_uv_sphere(0.6f, 48, 64));

    // Bright emissive wall behind the sphere: red on the left half, blue on the right half.
    auto wall = [&](yr::f32 center_x, const std::array<yr::f32, 3>& color, yr::f32 strength) {
        const yr::Mat4 model = glm::scale(glm::translate(yr::Mat4(1.0f), yr::Vec3(center_x, 0.7f, -1.5f)),
                                          yr::Vec3(3.0f, 6.0f, 0.2f));
        return make_draw(cube, model,
                         {.base_color_factor = {color[0], color[1], color[2], 1.0f},
                          .metallic_factor = 0.0f,
                          .roughness_factor = 1.0f,
                          .emissive_factor = {color[0] * strength, color[1] * strength, color[2] * strength}});
    };
    const auto red_wall = wall(-1.5f, {1.0f, 0.05f, 0.05f}, 4.0f);
    const auto blue_wall = wall(1.5f, {0.05f, 0.05f, 1.0f}, 4.0f);
    auto glass = [&](yr::f32 ior) {
        return make_draw(sphere, glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.7f, 0.0f)),
                         {.base_color_factor = {1.0f, 1.0f, 1.0f, 1.0f},
                          .metallic_factor = 0.0f,
                          .roughness_factor = 0.15f,
                          .transmission = 0.95f,
                          .ior = ior});
    };
    REQUIRE(glass(1.5f).material.is_transparent());
    REQUIRE_FALSE(red_wall.material.is_transparent());

    yr::render::PbrLightData lights{};
    lights.sun.intensity_lux = 90000.0f;
    lights.sun.cast_shadows = false;
    lights.sun_direction = {-0.3f, -0.6f, -0.7f}; // sun behind the camera, upper right

    const Frame background = render_frame(device, pbr, ibl, {red_wall, blue_wall}, lights);
    const Frame glass_15 = render_frame(device, pbr, ibl, {red_wall, blue_wall, glass(1.5f)}, lights);
    const Frame glass_10 = render_frame(device, pbr, ibl, {red_wall, blue_wall, glass(1.0f)}, lights);
    // Sphere silhouette: the same sphere drawn opaque.
    yr::render::PbrDrawItem opaque_sphere = glass(1.5f);
    opaque_sphere.material.transmission = 0.0f;
    const Frame mask = render_frame(device, pbr, ibl, {opaque_sphere}, lights);

    CHECK(count_non_finite(background) == 0u);
    CHECK(count_non_finite(glass_15) == 0u);
    CHECK(count_non_finite(glass_10) == 0u);

    yr::u32 sphere_pixels = 0;
    yr::u32 refraction_swaps = 0;
    yr::u32 transmitted = 0;
    yr::u32 gbuffer_identical = 0;
    yr::f32 max_highlight = 0.0f;
    for (yr::u32 y = 0; y < kSize; ++y) {
        for (yr::u32 x = 0; x < kSize; ++x) {
            if (!mask.covered(x, y)) {
                continue;
            }
            ++sphere_pixels;
            const auto g15 = glass_15.at(x, y);
            const auto g10 = glass_10.at(x, y);
            const auto bg = background.at(x, y);
            // (a) Background shows through with its own dominant color (straight view, ior 1.0) ...
            if ((g10[0] > g10[2]) == (bg[0] > bg[2]) && luminance(g10) > 0.5f * luminance(bg)) {
                ++transmitted;
            }
            // ... and ior 1.5 bends rays across the red/blue seam.
            if ((g15[0] > g15[2]) != (g10[0] > g10[2])) {
                ++refraction_swaps;
            }
            // (b) Sun GGX highlight on top of the transmitted background.
            max_highlight = (std::max)(max_highlight, luminance(g15) - luminance(bg));
            // (c) The glass is not in the opaque G-Buffer.
            if (read_rgba8(glass_15.albedo, kSize, x, y) == read_rgba8(background.albedo, kSize, x, y)) {
                ++gbuffer_identical;
            }
        }
    }
    UNSCOPED_INFO("sphere px " << sphere_pixels << ", transmitted " << transmitted << ", refraction swaps "
                               << refraction_swaps << ", max highlight " << max_highlight);
    CHECK(transmitted > sphere_pixels * 9u / 10u);
    CHECK(refraction_swaps > 5u); // ior 1.0 vs 1.0 would be exactly 0
    CHECK(max_highlight > 1.5f); // seam swaps alone change luminance by < 0.6
    CHECK(gbuffer_identical == sphere_pixels);

    // Fresnel: in front of a uniform bright wall, grazing rim pixels transmit less than the center.
    const auto white_left = wall(-1.5f, {1.0f, 1.0f, 1.0f}, 20.0f);
    const auto white_right = wall(1.5f, {1.0f, 1.0f, 1.0f}, 20.0f);
    lights.sun.intensity_lux = 0.0f;
    const Frame white_bg = render_frame(device, pbr, ibl, {white_left, white_right}, lights);
    const Frame white_glass = render_frame(device, pbr, ibl, {white_left, white_right, glass(1.5f)}, lights);
    CHECK(count_non_finite(white_glass) == 0u);
    // Along the sphere's center row: darkest pixel = most grazing angle = strongest Fresnel.
    const yr::u32 cy = kSize / 2;
    yr::u32 min_x = kSize;
    yr::u32 max_x = 0;
    yr::f32 rim = 1e30f;
    for (yr::u32 x = 0; x < kSize; ++x) {
        if (mask.covered(x, cy)) {
            min_x = (std::min)(min_x, x);
            max_x = (std::max)(max_x, x);
            rim = (std::min)(rim, luminance(white_glass.at(x, cy)));
        }
    }
    REQUIRE(max_x > min_x + 20u);
    const yr::u32 cx = (min_x + max_x) / 2u;
    const yr::f32 bg_lum = luminance(white_bg.at(cx, cy));
    const yr::f32 center = luminance(white_glass.at(cx, cy));
    UNSCOPED_INFO("white wall " << bg_lum << ", glass center " << center << ", glass rim " << rim);
    CHECK(center > 0.8f * bg_lum);
    CHECK(center < 1.1f * bg_lum);
    CHECK(rim < 0.9f * center);

    sphere.destroy(device);
    cube.destroy(device);
    destroy_ibl(device, ibl);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}

TEST_CASE("Opaque-only frames skip the transparent pass entirely", "[pbr][transparent][vulkan]") {
    auto device_ptr = make_sync_validated_device();
    auto& device = *device_ptr;
    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 256, .ibl_env_size = 64,
                                    .enable_gtao = false, .enable_csm = false})
                .has_value());
    UploadedMesh sphere = upload_mesh(device, yr::asset::create_procedural_uv_sphere(0.85f, 16, 24));
    const std::vector<yr::render::PbrDrawItem> draws{
        make_draw(sphere, yr::Mat4(1.0f), {.base_color_factor = {0.8f, 0.8f, 0.8f, 1.0f}})};
    const auto camera = make_test_camera(kSize, kSize);

    // Nothing transparent: returns before touching its inputs, so even invalid targets succeed
    // and no command is recorded.
    auto cmd_ret = device.create_command_list();
    REQUIRE(cmd_ret.has_value());
    auto& cmd = **cmd_ret;
    cmd.begin();
    CHECK(pbr.render_transparent(device, cmd, camera, {}, draws, {}, {}, {}).has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());

    // A transparent draw with invalid targets is rejected instead of crashing.
    auto glass = draws;
    glass[0].material.transmission = 1.0f;
    auto cmd2 = device.create_command_list();
    REQUIRE(cmd2.has_value());
    (*cmd2)->begin();
    CHECK_FALSE(pbr.render_transparent(device, **cmd2, camera, {}, glass, {}, {}, {}).has_value());
    (*cmd2)->end();
    REQUIRE(device.submit(**cmd2).has_value());

    sphere.destroy(device);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}

TEST_CASE("Transparent pass survives A -> B -> A resizes with frames in flight",
          "[pbr][transparent][resize][vulkan]") {
    auto device_ptr = make_sync_validated_device();
    auto& device = *device_ptr;
    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 256, .ibl_env_size = 64,
                                    .enable_gtao = false, .enable_csm = false})
                .has_value());
    UploadedMesh cube = upload_mesh(device, yr::asset::create_procedural_cube(1.0f));
    UploadedMesh sphere = upload_mesh(device, yr::asset::create_procedural_uv_sphere(0.6f, 24, 32));
    const yr::Mat4 wall_model = glm::scale(glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.7f, -1.5f)),
                                           yr::Vec3(6.0f, 6.0f, 0.2f));
    const std::vector<yr::render::PbrDrawItem> draws{
        make_draw(cube, wall_model,
                  {.base_color_factor = {1.0f, 0.05f, 0.05f, 1.0f},
                   .metallic_factor = 0.0f,
                   .emissive_factor = {4.0f, 0.2f, 0.2f}}),
        make_draw(sphere, glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.7f, 0.0f)),
                  {.base_color_factor = {1.0f, 1.0f, 1.0f, 1.0f},
                   .metallic_factor = 0.0f,
                   .roughness_factor = 0.15f,
                   .transmission = 0.95f}),
    };
    yr::render::PbrLightData lights{};
    lights.sun.cast_shadows = false;

    struct Target {
        yr::u32 size = 0;
        GbufferTargetBundle bundle{};
        yr::rhi::TextureHandle emissive{};
    };
    std::array<Target, 2> targets{{{.size = 128u}, {.size = 96u}}};
    for (auto& t : targets) {
        t.bundle = GbufferTargetBundle::create(device, t.size, t.size);
        auto tex = device.create_texture({.width = t.size, .height = t.size,
                                          .format = yr::rhi::Format::RGBA16_FLOAT, .render_target = true,
                                          .debug_name = "test_resize_emissive"});
        REQUIRE(tex.has_value());
        t.emissive = *tex;
        t.bundle.targets.emissive = t.emissive;
    }

    // A, B, A, B, A: every frame changes size, so each recreates the scene color copy while the
    // previous frame (which used the old copy) is still in flight.
    std::vector<std::unique_ptr<yr::rhi::IRhiCommandList>> lists;
    yr::u64 prev_submission = 0;
    for (yr::u32 frame = 0; frame < 5u; ++frame) {
        Target& t = targets[frame % 2u];
        auto camera = make_test_camera(t.size, t.size);
        camera.frame_index = frame;
        yr::render::CsmCascadeData csm{};
        auto cmd_ret = device.create_command_list();
        REQUIRE(cmd_ret.has_value());
        auto& cmd = **cmd_ret;
        cmd.begin();
        REQUIRE(pbr.render_gbuffer(device, cmd, camera, draws, t.bundle.targets).has_value());
        REQUIRE(pbr.render_deferred_lighting(device, cmd, camera, lights, t.bundle.targets, {}, csm,
                                             t.bundle.hdr_lit)
                    .has_value());
        REQUIRE(pbr.render_transparent(device, cmd, camera, lights, draws, {}, t.bundle.targets.depth,
                                       t.bundle.hdr_lit)
                    .has_value());
        cmd.end();
        REQUIRE(device.submit_async(cmd).has_value());
        lists.push_back(std::move(*cmd_ret));
        // Runtime pacing: at most two frames in flight.
        if (prev_submission != 0u) {
            device.wait_for_submission(prev_submission);
        }
        prev_submission = device.last_submission_id();
    }
    device.wait_idle();

    for (auto& t : targets) {
        auto hdr = device.readback_texture(t.bundle.hdr_lit);
        REQUIRE(hdr.has_value());
        yr::u32 non_finite = 0;
        for (yr::u32 y = 0; y < t.size; ++y) {
            for (yr::u32 x = 0; x < t.size; ++x) {
                const auto c = read_rgba16f(*hdr, t.size, x, y);
                non_finite += std::isfinite(c[0] + c[1] + c[2] + c[3]) ? 0u : 1u;
            }
        }
        // Sphere center: the red wall refracted through the glass.
        const auto center = read_rgba16f(*hdr, t.size, t.size / 2u, t.size / 2u);
        INFO("size " << t.size << " center rgb " << center[0] << ", " << center[1] << ", " << center[2]);
        CHECK(non_finite == 0u);
        CHECK(center[0] > 2.0f);
        CHECK(center[0] > 4.0f * center[2]);
    }

    lists.clear();
    for (auto& t : targets) {
        device.destroy_texture(t.emissive);
        t.bundle.destroy(device);
    }
    sphere.destroy(device);
    cube.destroy(device);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}

TEST_CASE("Transparent water honours max_refraction_path, shoreline foam and normal scroll",
          "[pbr][transparent][water][vulkan]") {
    auto device_ptr = make_sync_validated_device();
    auto& device = *device_ptr;
    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 256, .ibl_env_size = 64,
                                    .enable_gtao = false, .enable_csm = false})
                .has_value());
    UploadedMesh cube = upload_mesh(device, yr::asset::create_procedural_cube(1.0f));
    UploadedMesh sphere = upload_mesh(device, yr::asset::create_procedural_uv_sphere(0.6f, 48, 64));

    // Dim seabed wall behind a water sphere: the water thickness over it is small (shallow).
    const auto floor_draw = make_draw(
        cube, glm::scale(glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.7f, -0.8f)), yr::Vec3(6.0f, 6.0f, 0.2f)),
        {.base_color_factor = {0.2f, 0.3f, 0.2f, 1.0f}, .metallic_factor = 0.0f, .roughness_factor = 1.0f});
    auto water = [&](yr::f32 max_path, yr::f32 foam, yr::f32 scroll) {
        yr::render::PbrMaterialData m{.base_color_factor = {0.2f, 0.5f, 0.8f, 1.0f},
                                      .metallic_factor = 0.0f,
                                      .roughness_factor = 0.1f,
                                      .transmission = 0.9f,
                                      .ior = 1.33f,
                                      .absorption_distance = 6.0f};
        m.max_refraction_path = max_path;
        m.water_foam_depth = foam;
        m.water_normal_scroll_speed = scroll;
        return make_draw(sphere, glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 0.7f, 0.0f)), m);
    };
    yr::render::PbrLightData lights{};
    lights.sun.intensity_lux = 90000.0f;
    lights.sun.cast_shadows = false;
    lights.sun_direction = {-0.3f, -0.6f, -0.7f};

    const Frame base = render_frame(device, pbr, {}, {floor_draw, water(1.0f, 0.0f, 0.0f)}, lights);
    const Frame deep = render_frame(device, pbr, {}, {floor_draw, water(20.0f, 0.0f, 0.0f)}, lights);
    const Frame foam = render_frame(device, pbr, {}, {floor_draw, water(20.0f, 3.0f, 1.0f)}, lights);
    CHECK(count_non_finite(base) == 0u);
    CHECK(count_non_finite(deep) == 0u);
    CHECK(count_non_finite(foam) == 0u);

    yr::f64 base_sum = 0.0;
    yr::f64 deep_sum = 0.0;
    yr::f64 foam_sum = 0.0;
    for (yr::u32 y = 0; y < kSize; ++y) {
        for (yr::u32 x = 0; x < kSize; ++x) {
            base_sum += luminance(base.at(x, y));
            deep_sum += luminance(deep.at(x, y));
            foam_sum += luminance(foam.at(x, y));
        }
    }
    UNSCOPED_INFO("base " << base_sum << " deep " << deep_sum << " foam " << foam_sum);
    // A longer absorption path darkens the water; shallow foam (white, lit) brightens it again.
    CHECK(deep_sum < base_sum);
    CHECK(foam_sum > deep_sum);

    sphere.destroy(device);
    cube.destroy(device);
    pbr.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}
