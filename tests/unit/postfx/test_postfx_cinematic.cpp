#include <catch2/catch_test_macros.hpp>

#include "yunreal/render/postfx_passes.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <span>
#include <vector>

// Phase A-2 cinematic PostFX: Catmull-Rom TAA + RCAS, CSM god rays, aerial perspective,
// histogram auto exposure. Every scenario asserts finite HDR output and zero validation errors.

namespace {

constexpr yr::u32 kW = 96;
constexpr yr::u32 kH = 64;

std::array<yr::f32, 16> to_array(const yr::Mat4& m) {
    std::array<yr::f32, 16> out{};
    std::memcpy(out.data(), glm::value_ptr(m), sizeof(out));
    return out;
}

yr::render::PbrCameraData make_camera() {
    const yr::Vec3 eye(0.0f, 1.8f, 4.0f);
    const yr::Mat4 view = glm::lookAtRH(eye, yr::Vec3(0.0f, 1.6f, 0.0f), yr::Vec3(0.0f, 1.0f, 0.0f));
    const yr::Mat4 proj = glm::perspectiveRH_ZO(glm::radians(60.0f), static_cast<yr::f32>(kW) / kH, 0.1f, 500.0f);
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
    cam.width = kW;
    cam.height = kH;
    return cam;
}

struct Harness {
    std::unique_ptr<yr::rhi::IRhiDevice> device;
    std::unique_ptr<yr::rhi::IRhiCommandList> cmd;
    yr::render::PostFxPipeline postfx;
    yr::render::PostFxInputs inputs{};
    std::vector<yr::rhi::TextureHandle> owned;

    bool init() {
        auto dev = yr::rhi::create_rhi_device({
            .backend = yr::rhi::BackendKind::Vulkan, .headless = true, .enable_validation = true,
        });
        if (!dev) {
            WARN("Skipping Vulkan PostFX test: " << dev.error().message);
            return false;
        }
        device = std::move(*dev);
        REQUIRE(postfx.initialize(*device, kW, kH).has_value());
        auto c = device->create_command_list();
        REQUIRE(c.has_value());
        cmd = std::move(*c);

        inputs.camera = make_camera();
        inputs.hdr_lit = make({.width = kW, .height = kH, .format = yr::rhi::Format::RGBA16_FLOAT,
                               .render_target = true, .uav = true, .debug_name = "CineHdr"});
        inputs.depth = make({.width = kW, .height = kH, .format = yr::rhi::Format::D32_FLOAT,
                             .render_target = true, .debug_name = "CineDepth"});
        inputs.velocity = make({.width = kW, .height = kH, .format = yr::rhi::Format::RG16_FLOAT,
                                .render_target = true, .debug_name = "CineVelocity"});
        inputs.shadow_cascades = make({.width = 64, .height = 64, .format = yr::rhi::Format::R32_FLOAT,
                                       .render_target = true, .debug_name = "CineShadow", .array_size = 4});
        inputs.out_ldr_lit = make({.width = kW, .height = kH, .format = yr::rhi::Format::RGBA8_UNORM,
                                   .render_target = true, .debug_name = "CineLdr"});
        return true;
    }

    yr::rhi::TextureHandle make(const yr::rhi::TextureDesc& desc) {
        auto t = device->create_texture(desc);
        REQUIRE(t.has_value());
        owned.push_back(*t);
        return *t;
    }

    /// Clears HDR to a constant, depth to `depth`, velocity to `vel_px` pixels, shadow slices to `shadow`.
    void clear(yr::f32 hdr, yr::f32 depth, yr::f32 shadow = 1.0f, yr::f32 vel_px = 0.0f) {
        cmd->begin_render_pass({
            .color_targets = {inputs.hdr_lit, inputs.velocity},
            .clear_colors = {yr::rhi::ClearColor{.rgba = {hdr, hdr, hdr, 1.0f}},
                             yr::rhi::ClearColor{.rgba = {vel_px / kW, 0.0f, 0.0f, 0.0f}}},
            .depth_target = inputs.depth,
            .depth_clear_value = depth,
            .width = kW, .height = kH, .debug_name = "CineClear",
        });
        cmd->end_render_pass();
        for (yr::u32 s = 0; s < 4; ++s) {
            cmd->begin_render_pass({
                .color_targets = {inputs.shadow_cascades},
                .clear_colors = {yr::rhi::ClearColor{.rgba = {shadow, shadow, shadow, shadow}}},
                .width = 64, .height = 64, .debug_name = "CineShadowClear", .color_array_slice = s,
            });
            cmd->end_render_pass();
        }
    }

