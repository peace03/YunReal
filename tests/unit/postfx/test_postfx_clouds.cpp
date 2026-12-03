// ECR-G07 acceptance (PostFX side): T4 aerial perspective LUT, T6 cloud coverage extremes, T7 1/4
// trace + Bayer temporal reprojection vs the full-resolution reference. The PbrPipeline produces
// the atmosphere frame exactly as the runtime does; every case ends with zero validation errors.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/postfx_passes.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

namespace {

using yr::f32;
using yr::u32;
using yr::u8;

constexpr f32 kNear = 1.0f;
constexpr f32 kFar = 60000.0f;

std::array<f32, 16> to_array(const yr::Mat4& m) {
    std::array<f32, 16> out{};
    std::memcpy(out.data(), glm::value_ptr(m), sizeof(out));
    return out;
}

yr::ecs::SkyAtmosphere sky_with(bool dynamic, bool clouds, f32 coverage = 0.6f) {
    yr::ecs::SkyAtmosphere s{};
    s.dynamic_sky = dynamic;
    s.cloud_enabled = clouds;
    s.cloud_coverage = coverage;
    return s;
}

struct CloudHarness {
    u32 w = 0;
    u32 h = 0;
    std::unique_ptr<yr::rhi::IRhiDevice> device;
    yr::render::PbrPipeline pbr;
    yr::render::PostFxPipeline postfx;
    yr::render::PostFxInputs inputs{};
    yr::Mat4 proj{1.0f};
    yr::Mat4 prev_vp{1.0f};
    bool has_prev = false;
    std::vector<yr::rhi::TextureHandle> owned;

    bool init(u32 width, u32 height) {
        auto dev = yr::rhi::create_rhi_device(
            {.backend = yr::rhi::BackendKind::Vulkan, .headless = true, .enable_validation = true});
        if (!dev) {
            WARN("Skipping ECR-G07 cloud test: " << dev.error().message);
            return false;
        }
        device = std::move(*dev);
        REQUIRE(pbr.initialize(*device, {.shadow_map_resolution = 256, .ibl_env_size = 32, .enable_gtao = false,
                                         .enable_csm = false})
                    .has_value());
        REQUIRE(postfx.initialize(*device, width, height).has_value());
        make_targets(width, height);
        return true;
    }

    void make_targets(u32 width, u32 height) {
        for (auto t : owned) device->destroy_texture(t);
        owned.clear();
        w = width;
        h = height;
        auto make = [&](const yr::rhi::TextureDesc& d) {
            auto t = device->create_texture(d);
            REQUIRE(t.has_value());
            owned.push_back(*t);
            return *t;
        };
        inputs.hdr_lit = make({.width = w, .height = h, .format = yr::rhi::Format::RGBA16_FLOAT, .render_target = true,
                               .uav = true});
        inputs.depth = make({.width = w, .height = h, .format = yr::rhi::Format::D32_FLOAT, .render_target = true});
        proj = glm::perspectiveRH_ZO(glm::radians(60.0f), static_cast<f32>(w) / static_cast<f32>(h), kNear, kFar);
        has_prev = false;
    }

    void resize(u32 width, u32 height) {
        device->wait_idle();
        REQUIRE(postfx.resize(*device, width, height).has_value());
        make_targets(width, height);
    }

    /// Camera at 2 m looking `pitch_deg` up, `yaw_deg` around +Y.
    void set_camera(f32 yaw_deg, f32 pitch_deg = 35.0f) {
        const yr::Vec3 eye(0.0f, 2.0f, 0.0f);
        const f32 y = glm::radians(yaw_deg), p = glm::radians(pitch_deg);
        const yr::Vec3 fwd(std::sin(y) * std::cos(p), std::sin(p), -std::cos(y) * std::cos(p));
        const yr::Mat4 vp = proj * glm::lookAtRH(eye, eye + fwd, yr::Vec3(0.0f, 1.0f, 0.0f));
        auto& c = inputs.camera;
        c.view_proj = to_array(vp);
        c.prev_view_proj = to_array(has_prev ? prev_vp : vp);
        c.inv_view_proj = to_array(glm::inverse(vp));
        c.position = {eye.x, eye.y, eye.z};
        c.near_plane = kNear;
        c.far_plane = kFar;
        c.width = w;
        c.height = h;
        prev_vp = vp;
        has_prev = true;
    }

