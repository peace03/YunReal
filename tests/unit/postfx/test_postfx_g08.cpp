#include <catch2/catch_test_macros.hpp>

#include "yunreal/render/postfx_passes.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <memory>
#include <span>
#include <vector>

// ECR-G08 acceptance: Bokeh DoF, motion blur, histogram percentile AE, 3D LUT strip, lens flare.
// Standard-Z pipeline (Harness default); every scenario ends with zero validation errors.

namespace {

using yr::f32;
using yr::u32;

std::array<f32, 16> to_array(const yr::Mat4& m) {
    std::array<f32, 16> out{};
    std::memcpy(out.data(), glm::value_ptr(m), sizeof(out));
    return out;
}

struct G08Harness {
    u32 w = 96;
    u32 h = 64;
    std::unique_ptr<yr::rhi::IRhiDevice> device;
    std::unique_ptr<yr::rhi::IRhiCommandList> cmd;
    yr::render::PostFxPipeline postfx;
    yr::render::PostFxInputs inputs{};
    yr::Mat4 proj{1.0f};
    std::vector<yr::rhi::TextureHandle> owned;

    bool init(u32 width, u32 height) {
        w = width;
        h = height;
        auto dev = yr::rhi::create_rhi_device({
            .backend = yr::rhi::BackendKind::Vulkan, .headless = true, .enable_validation = true,
        });
        if (!dev) {
            WARN("Skipping Vulkan PostFX G08 test: " << dev.error().message);
            return false;
        }
        device = std::move(*dev);
        REQUIRE(postfx.initialize(*device, w, h).has_value());
        auto c = device->create_command_list();
        REQUIRE(c.has_value());
        cmd = std::move(*c);

        const yr::Vec3 eye(0.0f, 1.8f, 4.0f);
        const yr::Mat4 view = glm::lookAtRH(eye, yr::Vec3(0.0f, 1.6f, 0.0f), yr::Vec3(0.0f, 1.0f, 0.0f));
        proj = glm::perspectiveRH_ZO(glm::radians(60.0f), static_cast<f32>(w) / static_cast<f32>(h), 0.1f, 500.0f);
        const yr::Mat4 vp = proj * view;
        auto& cam = inputs.camera;
        cam.view = to_array(view);
        cam.proj = to_array(proj);
        cam.view_proj = to_array(vp);
        cam.prev_view_proj = cam.view_proj;
        cam.inv_view_proj = to_array(glm::inverse(vp));
        cam.position = {eye.x, eye.y, eye.z};
        cam.near_plane = 0.1f;
        cam.far_plane = 500.0f;
        cam.width = w;
        cam.height = h;

        inputs.hdr_lit = make({.width = w, .height = h, .format = yr::rhi::Format::RGBA16_FLOAT,
                               .render_target = true, .uav = true, .debug_name = "G08Hdr"});
        inputs.depth = make({.width = w, .height = h, .format = yr::rhi::Format::D32_FLOAT,
                             .render_target = true, .debug_name = "G08Depth"});
        inputs.velocity = make({.width = w, .height = h, .format = yr::rhi::Format::RG16_FLOAT,
                                .render_target = true, .debug_name = "G08Velocity"});
        inputs.out_ldr_lit = make({.width = w, .height = h, .format = yr::rhi::Format::RGBA8_UNORM,
                                   .render_target = true, .debug_name = "G08Ldr"});
        return true;
    }

    yr::rhi::TextureHandle make(const yr::rhi::TextureDesc& desc) {
        auto t = device->create_texture(desc);
        REQUIRE(t.has_value());
        owned.push_back(*t);
        return *t;
    }

    /// Standard-Z depth of a surface `dist_m` in front of the camera.
    [[nodiscard]] f32 depth_at(f32 dist_m) const {
        const yr::Vec4 clip = proj * yr::Vec4(0.0f, 0.0f, -dist_m, 1.0f);
        return clip.z / clip.w;
    }