    void submit() {
        cmd->end();
        REQUIRE(device->submit(*cmd).has_value());
    }

    /// Reads an RGBA16F texture; fails on any NaN/Inf texel. Returns mean RGB.
    yr::Vec3 mean_hdr(yr::rhi::TextureHandle tex) {
        auto bytes = device->readback_texture(tex);
        REQUIRE(bytes.has_value());
        REQUIRE(bytes->size() == static_cast<size_t>(kW) * kH * 8);
        yr::Vec3 sum(0.0f);
        for (size_t i = 0; i < bytes->size(); i += 8) {
            std::array<yr::u16, 4> h{};
            std::memcpy(h.data(), bytes->data() + i, 8);
            for (int c = 0; c < 3; ++c) {
                REQUIRE((h[c] & 0x7C00u) != 0x7C00u); // NaN/Inf have all-ones exponent.
                sum[c] += glm::unpackHalf1x16(h[c]);
            }
        }
        return sum / static_cast<yr::f32>(kW * kH);
    }

    std::vector<yr::u8> ldr() {
        auto bytes = device->readback_texture(inputs.out_ldr_lit);
        REQUIRE(bytes.has_value());
        return *bytes;
    }

    void finish() {
        postfx.destroy(*device);
        for (auto t : owned) device->destroy_texture(t);
        device->wait_idle();
        REQUIRE(device->validation_error_count() == 0);
    }
};

yr::render::PostFxSettings neutral_settings() {
    yr::render::PostFxSettings s{};
    s.volume.taa_enabled = false;
    s.volume.bloom_enabled = false;
    s.volume.volumetric_fog_enabled = false;
    s.vignette_intensity = 0.0f;
    s.sharpness = 0.0f;
    return s;
}

yr::f64 mean_luma(const std::vector<yr::u8>& px) {
    yr::f64 sum = 0.0;
    for (size_t i = 0; i < px.size(); i += 4) {
        sum += 0.2126 * px[i] + 0.7152 * px[i + 1] + 0.0722 * px[i + 2];
    }
    return sum / static_cast<yr::f64>(px.size() / 4);
}

yr::f64 mean_abs_gradient(const std::vector<yr::u8>& px) {
    yr::f64 sum = 0.0;
    for (yr::u32 y = 0; y < kH; ++y) {
        for (yr::u32 x = 1; x < kW; ++x) {
            const size_t i = (static_cast<size_t>(y) * kW + x) * 4;
            sum += std::abs(static_cast<int>(px[i + 1]) - static_cast<int>(px[i - 3]));
        }
    }
    return sum / static_cast<yr::f64>(kH * (kW - 1));
}

} // namespace