    /// Standard-Z depth of a surface `dist_m` straight ahead (1 = sky).
    [[nodiscard]] f32 depth_at(f32 dist_m) const {
        const yr::Vec4 clip = proj * yr::Vec4(0.0f, 0.0f, -dist_m, 1.0f);
        return clip.z / clip.w;
    }

    /// One frame: clear HDR to `grey` and depth to `depth`, atmosphere LUTs + clouds, sky pass.
    std::vector<f32> frame(const yr::ecs::SkyAtmosphere& sky, f32 depth, f32 grey = 0.5f, f32 aerial = 1.0f,
                           bool reference = false) {
        REQUIRE(pbr.set_atmosphere(*device, {.sky = sky, .sun_direction = {0.5f, 0.45f, -0.6f},
                                             .camera_position = inputs.camera.position})
                    .has_value());
        yr::render::PostFxSettings s{};
        s.sun_direction = {0.5f, 0.45f, -0.6f};
        s.aerial_perspective_strength = aerial;
        s.cloud_full_res_reference = reference;
        s.atmosphere = pbr.atmosphere_frame();
        auto c = device->create_command_list();
        REQUIRE(c.has_value());
        auto& cmd = **c;
        cmd.begin();
        cmd.begin_render_pass({.color_targets = {inputs.hdr_lit},
                               .clear_colors = {yr::rhi::ClearColor{.rgba = {grey, grey, grey, 1.0f}}},
                               .depth_target = inputs.depth,
                               .depth_clear_value = depth,
                               .width = w,
                               .height = h});
        cmd.end_render_pass();
        REQUIRE(pbr.render_atmosphere(*device, cmd, inputs.camera).has_value());
        REQUIRE(postfx.execute_sky(*device, cmd, s, inputs).has_value());
        cmd.end();
        REQUIRE(device->submit(cmd).has_value());
        device->wait_idle();
        inputs.camera.prev_view_proj = inputs.camera.view_proj; // a static camera next frame
        auto bytes = device->readback_texture(inputs.hdr_lit);
        REQUIRE(bytes.has_value());
        std::vector<f32> out(bytes->size() / 2);
        for (size_t i = 0; i < out.size(); ++i) {
            yr::u16 v = 0;
            std::memcpy(&v, bytes->data() + i * 2, 2);
            REQUIRE((v & 0x7C00u) != 0x7C00u);
            out[i] = glm::unpackHalf1x16(v);
        }
        return out;
    }

    void finish() {
        device->wait_idle();
        postfx.destroy(*device);
        pbr.destroy(*device);
        for (auto t : owned) device->destroy_texture(t);
        device->wait_idle();
        REQUIRE(device->validation_error_count() == 0);
    }
};

yr::asset::ImageRgba8 to_ldr(const std::vector<f32>& hdr, u32 w, u32 h) {
    yr::asset::ImageRgba8 img{.width = w, .height = h, .pixels = std::vector<u8>(static_cast<size_t>(w) * h * 4, 255)};
    for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i) {
        for (size_t c = 0; c < 3; ++c) {
            const f32 x = std::max(hdr[i * 4 + c], 0.0f) * 0.25f;
            img.pixels[i * 4 + c] = static_cast<u8>(std::lround(std::pow(x / (1.0f + x), 1.0f / 2.2f) * 255.0f));
        }
    }
    return img;
}

double flip_mean(const std::vector<f32>& a, const std::vector<f32>& b, u32 w, u32 h) {
    auto r = yr::ai_bridge::compare_images_rgba8(to_ldr(a, w, h), to_ldr(b, w, h));
    REQUIRE(r.has_value());
    return r->flip_mean;
}

/// Exact equality without Catch printing every texel on failure.
bool same(const std::vector<f32>& a, const std::vector<f32>& b) { return a == b; }

double mean_abs_diff(const std::vector<f32>& a, const std::vector<f32>& b) {
    double sum = 0.0;
    for (size_t i = 0; i < a.size(); ++i) sum += std::abs(a[i] - b[i]);
    return sum / static_cast<double>(a.size());
}

} // namespace