    /// Clears HDR to `hdr`, depth to `depth` and velocity to zero, then uploads optional pixels.
    void prepare(f32 hdr, f32 depth, const std::vector<f32>* rgba = nullptr,
                 const std::vector<f32>* velocity_uv = nullptr) {
        cmd->begin();
        cmd->begin_render_pass({
            .color_targets = {inputs.hdr_lit, inputs.velocity},
            .clear_colors = {yr::rhi::ClearColor{.rgba = {hdr, hdr, hdr, 1.0f}},
                             yr::rhi::ClearColor{.rgba = {0.0f, 0.0f, 0.0f, 0.0f}}},
            .depth_target = inputs.depth,
            .depth_clear_value = depth,
            .width = w, .height = h, .debug_name = "G08Clear",
        });
        cmd->end_render_pass();
        submit();
        if (rgba != nullptr) {
            upload_half(inputs.hdr_lit, *rgba);
        }
        if (velocity_uv != nullptr) {
            upload_half(inputs.velocity, *velocity_uv);
        }
    }

    void upload_half(yr::rhi::TextureHandle tex, const std::vector<f32>& values) {
        std::vector<yr::u16> half(values.size());
        std::ranges::transform(values, half.begin(), [](f32 v) { return glm::packHalf1x16(v); });
        REQUIRE(device->upload_texture(tex, std::span<const yr::u8>(
            reinterpret_cast<const yr::u8*>(half.data()), half.size() * 2)).has_value());
    }

    void run(const std::function<void()>& record) {
        cmd->begin();
        record();
        submit();
    }

    void submit() {
        cmd->end();
        REQUIRE(device->submit(*cmd).has_value());
    }

    /// RGBA16F readback as floats (fails on NaN/Inf).
    std::vector<f32> read_hdr(yr::rhi::TextureHandle tex) {
        auto bytes = device->readback_texture(tex);
        REQUIRE(bytes.has_value());
        REQUIRE(bytes->size() == static_cast<size_t>(w) * h * 8);
        std::vector<f32> out(static_cast<size_t>(w) * h * 4);
        for (size_t i = 0; i < out.size(); ++i) {
            yr::u16 v = 0;
            std::memcpy(&v, bytes->data() + i * 2, 2);
            REQUIRE((v & 0x7C00u) != 0x7C00u);
            out[i] = glm::unpackHalf1x16(v);
        }
        return out;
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

/// Luminance-weighted RMS distance from the image centre, as a fraction of the image height.
f32 rms_radius_fraction(const std::vector<f32>& px, u32 w, u32 h) {
    const f32 cx = static_cast<f32>(w) * 0.5f;
    const f32 cy = static_cast<f32>(h) * 0.5f;
    double sum = 0.0;
    double moment = 0.0;
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            const f32 l = px[(static_cast<size_t>(y) * w + x) * 4 + 1];
            const f32 dx = static_cast<f32>(x) + 0.5f - cx;
            const f32 dy = static_cast<f32>(y) + 0.5f - cy;
            sum += l;
            moment += l * (dx * dx + dy * dy);
        }
    }
    return sum > 0.0 ? static_cast<f32>(std::sqrt(moment / sum)) / static_cast<f32>(h) : 0.0f;
}

/// Black frame with a bright square (side = h / 45) in the centre.
std::vector<f32> spot_image(u32 w, u32 h) {
    std::vector<f32> img(static_cast<size_t>(w) * h * 4, 0.0f);
    const u32 side = std::max(2u, h / 45u);
    for (u32 y = h / 2 - side / 2; y < h / 2 - side / 2 + side; ++y) {
        for (u32 x = w / 2 - side / 2; x < w / 2 - side / 2 + side; ++x) {
            for (int c = 0; c < 3; ++c) img[(static_cast<size_t>(y) * w + x) * 4 + c] = 40.0f;
        }
    }
    for (size_t i = 3; i < img.size(); i += 4) img[i] = 1.0f;
    return img;
}

f32 dof_spread(u32 w, u32 h, f32 f_stop, f32 focus_m) {
    G08Harness hr;
    if (!hr.init(w, h)) return -1.0f;
    auto s = neutral_settings();
    s.volume.dof_enabled = true;
    s.volume.focus_distance_m = focus_m;
    s.volume.aperture_f_stop = f_stop;
    s.volume.sensor_height_mm = 24.0f;
    const auto img = spot_image(w, h);
    hr.prepare(0.0f, hr.depth_at(50.0f), &img);
    hr.run([&] { REQUIRE(hr.postfx.execute_dof(*hr.device, *hr.cmd, s, hr.inputs).has_value()); });
    REQUIRE(hr.postfx.dof_output().is_valid());
    const auto out = hr.read_hdr(hr.postfx.dof_output());
    const f32 r = rms_radius_fraction(out, w, h);
    hr.finish();
    return r;
}

} // namespace

