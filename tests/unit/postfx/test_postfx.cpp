#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/render/postfx_passes.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace {

std::array<yr::f32, 16> to_array(const yr::Mat4& m) {
    std::array<yr::f32, 16> out{};
    std::memcpy(out.data(), glm::value_ptr(m), sizeof(out));
    return out;
}

yr::render::PbrCameraData make_test_camera(yr::u32 width, yr::u32 height) {
    const yr::Vec3 eye(0.0f, 1.8f, 4.0f);
    const yr::Vec3 target(0.0f, 2.2f, 0.0f);
    const yr::Vec3 up(0.0f, 1.0f, 0.0f);
    const yr::Mat4 view = glm::lookAtRH(eye, target, up);
    const yr::Mat4 proj = glm::perspectiveRH_ZO(
        glm::radians(60.0f),
        static_cast<yr::f32>(width) / static_cast<yr::f32>(height),
        0.1f,
        500.0f);
    const yr::Mat4 vp = proj * view;

    yr::render::PbrCameraData cam{};
    cam.view = to_array(view);
    cam.proj = to_array(proj);
    cam.view_proj = to_array(vp);
    cam.prev_view_proj = cam.view_proj;
    cam.inv_view_proj = to_array(glm::inverse(vp));
    cam.position = {eye.x, eye.y, eye.z};
    cam.near_plane = 0.1f;
    cam.far_plane = 500.0f;
    cam.width = width;
    cam.height = height;
    return cam;
}

struct TestFrameTargets {
    yr::rhi::TextureHandle hdr_lit{};
    yr::rhi::TextureHandle depth{};
    yr::rhi::TextureHandle velocity{};
    yr::rhi::TextureHandle shadow_cascades{};
    yr::rhi::TextureHandle out_ldr_lit{};

    void destroy(yr::rhi::IRhiDevice& device) {
        if (hdr_lit.is_valid()) device.destroy_texture(hdr_lit);
        if (depth.is_valid()) device.destroy_texture(depth);
        if (velocity.is_valid()) device.destroy_texture(velocity);
        if (shadow_cascades.is_valid()) device.destroy_texture(shadow_cascades);
        if (out_ldr_lit.is_valid()) device.destroy_texture(out_ldr_lit);
        hdr_lit = {};
        depth = {};
        velocity = {};
        shadow_cascades = {};
        out_ldr_lit = {};
    }
};

TestFrameTargets create_targets(yr::rhi::IRhiDevice& device, yr::u32 width, yr::u32 height) {
    TestFrameTargets t{};
    auto hdr = device.create_texture({
        .width = width,
        .height = height,
        .format = yr::rhi::Format::RGBA16_FLOAT,
        .render_target = true,
        .uav = true,
        .debug_name = "TestPostFxHdr",
    });
    auto depth = device.create_texture({
        .width = width,
        .height = height,
        .format = yr::rhi::Format::D32_FLOAT,
        .render_target = true,
        .debug_name = "TestPostFxDepth",
    });
    auto vel = device.create_texture({
        .width = width,
        .height = height,
        .format = yr::rhi::Format::RG16_FLOAT,
        .render_target = true,
        .debug_name = "TestPostFxVelocity",
    });
    auto shadow = device.create_texture({
        .width = 32,
        .height = 32,
        .format = yr::rhi::Format::R32_FLOAT,
        .render_target = true,
        .debug_name = "TestPostFxShadowCascades",
        .array_size = 4,
    });
    auto ldr = device.create_texture({
        .width = width,
        .height = height,
        .format = yr::rhi::Format::RGBA8_UNORM,
        .render_target = true,
        .debug_name = "TestPostFxOutLdr",
    });
    REQUIRE(hdr.has_value());
    REQUIRE(depth.has_value());
    REQUIRE(vel.has_value());
    REQUIRE(shadow.has_value());
    REQUIRE(ldr.has_value());
    t.hdr_lit = *hdr;
    t.depth = *depth;
    t.velocity = *vel;
    t.shadow_cascades = *shadow;
    t.out_ldr_lit = *ldr;
    return t;
}

void clear_targets(yr::rhi::IRhiCommandList& cmd,
                   const TestFrameTargets& t,
                   yr::u32 width,
                   yr::u32 height) {
    cmd.begin_render_pass({
        .color_targets = {t.hdr_lit, t.velocity},
        .clear_colors = {
            yr::rhi::ClearColor{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = true},
            yr::rhi::ClearColor{.rgba = {0.0f, 0.0f, 0.0f, 0.0f}, .should_clear = true},
        },
        .depth_target = t.depth,
        .clear_depth = true,
        .depth_clear_value = 1.0f,
        .width = width,
        .height = height,
        .debug_name = "ClearPostFxInputs",
    });
    cmd.end_render_pass();

    for (yr::u32 slice = 0; slice < 4; ++slice) {
        cmd.begin_render_pass({
            .color_targets = {t.shadow_cascades},
            .clear_colors = {yr::rhi::ClearColor{.rgba = {1.0f, 1.0f, 1.0f, 1.0f}, .should_clear = true}},
            .width = 32,
            .height = 32,
            .debug_name = "ClearShadowSlice",
            .color_array_slice = slice,
        });
        cmd.end_render_pass();
    }
}