TEST_CASE("ECR-G07 T4: aerial perspective LUT is near-identity, monotonic and strength-gated", "[postfx][atmosphere]") {
    CloudHarness hx;
    if (!hx.init(64, 48)) return;
    hx.set_camera(0.0f, 0.0f);
    const auto sky = sky_with(true, false);
    std::vector<f32> grey(static_cast<size_t>(64) * 48 * 4, 0.5f);
    for (size_t i = 3; i < grey.size(); i += 4) grey[i] = 1.0f;
    const auto centre_rgb_delta = [&](const std::vector<f32>& img) {
        const size_t i = (static_cast<size_t>(24) * 64 + 32) * 4;
        return std::max({std::abs(img[i] - 0.5f), std::abs(img[i + 1] - 0.5f), std::abs(img[i + 2] - 0.5f)});
    };
    CHECK(centre_rgb_delta(hx.frame(sky, hx.depth_at(2.0f))) < 1.0f / 255.0f);
    f32 prev = 0.0f;
    for (f32 d : {300.0f, 2000.0f, 8000.0f, 25000.0f}) {
        const f32 delta = centre_rgb_delta(hx.frame(sky, hx.depth_at(d)));
        INFO("distance " << d);
        CHECK(delta > prev);
        prev = delta;
    }
    CHECK(same(hx.frame(sky, hx.depth_at(8000.0f), 0.5f, 0.0f), grey));
    hx.finish();
}

TEST_CASE("ECR-G07 T6: coverage 0 equals clouds off, coverage 1 changes only the sky", "[postfx][clouds]") {
    CloudHarness hx;
    if (!hx.init(64, 48)) return;
    hx.set_camera(0.0f);
    const auto sky_off = hx.frame(sky_with(false, false), 1.0f);
    const auto sky_cov0 = hx.frame(sky_with(false, true, 0.0f), 1.0f);
    CHECK(mean_abs_diff(sky_off, sky_cov0) < 1e-4);
    const auto sky_cov1 = hx.frame(sky_with(false, true, 1.0f), 1.0f);
    CHECK(mean_abs_diff(sky_off, sky_cov1) > 0.05);
    const f32 ground = hx.depth_at(50.0f);
    CHECK(same(hx.frame(sky_with(false, true, 1.0f), ground), hx.frame(sky_with(false, false), ground)));
    hx.finish();
}

TEST_CASE("ECR-G07 T7: 1/4 trace + Bayer reprojection converges to the full-res reference", "[postfx][clouds]") {
    constexpr u32 kW = 128, kH = 96;
    CloudHarness q, ref;
    if (!q.init(kW, kH)) return;
    REQUIRE(ref.init(kW, kH));
    const auto sky = sky_with(true, true, 0.6f);
    const auto settle = [&](CloudHarness& hx, bool reference, f32 depth) {
        std::vector<f32> img;
        for (u32 i = 0; i < 16u; ++i) img = hx.frame(sky, depth, 0.5f, 1.0f, reference);
        return img;
    };
    q.set_camera(0.0f);
    ref.set_camera(0.0f);
    const auto q16 = settle(q, false, 1.0f);
    const auto r16 = settle(ref, true, 1.0f);
    const double static_err = flip_mean(q16, r16, kW, kH);
    INFO("static FLIP " << static_err);
    CHECK(static_err < 0.05);

    // 10 deg yaw: one frame later the reprojected history must not ghost.
    q.set_camera(10.0f);
    ref.set_camera(10.0f);
    const auto q_yaw = q.frame(sky, 1.0f);
    const auto r_yaw = settle(ref, true, 1.0f);
    const double yaw_err = flip_mean(q_yaw, r_yaw, kW, kH);
    const double stale_err = flip_mean(q16, r_yaw, kW, kH);
    INFO("yaw FLIP " << yaw_err << " stale " << stale_err);
    CHECK(yaw_err < 0.08);
    CHECK(yaw_err < stale_err);

    // Disocclusion: geometry covered the view for 16 frames, then the sky opens up.
    settle(q, false, q.depth_at(30.0f));
    const auto q_open = q.frame(sky, 1.0f);
    const double open_err = flip_mean(q_open, r_yaw, kW, kH);
    INFO("disocclusion FLIP " << open_err);
    CHECK(open_err < 0.08);

    // Resize drops the history: the first frame matches a fresh pipeline's first frame.
    q.resize(96, 64);
    q.set_camera(10.0f);
    const auto q_resized = q.frame(sky, 1.0f);
    CloudHarness fresh;
    REQUIRE(fresh.init(96, 64));
    fresh.set_camera(10.0f);
    CHECK(same(fresh.frame(sky, 1.0f), q_resized));
    fresh.finish();
    q.finish();
    ref.finish();
}