TEST_CASE("G08 DoF bokeh radius grows with aperture and is resolution independent", "[postfx][vulkan][g08][dof]") {
    // Focus 0.278 m with a 24 mm sensor at 60 deg: CoC radius of the 50 m spot is ~2.5% of the
    // image height at f/1.4, ~0.9% at f/4 and ~0.2% at f/16.
    const f32 r14 = dof_spread(320, 180, 1.4f, 0.278f);
    if (r14 < 0.0f) return;
    const f32 r4 = dof_spread(320, 180, 4.0f, 0.278f);
    const f32 r16 = dof_spread(320, 180, 16.0f, 0.278f);
    const f32 r14_hi = dof_spread(640, 360, 1.4f, 0.278f);
    const f32 sharp = dof_spread(320, 180, 1.4f, 50.0f);
    const auto spot = spot_image(320, 180);
    const f32 r_input = rms_radius_fraction(spot, 320, 180);
    INFO("input=" << r_input << " f1.4=" << r14 << " f4=" << r4 << " f16=" << r16
                  << " f1.4@360p=" << r14_hi << " in-focus=" << sharp);
    CHECK(r14 > r4 * 1.5f);
    CHECK(r4 > r16 * 1.2f);
    CHECK(r14 > r_input * 2.0f);
    CHECK(std::abs(r14_hi - r14) < 0.2f * r14);
    CHECK(std::abs(sharp - r_input) < 0.05f * r_input);
}

TEST_CASE("G08 DoF keeps the focus plane bit-exact", "[postfx][vulkan][g08][dof]") {
    G08Harness hr;
    if (!hr.init(160, 90)) return;
    auto s = neutral_settings();
    s.volume.dof_enabled = true;
    s.volume.focus_distance_m = 8.0f;
    s.volume.aperture_f_stop = 1.4f;
    const auto img = spot_image(160, 90);
    hr.prepare(0.0f, hr.depth_at(8.0f), &img);
    hr.run([&] { REQUIRE(hr.postfx.execute_dof(*hr.device, *hr.cmd, s, hr.inputs).has_value()); });
    const auto out = hr.read_hdr(hr.postfx.dof_output());
    const auto in = hr.read_hdr(hr.inputs.hdr_lit);
    f32 max_diff = 0.0f;
    for (size_t i = 0; i < in.size(); i += 4) max_diff = std::max(max_diff, std::abs(out[i + 1] - in[i + 1]));
    CHECK(max_diff == 0.0f);
    hr.finish();
}

namespace {

/// Sum of squared neighbour differences along x and y of the green channel (edge energy: a
/// smeared edge spreads its step over several pixels and loses most of it).
std::array<f32, 2> gradients(const std::vector<f32>& px, u32 w, u32 h, u32 x0, u32 x1) {
    double gx = 0.0;
    double gy = 0.0;
    for (u32 y = 1; y < h; ++y) {
        for (u32 x = std::max(x0, 1u); x < x1; ++x) {
            const size_t i = (static_cast<size_t>(y) * w + x) * 4 + 1;
            const f32 dx = px[i] - px[i - 4];
            const f32 dy = px[i] - px[i - static_cast<size_t>(w) * 4];
            gx += dx * dx;
            gy += dy * dy;
        }
    }
    return {static_cast<f32>(gx), static_cast<f32>(gy)};
}

} // namespace