yr::f64 row_mean_luma(const std::vector<yr::u8>& rgba, yr::u32 width, yr::u32 row) {
    yr::f64 sum = 0.0;
    for (yr::u32 x = 0; x < width; ++x) {
        const size_t idx = (static_cast<size_t>(row) * width + x) * 4;
        sum += 0.2126 * rgba[idx] + 0.7152 * rgba[idx + 1] + 0.0722 * rgba[idx + 2];
    }
    return sum / static_cast<yr::f64>(width);
}

std::array<yr::f64, 3> row_mean_rgb(const std::vector<yr::u8>& rgba, yr::u32 width, yr::u32 row) {
    std::array<yr::f64, 3> sum{0.0, 0.0, 0.0};
    for (yr::u32 x = 0; x < width; ++x) {
        const size_t idx = (static_cast<size_t>(row) * width + x) * 4;
        sum[0] += rgba[idx + 0];
        sum[1] += rgba[idx + 1];
        sum[2] += rgba[idx + 2];
    }
    const yr::f64 inv = 1.0 / static_cast<yr::f64>(width);
    return {sum[0] * inv, sum[1] * inv, sum[2] * inv};
}

} // namespace

TEST_CASE("PostFxPipeline uninitialized contract guards", "[postfx][contract]") {
    yr::render::PostFxPipeline postfx;
    REQUIRE(!postfx.taa_output().is_valid());
    REQUIRE(!postfx.bloom_output().is_valid());
}