TEST_CASE("PostFX Catmull-Rom TAA with velocity dilation and RCAS sharpening", "[postfx][vulkan][cinematic]") {
    Harness h;
    if (!h.init()) return;

    // 4px HDR checkerboard with sub-pixel motion so TAA resamples history between texels.
    std::vector<yr::u16> checker(static_cast<size_t>(kW) * kH * 4);
    for (yr::u32 y = 0; y < kH; ++y) {
        for (yr::u32 x = 0; x < kW; ++x) {
            const yr::f32 v = (((x / 4u) + (y / 4u)) & 1u) ? 2.0f : 0.05f;
            for (int c = 0; c < 4; ++c) {
                checker[(static_cast<size_t>(y) * kW + x) * 4 + c] = glm::packHalf1x16(c == 3 ? 1.0f : v);
            }
        }
    }

    auto s = neutral_settings();
    s.volume.taa_enabled = true;
    for (yr::u32 f = 0; f < 4; ++f) {
        h.cmd->begin();
        h.clear(0.0f, 0.5f, 1.0f, 0.37f);
        h.submit();
        REQUIRE(h.device->upload_texture(h.inputs.hdr_lit, std::span<const yr::u8>(
            reinterpret_cast<const yr::u8*>(checker.data()), checker.size() * 2)).has_value());
        s.frame_index = f;
        h.cmd->begin();
        REQUIRE(h.postfx.execute_taa(*h.device, *h.cmd, s, h.inputs).has_value());
        REQUIRE(h.postfx.execute_tonemap_agx(*h.device, *h.cmd, s, h.inputs).has_value());
        h.submit();
    }
    const yr::Vec3 taa_mean = h.mean_hdr(h.postfx.taa_output());
    REQUIRE(taa_mean.g > 0.3f);
    const yr::f64 soft_grad = mean_abs_gradient(h.ldr());

    s.sharpness = 1.0f;
    h.cmd->begin();
    REQUIRE(h.postfx.execute_tonemap_agx(*h.device, *h.cmd, s, h.inputs).has_value());
    h.submit();
    const yr::f64 sharp_grad = mean_abs_gradient(h.ldr());
    INFO("soft=" << soft_grad << " sharp=" << sharp_grad);
    REQUIRE(sharp_grad > soft_grad);
    h.finish();
}

TEST_CASE("PostFX volumetric fog samples real CSM matrices for god rays", "[postfx][vulkan][cinematic]") {
    Harness h;
    if (!h.init()) return;

    auto s = neutral_settings();
    s.volume.volumetric_fog_enabled = true;
    s.volume.fog_density = 0.03f;
    s.sun_direction = {0.3f, 0.6f, -0.74f};
    const yr::Vec3 sun = glm::normalize(yr::Vec3(0.3f, 0.6f, -0.74f));
    const yr::Vec3 cam(h.inputs.camera.position[0], h.inputs.camera.position[1], h.inputs.camera.position[2]);
    const yr::Mat4 light_view = glm::lookAtRH(cam + sun * 300.0f, cam, yr::Vec3(0.0f, 1.0f, 0.0f));
    const yr::Mat4 light_proj = glm::orthoRH_ZO(-220.0f, 220.0f, -220.0f, 220.0f, 0.1f, 700.0f);
    s.csm_light_view_proj.fill(light_proj * light_view);
    s.csm_split_depths = {10.0f, 30.0f, 90.0f, 250.0f};
    s.has_csm_matrices = true;

    auto fog_mean = [&](yr::f32 shadow_clear, yr::u32 frame) {
        s.frame_index = frame;
        h.cmd->begin();
        h.clear(0.0f, 1.0f, shadow_clear);
        REQUIRE(h.postfx.execute_volumetric_fog(*h.device, *h.cmd, s, h.inputs).has_value());
        REQUIRE(h.postfx.execute_tonemap_agx(*h.device, *h.cmd, s, h.inputs).has_value());
        h.submit();
        return h.mean_hdr(h.inputs.hdr_lit);
    };

    const yr::Vec3 lit = fog_mean(1.0f, 0);      // Occluders at the far plane: fully lit shafts.
    const yr::Vec3 shadowed = fog_mean(0.0f, 1); // Occluders at the light: froxels in shadow.
    INFO("lit=" << lit.g << " shadowed=" << shadowed.g);
    REQUIRE(lit.g > 0.0f);
    REQUIRE(lit.g > shadowed.g * 1.5f);
    h.finish();
}