TEST_CASE("G08 motion blur follows velocity, passes through at rest and with a closed shutter",
          "[postfx][vulkan][g08][motion_blur]") {
    // Blur length is capped at 4% of the image height: 128 px tall allows the 4 px test motion.
    constexpr u32 kW = 128;
    constexpr u32 kH = 128;
    G08Harness hr;
    if (!hr.init(kW, kH)) return;
    // 4 px stripes varying along x (vertical bars) or along y (horizontal bars).
    auto stripes = [&](bool along_x) {
        std::vector<f32> img(static_cast<size_t>(kW) * kH * 4, 1.0f);
        for (u32 y = 0; y < kH; ++y) {
            for (u32 x = 0; x < kW; ++x) {
                const f32 v = (((along_x ? x : y) / 4u) & 1u) ? 2.0f : 0.1f;
                for (int c = 0; c < 3; ++c) img[(static_cast<size_t>(y) * kW + x) * 4 + c] = v;
            }
        }
        return img;
    };
    auto s = neutral_settings();
    s.volume.motion_blur_enabled = true;
    s.volume.shutter_angle_deg = 360.0f;
    auto blur = [&](const std::vector<f32>& img, f32 vx_px, f32 vy_px) {
        std::vector<f32> vel(static_cast<size_t>(kW) * kH * 2);
        for (size_t i = 0; i < vel.size(); i += 2) {
            vel[i] = vx_px / static_cast<f32>(kW);
            vel[i + 1] = vy_px / static_cast<f32>(kH);
        }
        hr.prepare(0.0f, 0.5f, &img, &vel);
        hr.run([&] { REQUIRE(hr.postfx.execute_motion_blur(*hr.device, *hr.cmd, s, hr.inputs).has_value()); });
        return hr.postfx.motion_blur_output().is_valid() ? hr.read_hdr(hr.postfx.motion_blur_output())
                                                          : std::vector<f32>{};
    };
    auto read_input = [&](const std::vector<f32>& img) {
        hr.prepare(0.0f, 0.5f, &img);
        return hr.read_hdr(hr.inputs.hdr_lit);
    };

    const auto bars_x = stripes(true);
    const auto bars_y = stripes(false);
    const auto in_x = read_input(bars_x);
    const auto in_y = read_input(bars_y);
    CHECK(blur(bars_x, 0.0f, 0.0f) == in_x); // zero velocity: exact passthrough

    const auto g_in = gradients(in_x, kW, kH, 16, kW - 16);
    const auto g_x = gradients(blur(bars_x, 4.0f, 0.0f), kW, kH, 16, kW - 16);
    INFO("vertical bars gx in " << g_in[0] << " blurred along x " << g_x[0]);
    CHECK(g_x[0] < g_in[0] * 0.6f); // x motion smears vertical bars

    // Motion along x leaves horizontal bars alone; motion along y leaves vertical bars alone.
    const auto gy_in = gradients(in_y, kW, kH, 16, kW - 16);
    const auto gy_x = gradients(blur(bars_y, 4.0f, 0.0f), kW, kH, 16, kW - 16);
    const auto gx_y = gradients(blur(bars_x, 0.0f, 4.0f), kW, kH, 16, kW - 16);
    INFO("horizontal bars gy in " << gy_in[1] << " after x blur " << gy_x[1] << "; vertical bars gx after y blur "
                                  << gx_y[0]);
    CHECK(std::abs(gy_x[1] - gy_in[1]) < gy_in[1] * 0.01f);
    CHECK(std::abs(gx_y[0] - g_in[0]) < g_in[0] * 0.01f);

    s.volume.shutter_angle_deg = 0.0f;
    (void)blur(bars_x, 4.0f, 0.0f);
    CHECK_FALSE(hr.postfx.motion_blur_output().is_valid()); // closed shutter = off
    hr.finish();
}

TEST_CASE("G08 motion blur spreads a moving object beyond its velocity tile", "[postfx][vulkan][g08][motion_blur]") {
    // 320 px tall: the 4% blur cap (12.8 px) keeps the full 12 px motion.
    constexpr u32 kW = 128;
    constexpr u32 kH = 320;
    G08Harness hr;
    if (!hr.init(kW, kH)) return;
    std::vector<f32> img(static_cast<size_t>(kW) * kH * 4, 0.0f);
    std::vector<f32> vel(static_cast<size_t>(kW) * kH * 2, 0.0f);
    for (u32 y = 0; y < kH; ++y) {
        for (u32 x = 32; x < 48; ++x) { // one 16 px tile column moving +12 px
            const size_t i = static_cast<size_t>(y) * kW + x;
            for (int c = 0; c < 3; ++c) img[i * 4 + c] = 10.0f;
            vel[i * 2] = 12.0f / static_cast<f32>(kW);
        }
    }
    for (size_t i = 3; i < img.size(); i += 4) img[i] = 1.0f;
    auto s = neutral_settings();
    s.volume.motion_blur_enabled = true;
    s.volume.shutter_angle_deg = 360.0f;
    hr.prepare(0.0f, 0.5f, &img, &vel);
    hr.run([&] { REQUIRE(hr.postfx.execute_motion_blur(*hr.device, *hr.cmd, s, hr.inputs).has_value()); });
    const auto out = hr.read_hdr(hr.postfx.motion_blur_output());
    const auto at = [&](u32 x) { return out[(static_cast<size_t>(kH / 2) * kW + x) * 4 + 1]; };
    INFO("x=50 " << at(50) << " x=52 " << at(52) << " x=60 " << at(60) << " x=30 " << at(30));
    CHECK(at(50) > 0.1f); // static background in the next tile picks up the smear
    CHECK(at(30) > 0.1f); // and in the previous one
    CHECK(at(60) == 0.0f); // beyond half the blur length nothing arrives
    hr.finish();
}