TEST_CASE("PostFxPipeline headless Vulkan full pipeline, TAA ping-pong, AgX, and resize",
          "[postfx][vulkan]") {
    auto dev_res = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
        .enable_gpu_timestamps = true,
    });
    if (!dev_res) {
        WARN("Skipping PostFxPipeline Vulkan test because headless Vulkan device failed: "
             << dev_res.error().message);
        return;
    }
    auto& device = *dev_res.value();

    constexpr yr::u32 kWidth = 128;
    constexpr yr::u32 kHeight = 72;

    yr::render::PostFxPipeline postfx;
    REQUIRE(!postfx.resize(device, kWidth, kHeight).has_value());
    REQUIRE(!postfx.initialize(device, 0, kHeight).has_value());

    auto init_res = postfx.initialize(device, kWidth, kHeight);
    REQUIRE(init_res.has_value());
    REQUIRE(postfx.taa_output().is_valid());
    REQUIRE(postfx.bloom_output().is_valid());

    auto targets = create_targets(device, kWidth, kHeight);

    yr::render::PostFxSettings settings{};
    settings.sun_direction = {0.35f, 0.65f, -0.67f};
    settings.sky.sun_intensity = 20.0f;
    settings.volume.volumetric_fog_enabled = true;
    settings.volume.fog_density = 0.015f;
    settings.volume.fog_anisotropy = 0.6f;
    settings.volume.taa_enabled = true;
    settings.volume.bloom_enabled = true;
    settings.volume.bloom_intensity = 0.08f;
    settings.volume.bloom_threshold = 1.0f;
    settings.volume.exposure_ev = 0.0f;

    yr::render::PostFxInputs inputs{};
    inputs.camera = make_test_camera(kWidth, kHeight);
    inputs.hdr_lit = targets.hdr_lit;
    inputs.depth = targets.depth;
    inputs.velocity = targets.velocity;
    inputs.shadow_cascades = targets.shadow_cascades;
    inputs.out_ldr_lit = targets.out_ldr_lit;

    auto cmd_res = device.create_command_list();
    REQUIRE(cmd_res.has_value());
    auto& cmd = *cmd_res.value();

    // Frame 0: execute each pass individually and verify TAA ping-pong + sky + AgX readback.
    cmd.begin();
    clear_targets(cmd, targets, kWidth, kHeight);
    REQUIRE(postfx.execute_sky(device, cmd, settings, inputs).has_value());
    REQUIRE(postfx.execute_volumetric_fog(device, cmd, settings, inputs).has_value());
    REQUIRE(postfx.execute_taa(device, cmd, settings, inputs).has_value());
    const yr::rhi::TextureHandle taa_frame0 = postfx.taa_output();
    REQUIRE(postfx.execute_bloom(device, cmd, settings, inputs).has_value());
    REQUIRE(postfx.execute_tonemap_agx(device, cmd, settings, inputs).has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());

    const auto ldr_frame0 = device.readback_texture(targets.out_ldr_lit);
    REQUIRE(ldr_frame0.has_value());
    REQUIRE(ldr_frame0->size() == static_cast<size_t>(kWidth) * kHeight * 4);

    // Verify alpha == 255 everywhere and physically plausible Rayleigh blue sky gradient.
    for (size_t i = 3; i < ldr_frame0->size(); i += 4) {
        REQUIRE((*ldr_frame0)[i] == 255);
    }
    const auto top_rgb = row_mean_rgb(*ldr_frame0, kWidth, 4);
    const auto mid_rgb = row_mean_rgb(*ldr_frame0, kWidth, kHeight / 2);
    const auto bot_rgb = row_mean_rgb(*ldr_frame0, kWidth, kHeight - 5);
    REQUIRE(top_rgb[2] > top_rgb[0]); // Blue channel dominates zenith Rayleigh scattering.
    REQUIRE(top_rgb[2] > 20.0);
    REQUIRE(std::abs(mid_rgb[2] - bot_rgb[2]) > 5.0); // Vertical sky/horizon gradient present.

    // Frame 1: run execute_all to test second TAA frame (history ping-pong) + full pipeline.
    settings.frame_index = 1;
    settings.time_seconds = 0.016f;
    cmd.begin();
    clear_targets(cmd, targets, kWidth, kHeight);
    REQUIRE(postfx.execute_all(device, cmd, settings, inputs).has_value());
    const yr::rhi::TextureHandle taa_frame1 = postfx.taa_output();
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());
    REQUIRE(taa_frame1.is_valid());
    REQUIRE(taa_frame1 != taa_frame0);

    const auto ldr_frame1 = device.readback_texture(targets.out_ldr_lit);
    REQUIRE(ldr_frame1.has_value());
    // Static scene across two TAA frames should stay visually consistent (low FLIP error).
    const yr::asset::ImageRgba8 img0{.width = kWidth, .height = kHeight, .pixels = *ldr_frame0};
    const yr::asset::ImageRgba8 img1{.width = kWidth, .height = kHeight, .pixels = *ldr_frame1};
    auto temporal_diff = yr::ai_bridge::compare_images_rgba8(img1, img0, 0.95);
    REQUIRE(temporal_diff.has_value());
    REQUIRE(temporal_diff->flip_mean < 0.15);

    // Verify AgX exposure_ev increases overall luminance and PostProcessVolume flags work.
    auto bright_settings = settings;
    bright_settings.volume.exposure_ev = 1.5f;
    bright_settings.volume.bloom_enabled = false;
    bright_settings.volume.taa_enabled = false;
    bright_settings.volume.volumetric_fog_enabled = false;
    cmd.begin();
    clear_targets(cmd, targets, kWidth, kHeight);
    REQUIRE(postfx.execute_all(device, cmd, bright_settings, inputs).has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());

    const auto ldr_bright = device.readback_texture(targets.out_ldr_lit);
    REQUIRE(ldr_bright.has_value());
    REQUIRE(row_mean_luma(*ldr_bright, kWidth, 8) > row_mean_luma(*ldr_frame0, kWidth, 8));

    // Verify resize recreates all internal buffers safely and produces valid output.
    constexpr yr::u32 kSmallW = 64;
    constexpr yr::u32 kSmallH = 48;
    REQUIRE(postfx.resize(device, kSmallW, kSmallH).has_value());
    targets.destroy(device);
    targets = create_targets(device, kSmallW, kSmallH);
    inputs.camera = make_test_camera(kSmallW, kSmallH);
    inputs.hdr_lit = targets.hdr_lit;
    inputs.depth = targets.depth;
    inputs.velocity = targets.velocity;
    inputs.shadow_cascades = targets.shadow_cascades;
    inputs.out_ldr_lit = targets.out_ldr_lit;

    for (yr::u32 f = 0; f < 2; ++f) {
        settings.frame_index = f + 2;
        cmd.begin();
        clear_targets(cmd, targets, kSmallW, kSmallH);
        REQUIRE(postfx.execute_all(device, cmd, settings, inputs).has_value());
        cmd.end();
        REQUIRE(device.submit(cmd).has_value());
    }

    const auto ldr_resized = device.readback_texture(targets.out_ldr_lit);
    REQUIRE(ldr_resized.has_value());
    REQUIRE(ldr_resized->size() == static_cast<size_t>(kSmallW) * kSmallH * 4);
    const auto resized_top = row_mean_rgb(*ldr_resized, kSmallW, 3);
    REQUIRE(resized_top[2] > resized_top[0]);
    REQUIRE(resized_top[2] > 20.0);

    // Verify optional inputs (unset depth, velocity, shadow_cascades) safely use internal fallbacks.
    yr::render::PostFxInputs minimal_inputs{};
    minimal_inputs.camera = make_test_camera(kSmallW, kSmallH);
    minimal_inputs.hdr_lit = targets.hdr_lit;
    minimal_inputs.out_ldr_lit = targets.out_ldr_lit;
    cmd.begin();
    clear_targets(cmd, targets, kSmallW, kSmallH);
    REQUIRE(postfx.execute_all(device, cmd, settings, minimal_inputs).has_value());
    cmd.end();
    REQUIRE(device.submit(cmd).has_value());
    const auto ldr_minimal = device.readback_texture(targets.out_ldr_lit);
    REQUIRE(ldr_minimal.has_value());
    REQUIRE(row_mean_rgb(*ldr_minimal, kSmallW, 3)[2] > 20.0);

    postfx.destroy(device);
    postfx.destroy(device); // Idempotent destroy check.
    targets.destroy(device);
    device.wait_idle();
    REQUIRE(device.validation_error_count() == 0);
}