TEST_CASE("PostFX sky applies aerial perspective to distant geometry", "[postfx][vulkan][cinematic]") {
    Harness h;
    if (!h.init()) return;

    auto s = neutral_settings();
    s.sun_direction = {0.35f, 0.65f, -0.67f};
    auto geometry_mean = [&](yr::f32 strength, bool hdri) {
        s.aerial_perspective_strength = strength;
        s.use_hdri_skybox = hdri;
        h.cmd->begin();
        h.clear(0.0f, 0.9998f); // Black geometry ~250m away covers the whole frame.
        REQUIRE(h.postfx.execute_sky(*h.device, *h.cmd, s, h.inputs).has_value());
        h.submit();
        return h.mean_hdr(h.inputs.hdr_lit);
    };

    const yr::Vec3 none = geometry_mean(0.0f, false);
    const yr::Vec3 hazy = geometry_mean(40.0f, false);
    const yr::Vec3 hdri_hazy = geometry_mean(40.0f, true);
    INFO("none=" << none.b << " hazy=" << hazy.r << "," << hazy.g << "," << hazy.b);
    REQUIRE(none.b < 1e-4f);
    REQUIRE(hazy.b > 0.01f);
    REQUIRE(hazy.b > hazy.r); // Rayleigh in-scatter tints distant geometry blue.
    REQUIRE(hdri_hazy.b > 0.01f);
    h.finish();
}

TEST_CASE("PostFX histogram auto exposure adapts dark and bright HDR toward mid grey", "[postfx][vulkan][cinematic]") {
    Harness h;
    if (!h.init()) return;

    auto s = neutral_settings();
    auto run = [&](yr::f32 hdr_value, bool auto_exposure, int frames) {
        s.auto_exposure_enabled = auto_exposure;
        for (int f = 0; f < frames; ++f) {
            s.adapt_time_seconds += 0.25f;
            h.cmd->begin();
            h.clear(hdr_value, 0.5f);
            REQUIRE(h.postfx.execute_tonemap_agx(*h.device, *h.cmd, s, h.inputs).has_value());
            h.submit();
        }
        (void)h.mean_hdr(h.inputs.hdr_lit);
        return mean_luma(h.ldr());
    };

    const yr::f64 manual_dark = run(0.08f, false, 1);
    const yr::f64 manual_bright = run(12.0f, false, 1);
    const yr::f64 ae_dark = run(0.08f, true, 12);
    const yr::f64 ae_bright = run(12.0f, true, 12);
    // One 0.25s step back into the dark: exposure moves up but has not converged yet.
    const yr::f64 ae_transition = run(0.08f, true, 1);
    INFO("manual " << manual_dark << "/" << manual_bright << " ae " << ae_dark << "/" << ae_bright
                   << " transition " << ae_transition);
    REQUIRE(ae_dark > manual_dark + 30.0);
    REQUIRE(ae_bright < manual_bright - 30.0);
    REQUIRE(std::abs(ae_dark - ae_bright) < 15.0);
    REQUIRE(ae_transition < ae_dark - 5.0);
    h.finish();
}

TEST_CASE("PostFX volumetric fog honours fog_max_distance, height falloff and base height",
          "[postfx][vulkan][cinematic]") {
    Harness h;
    if (!h.init()) return;

    auto s = neutral_settings();
    s.volume.volumetric_fog_enabled = true;
    s.volume.fog_density = 0.01f; // Thin enough that 200 m is not yet opaque.
    s.sun_direction = {0.3f, 0.6f, -0.74f};
    auto fog_luma = [&](yr::f32 max_dist, yr::f32 falloff, yr::f32 base) {
        s.volume.fog_max_distance = max_dist;
        s.volume.fog_height_falloff = falloff;
        s.volume.fog_base_height = base;
        h.cmd->begin();
        h.clear(0.0f, 0.9998f); // Black geometry ~250m away: output is pure in-scattered fog.
        REQUIRE(h.postfx.execute_volumetric_fog(*h.device, *h.cmd, s, h.inputs).has_value());
        h.submit();
        const yr::Vec3 m = h.mean_hdr(h.inputs.hdr_lit);
        return 0.2126f * m.r + 0.7152f * m.g + 0.0722f * m.b;
    };

    const yr::f32 capped = fog_luma(60.0f, 0.035f, 0.0f);     // Fog stops integrating at 60 m.
    const yr::f32 far_reach = fog_luma(200.0f, 0.035f, 0.0f); // Default cap: more in-scatter.
    const yr::f32 steep = fog_luma(200.0f, 1.0f, 0.0f);       // Density collapses above the ground.
    const yr::f32 raised = fog_luma(200.0f, 1.0f, 50.0f);     // Camera sits inside the fog layer.
    INFO("capped=" << capped << " far=" << far_reach << " steep=" << steep << " raised=" << raised);
    REQUIRE(capped > 0.0f);
    REQUIRE(far_reach > capped * 1.3f);
    REQUIRE(steep < far_reach * 0.5f);
    REQUIRE(raised > steep * 2.0f);
    h.finish();
}