namespace {

/// 1024x32 RGBA8 strip; `fn` maps a grid colour (0..1) to the stored colour.
std::vector<yr::u8> make_lut(const std::function<yr::Vec3(yr::Vec3)>& fn, u32 width = 1024) {
    std::vector<yr::u8> px(static_cast<size_t>(width) * 32 * 4, 255);
    for (u32 y = 0; y < 32; ++y) {
        for (u32 x = 0; x < width; ++x) {
            const yr::Vec3 c = fn(yr::Vec3(static_cast<f32>(x % 32) / 31.0f, static_cast<f32>(y) / 31.0f,
                                           static_cast<f32>(x / 32) / 31.0f));
            for (int k = 0; k < 3; ++k) {
                px[(static_cast<size_t>(y) * width + x) * 4 + k] =
                    static_cast<yr::u8>(std::lround(std::clamp(c[k], 0.0f, 1.0f) * 255.0f));
            }
        }
    }
    return px;
}

/// Coloured gradient: red along x, green along y, blue constant.
std::vector<f32> colour_ramp(u32 w, u32 h) {
    std::vector<f32> img(static_cast<size_t>(w) * h * 4, 1.0f);
    for (u32 y = 0; y < h; ++y) {
        for (u32 x = 0; x < w; ++x) {
            const size_t i = (static_cast<size_t>(y) * w + x) * 4;
            img[i] = 0.02f + 2.0f * static_cast<f32>(x) / static_cast<f32>(w);
            img[i + 1] = 0.02f + 1.0f * static_cast<f32>(y) / static_cast<f32>(h);
            img[i + 2] = 0.3f;
        }
    }
    return img;
}

int max_channel_diff(const std::vector<yr::u8>& a, const std::vector<yr::u8>& b, const std::array<int, 3>& map) {
    int diff = 0;
    for (size_t i = 0; i < a.size(); i += 4) {
        for (int c = 0; c < 3; ++c) diff = std::max(diff, std::abs(int(a[i + c]) - int(b[i + map[c]])));
    }
    return diff;
}

} // namespace

TEST_CASE("G08 3D LUT strip: identity within 1/255, channel swap applied, wrong size ignored",
          "[postfx][vulkan][g08][lut]") {
    G08Harness hr;
    if (!hr.init(96, 64)) return;
    const auto img = colour_ramp(96, 64);
    auto s = neutral_settings();
    auto tonemap = [&](yr::rhi::TextureHandle lut) {
        hr.inputs.color_lut = lut;
        hr.prepare(0.0f, 0.5f, &img);
        hr.run([&] { REQUIRE(hr.postfx.execute_tonemap_agx(*hr.device, *hr.cmd, s, hr.inputs).has_value()); });
        return hr.ldr();
    };
    auto upload_lut = [&](const std::vector<yr::u8>& px, u32 width) {
        auto tex = hr.make({.width = width, .height = 32, .format = yr::rhi::Format::RGBA8_UNORM, .debug_name = "G08Lut"});
        REQUIRE(hr.device->upload_texture(tex, std::span<const yr::u8>(px)).has_value());
        return tex;
    };
    const auto base = tonemap({});
    const auto identity = upload_lut(make_lut([](yr::Vec3 c) { return c; }), 1024);
    const auto swap = upload_lut(make_lut([](yr::Vec3 c) { return yr::Vec3(c.b, c.g, c.r); }), 1024);
    const auto wrong = upload_lut(make_lut([](yr::Vec3 c) { return yr::Vec3(1.0f) - c; }, 512), 512);

    CHECK(max_channel_diff(tonemap(identity), base, {0, 1, 2}) <= 1);
    CHECK(max_channel_diff(tonemap(swap), base, {2, 1, 0}) <= 2);
    CHECK(max_channel_diff(tonemap(wrong), base, {0, 1, 2}) == 0);
    s.volume.lut_intensity = 0.0f;
    CHECK(max_channel_diff(tonemap(swap), base, {0, 1, 2}) == 0);
    hr.inputs.color_lut = {};
    hr.finish();
}

TEST_CASE("G08 lens flare needs a visible on-screen sun; white balance and defaults are neutral",
          "[postfx][vulkan][g08][flare]") {
    G08Harness hr;
    if (!hr.init(96, 64)) return;
    auto s = neutral_settings();
    auto frame = [&](f32 flare, yr::Vec3 sun, f32 depth) {
        s.volume.lens_flare_intensity = flare;
        s.sun_direction = {sun.x, sun.y, sun.z};
        hr.prepare(0.1f, depth);
        hr.run([&] { REQUIRE(hr.postfx.execute_tonemap_agx(*hr.device, *hr.cmd, s, hr.inputs).has_value()); });
        return hr.ldr();
    };
    const yr::Vec3 ahead(0.05f, 0.1f, -1.0f);
    const yr::Vec3 behind(0.05f, 0.1f, 1.0f);
    const auto off = frame(0.0f, ahead, 1.0f);
    CHECK(max_channel_diff(frame(1.0f, ahead, 1.0f), off, {0, 1, 2}) > 10);  // sky around the sun
    CHECK(max_channel_diff(frame(1.0f, ahead, 0.5f), off, {0, 1, 2}) == 0);  // sun occluded
    CHECK(max_channel_diff(frame(1.0f, behind, 1.0f), off, {0, 1, 2}) == 0); // behind the camera
    CHECK(max_channel_diff(frame(1.0f, yr::Vec3(1.0f, 0.1f, -0.2f), 1.0f), off, {0, 1, 2}) == 0); // off-screen

    // White balance (1,1,1) is neutral; boosting red raises red only.
    s.volume.lens_flare_intensity = 0.0f;
    s.volume.white_balance = {1.6f, 1.0f, 1.0f};
    const auto warm = frame(0.0f, ahead, 1.0f);
    CHECK(int(warm[0]) > int(off[0]) + 5);
    CHECK(std::abs(int(warm[1]) - int(off[1])) <= 1);
    hr.finish();
}

TEST_CASE("G08 TAA disabled for a frame restarts its history instead of blending a stale one",
          "[postfx][vulkan][g08][taa]") {
    G08Harness hr;
    if (!hr.init(96, 64)) return;
    auto s = neutral_settings();
    // Checkerboard: neighbourhood clamping keeps part of a stale history visible (a uniform
    // image would clamp it away entirely).
    std::vector<f32> checker(static_cast<size_t>(hr.w) * hr.h * 4, 1.0f);
    for (u32 y = 0; y < hr.h; ++y) {
        for (u32 x = 0; x < hr.w; ++x) {
            const f32 v = ((x / 2 + y / 2) % 2) ? 0.4f : 0.05f;
            for (u32 c = 0; c < 3; ++c) checker[(static_cast<size_t>(y) * hr.w + x) * 4 + c] = v;
        }
    }
    auto frame = [&](bool taa, bool bloom, f32 hdr) {
        s.volume.taa_enabled = taa;
        s.volume.bloom_enabled = bloom;
        hr.prepare(hdr, hr.depth_at(5.0f), hdr < 1.0f ? &checker : nullptr); // geometry, not sky
        hr.run([&] { REQUIRE(hr.postfx.execute_all(*hr.device, *hr.cmd, s, hr.inputs).has_value()); });
        return hr.ldr();
    };
    (void)frame(true, true, 8.0f); // bright history
    const auto plain = frame(false, false, 0.1f);
    // Re-enabled TAA starts from this frame instead of blending the bright frame from before.
    const auto again = frame(true, false, 0.1f);
    CHECK(max_channel_diff(again, plain, {0, 1, 2}) <= 1);
    hr.finish();
}

namespace {

f32 ldr_luma(const std::vector<yr::u8>& px, size_t pixel) {
    return 0.2126f * px[pixel * 4] + 0.7152f * px[pixel * 4 + 1] + 0.0722f * px[pixel * 4 + 2];
}

} // namespace