TEST_CASE("PostFX AgX Punchy look lifts highlights and contrast over the default look",
          "[postfx][vulkan][cinematic]") {
    Harness h;
    if (!h.init()) return;

    auto s = neutral_settings();
    auto luma_for = [&](yr::f32 hdr_value, yr::u32 look, yr::f32 contrast = 1.0f, yr::f32 saturation = 1.0f) {
        s.volume.tonemap_look = look;
        s.contrast = contrast;
        s.saturation = saturation;
        h.cmd->begin();
        h.clear(hdr_value, 0.5f);
        REQUIRE(h.postfx.execute_tonemap_agx(*h.device, *h.cmd, s, h.inputs).has_value());
        h.submit();
        (void)h.mean_hdr(h.inputs.hdr_lit);
        return mean_luma(h.ldr());
    };

    // Bright outdoor input (HDR 1.0 / 2.0 / 4.0): Punchy relaxes the shoulder and ends brighter.
    for (const yr::f32 v : {1.0f, 2.0f, 4.0f}) {
        const yr::f64 def = luma_for(v, 0u);
        const yr::f64 punchy = luma_for(v, 1u);
        INFO("hdr=" << v << " default=" << def << " punchy=" << punchy);
        REQUIRE(punchy > def + 3.0);
    }
    // Shadows/mid grey do not lift: the look adds contrast rather than brightness.
    const yr::f64 dark_def = luma_for(0.05f, 0u);
    const yr::f64 dark_punchy = luma_for(0.05f, 1u);
    REQUIRE(dark_punchy < dark_def);

    // ECR-10: outdoor surfaces must reach sRGB >= 0.85. 0.65 / 0.9 are where the game's p95 sand
    // sits after exposure; 3.0 / 5.0 cover strongly lit highlights.
    for (const yr::f32 v : {0.65f, 0.9f, 3.0f, 5.0f}) {
        const yr::f64 def = luma_for(v, 0u) / 255.0;
        const yr::f64 punchy = luma_for(v, 1u) / 255.0;
        INFO("hdr=" << v << " default=" << def << " punchy=" << punchy);
        CHECK(punchy >= 0.85);
        CHECK(punchy > def + 3.0 / 255.0);
    }
    // The shoulder lift stays monotonic: no highlight inversion anywhere on the ramp.
    yr::f64 previous = 0.0;
    for (const yr::f32 v : {0.18f, 0.3f, 0.4f, 0.5f, 0.65f, 0.9f, 1.3f, 2.0f, 3.0f, 5.0f, 8.0f, 16.0f}) {
        const yr::f64 punchy = luma_for(v, 1u);
        INFO("hdr=" << v << " punchy=" << punchy << " previous=" << previous);
        CHECK(punchy >= previous);
        previous = punchy;
    }

    // Volume contrast/saturation wiring: contrast 1.0 / sat 1.0 equals the default, >1 raises highlights.
    const yr::f64 base = luma_for(2.0f, 0u, 1.0f, 1.0f);
    const yr::f64 more = luma_for(2.0f, 0u, 1.4f, 1.0f);
    REQUIRE(more > base + 3.0);
    h.finish();
}