TEST_CASE("G08 auto exposure: tunnel to daylight converges monotonically, asymmetric, outlier robust",
          "[postfx][vulkan][g08][ae]") {
    G08Harness hr;
    if (!hr.init(96, 64)) return;
    auto s = neutral_settings();
    s.auto_exposure_enabled = true;
    s.adaptation_speed_up = 3.0f;
    s.adaptation_speed_down = 1.0f;
    auto step = [&](f32 hdr, const std::vector<f32>* img = nullptr) {
        s.adapt_time_seconds += 1.0f / 30.0f;
        hr.prepare(hdr, 0.5f, img);
        hr.run([&] { REQUIRE(hr.postfx.execute_tonemap_agx(*hr.device, *hr.cmd, s, hr.inputs).has_value()); });
        return ldr_luma(hr.ldr(), 0);
    };
    auto phase = [&](f32 hdr, int frames) {
        std::vector<f32> seq;
        for (int i = 0; i < frames; ++i) seq.push_back(step(hdr));
        return seq;
    };
    // 0.08 / 8.0 HDR stay inside the default metering range (min_ev -4 .. max_ev 8).
    (void)phase(0.08f, 90);                     // settle in the tunnel
    const auto bright = phase(8.0f, 90);        // drive out into daylight
    const auto dark = phase(0.08f, 150);        // and back in
    auto monotonic = [](const std::vector<f32>& seq, bool decreasing) {
        for (size_t i = 1; i < seq.size(); ++i) {
            if (decreasing ? seq[i] > seq[i - 1] + 0.5f : seq[i] < seq[i - 1] - 0.5f) return false;
        }
        return true;
    };
    auto frames_to_settle = [](const std::vector<f32>& seq) {
        const f32 target = seq.back();
        const f32 band = std::abs(seq.front() - target) * 0.1f;
        size_t i = seq.size();
        while (i > 0 && std::abs(seq[i - 1] - target) <= band) --i;
        return i;
    };
    INFO("bright " << bright.front() << " -> " << bright.back() << " dark " << dark.front() << " -> " << dark.back());
    CHECK(bright.front() > bright.back() + 30.0f); // glare first, then adapts down
    CHECK(dark.front() < dark.back() - 30.0f);     // black first, then opens up
    CHECK(monotonic(bright, true));                // no overshoot / pumping
    CHECK(monotonic(dark, false));
    CHECK(std::abs(bright.back() - dark.back()) < 20.0f);
    CHECK(frames_to_settle(bright) < frames_to_settle(dark)); // light adaptation is faster

    // 1% of the frame at 5000 (sun glints) barely moves the metered exposure.
    std::vector<f32> glints(static_cast<size_t>(96) * 64 * 4, 0.5f);
    for (size_t p = 50; p < 96u * 64u; p += 100) {
        for (int c = 0; c < 3; ++c) glints[p * 4 + c] = 5000.0f;
    }
    for (size_t i = 3; i < glints.size(); i += 4) glints[i] = 1.0f;
    f32 plain = 0.0f;
    for (int i = 0; i < 90; ++i) plain = step(0.5f);
    f32 with_glints = 0.0f;
    for (int i = 0; i < 90; ++i) with_glints = step(0.0f, &glints);
    INFO("plain=" << plain << " glints=" << with_glints);
    CHECK(std::abs(plain - with_glints) < 3.0f);
    hr.finish();
}


TEST_CASE("G08 cinematic pipelines compile lazily: none at boot, created on first enable, kept across toggles",
          "[postfx][vulkan][g08][lazy]") {
    G08Harness hr;
    if (!hr.init(96, 64)) return;
    auto off = neutral_settings();
    const auto img = spot_image(96, 64);
    hr.prepare(0.0f, hr.depth_at(8.0f), &img);

    // Default (off): nothing is compiled at boot or by a disabled frame, output is the plain tonemap.
    CHECK_FALSE(hr.postfx.dof_pipelines_ready());
    CHECK_FALSE(hr.postfx.motion_blur_pipelines_ready());
    hr.run([&] { REQUIRE(hr.postfx.execute_all(*hr.device, *hr.cmd, off, hr.inputs).has_value()); });
    CHECK_FALSE(hr.postfx.dof_pipelines_ready());
    CHECK_FALSE(hr.postfx.motion_blur_pipelines_ready());
    const auto base = hr.ldr();
    hr.run([&] { REQUIRE(hr.postfx.execute_all(*hr.device, *hr.cmd, off, hr.inputs).has_value()); });
    CHECK(hr.ldr() == base);

    // Enable DoF only: DoF pipelines appear, motion blur stays uncompiled.
    auto dof = off;
    dof.volume.dof_enabled = true;
    dof.volume.focus_distance_m = 0.278f;
    dof.volume.aperture_f_stop = 1.4f;
    hr.run([&] { REQUIRE(hr.postfx.execute_all(*hr.device, *hr.cmd, dof, hr.inputs).has_value()); });
    CHECK(hr.postfx.dof_pipelines_ready());
    CHECK_FALSE(hr.postfx.motion_blur_pipelines_ready());
    CHECK(hr.postfx.dof_output().is_valid());
    CHECK(hr.ldr() != base);

    // Motion blur on top (shutter > 0), then everything off again and on again.
    auto both = dof;
    both.volume.motion_blur_enabled = true;
    both.volume.shutter_angle_deg = 180.0f;
    hr.run([&] { REQUIRE(hr.postfx.execute_all(*hr.device, *hr.cmd, both, hr.inputs).has_value()); });
    CHECK(hr.postfx.motion_blur_pipelines_ready());

    hr.run([&] { REQUIRE(hr.postfx.execute_all(*hr.device, *hr.cmd, off, hr.inputs).has_value()); });
    CHECK(hr.ldr() == base); // disabling again restores the bit-identical default image
    hr.run([&] { REQUIRE(hr.postfx.execute_all(*hr.device, *hr.cmd, dof, hr.inputs).has_value()); });
    CHECK(hr.ldr() != base);
    hr.finish();
}

TEST_CASE("G08 lazy cinematic compile failure is remembered: frame succeeds, effect skipped, no retry",
          "[postfx][vulkan][g08][lazy]") {
    G08Harness hr;
    if (!hr.init(96, 64)) return;
    auto off = neutral_settings();
    const auto img = spot_image(96, 64);
    hr.prepare(0.0f, hr.depth_at(8.0f), &img);
    hr.run([&] { REQUIRE(hr.postfx.execute_all(*hr.device, *hr.cmd, off, hr.inputs).has_value()); });
    const auto base = hr.ldr();

    auto both = off;
    both.volume.dof_enabled = true;
    both.volume.focus_distance_m = 0.278f;
    both.volume.aperture_f_stop = 1.4f;
    both.volume.motion_blur_enabled = true;
    both.volume.shutter_angle_deg = 180.0f;

    hr.postfx.set_cinema_compile_failure_for_testing(true, true);
    for (int i = 0; i < 2; ++i) {
        hr.run([&] { REQUIRE(hr.postfx.execute_all(*hr.device, *hr.cmd, both, hr.inputs).has_value()); });
        CHECK_FALSE(hr.postfx.dof_pipelines_ready());
        CHECK_FALSE(hr.postfx.motion_blur_pipelines_ready());
        CHECK(hr.ldr() == base); // both effects skipped: the default image
    }

    // Failure is sticky: with the fault cleared the effects are still not retried.
    hr.postfx.set_cinema_compile_failure_for_testing(false, false);
    hr.run([&] { REQUIRE(hr.postfx.execute_all(*hr.device, *hr.cmd, both, hr.inputs).has_value()); });
    CHECK_FALSE(hr.postfx.dof_pipelines_ready());
    CHECK_FALSE(hr.postfx.motion_blur_pipelines_ready());
    CHECK(hr.ldr() == base);
    hr.finish();
}

TEST_CASE("G08 lazy compile failure is per effect: failed DoF does not block motion blur",
          "[postfx][vulkan][g08][lazy]") {
    G08Harness hr;
    if (!hr.init(96, 64)) return;
    auto s = neutral_settings();
    const auto img = spot_image(96, 64);
    hr.prepare(0.0f, hr.depth_at(8.0f), &img);
    s.volume.dof_enabled = true;
    s.volume.motion_blur_enabled = true;
    s.volume.shutter_angle_deg = 180.0f;
    hr.postfx.set_cinema_compile_failure_for_testing(true, false);
    hr.run([&] { REQUIRE(hr.postfx.execute_all(*hr.device, *hr.cmd, s, hr.inputs).has_value()); });
    CHECK_FALSE(hr.postfx.dof_pipelines_ready());
    CHECK(hr.postfx.motion_blur_pipelines_ready());
    hr.finish();
}
