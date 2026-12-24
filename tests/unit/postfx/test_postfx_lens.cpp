// Phase H-b lens droplets pass: off or empty = no pipeline, no dispatch, bit-identical output; on =
// the background bends inside drops, dust darkens, results repeat, validation clean.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/render/postfx_passes.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <glm/gtc/packing.hpp>

#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

namespace {

using namespace yr;
constexpr u32 kW = 256;
constexpr u32 kH = 144;

struct LensRig {
    std::unique_ptr<rhi::IRhiDevice> device;
    std::unique_ptr<rhi::IRhiCommandList> cmd;
    render::PostFxPipeline postfx;
    render::PostFxInputs inputs{};
    render::PostFxSettings settings{};
    std::vector<rhi::TextureHandle> owned;

    rhi::TextureHandle make(const rhi::TextureDesc& d) {
        auto t = device->create_texture(d);
        REQUIRE(t.has_value());
        owned.push_back(*t);
        return *t;
    }
    bool init() {
        auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true, .enable_validation = true});
        if (!dev) return false;
        device = std::move(*dev);
        REQUIRE(postfx.initialize(*device, kW, kH).has_value());
        auto c = device->create_command_list();
        REQUIRE(c.has_value());
        cmd = std::move(*c);
        inputs.camera.width = kW;
        inputs.camera.height = kH;
        inputs.hdr_lit = make({.width = kW, .height = kH, .format = rhi::Format::RGBA16_FLOAT, .render_target = true, .uav = true});
        inputs.depth = make({.width = kW, .height = kH, .format = rhi::Format::D32_FLOAT, .render_target = true});
        inputs.velocity = make({.width = kW, .height = kH, .format = rhi::Format::RG16_FLOAT, .render_target = true});
        inputs.out_ldr_lit = make({.width = kW, .height = kH, .format = rhi::Format::RGBA8_UNORM, .render_target = true});
        settings.volume.taa_enabled = false;
        settings.volume.bloom_enabled = false;
        settings.volume.volumetric_fog_enabled = false;
        settings.vignette_intensity = 0.0f;
        cmd->begin();
        cmd->begin_render_pass({.color_targets = {inputs.hdr_lit, inputs.velocity},
                                .clear_colors = {rhi::ClearColor{}, rhi::ClearColor{}},
                                .depth_target = inputs.depth, .depth_clear_value = 0.5f,
                                .width = kW, .height = kH, .debug_name = "LensClear"});
        cmd->end_render_pass();
        submit();
        std::vector<u16> px(static_cast<usize>(kW) * kH * 4u); // stripes: any refraction moves them
        for (u32 y = 0; y < kH; ++y) {
            for (u32 x = 0; x < kW; ++x) {
                const f32 v = ((x / 6u + y / 6u) % 2u) != 0u ? 0.8f : 0.1f;
                for (u32 k = 0; k < 4u; ++k) px[(static_cast<usize>(y) * kW + x) * 4u + k] = glm::packHalf1x16(k == 3u ? 1.0f : v);
            }
        }
        REQUIRE(device->upload_texture(inputs.hdr_lit, std::span(reinterpret_cast<const u8*>(px.data()), px.size() * 2u)).has_value());
        return true;
    }
    void submit() {
        cmd->end();
        REQUIRE(device->submit(*cmd).has_value());
    }
    std::vector<u8> frame() {
        cmd->begin();
        REQUIRE(postfx.execute_tonemap_agx(*device, *cmd, settings, inputs).has_value());
        submit();
        auto b = device->readback_texture(inputs.out_ldr_lit);
        REQUIRE(b.has_value());
        return *b;
    }
    void finish() {
        device->wait_idle();
        postfx.destroy(*device);
        for (auto t : owned) device->destroy_texture(t);
        CHECK(device->validation_error_count() == 0u);
    }
};

bool same(const std::vector<u8>& a, const std::vector<u8>& b) { return a == b; }

f64 changed(const std::vector<u8>& a, const std::vector<u8>& b) {
    usize n = 0;
    for (usize i = 0; i < a.size(); i += 4u) {
        n += std::abs(int(a[i]) - int(b[i])) > 6 || std::abs(int(a[i + 2u]) - int(b[i + 2u])) > 6 ? 1u : 0u;
    }
    return static_cast<f64>(n) / static_cast<f64>(a.size() / 4u);
}

f64 mean(const std::vector<u8>& a) {
    f64 s = 0.0;
    for (usize i = 0; i < a.size(); i += 4u) s += a[i] + a[i + 1u] + a[i + 2u];
    return s / static_cast<f64>(a.size());
}

} // namespace

TEST_CASE("Lens droplets: off, or on with a clean lens, is bit-identical", "[postfx][vulkan][lens]") {
    LensRig r;
    if (!r.init()) SKIP("Vulkan unavailable");
    const auto base = r.frame();
    const u64 psos = r.device->pipeline_create_counters().created;
    r.settings.lens.wet = 1.0f; // not enabled: ignored
    CHECK(same(r.frame(), base));
    CHECK(r.device->pipeline_create_counters().created == psos);
    r.settings.lens = {.enabled = true};
    CHECK(same(r.frame(), base));
    r.settings.lens = {.enabled = true, .wet = 1.0f, .life_s = 4.0f};
    CHECK_FALSE(same(r.frame(), base));
    r.settings.lens = {};
    CHECK(same(r.frame(), base));
    r.finish();
}

TEST_CASE("Lens droplets: rain, splash and dust change the image as asked", "[postfx][vulkan][lens]") {
    LensRig r;
    if (!r.init()) SKIP("Vulkan unavailable");
    const auto base = r.frame();
    r.settings.lens = {.enabled = true, .wet = 0.25f, .life_s = 7.0f, .flow = 1.0f, .trickle = 0.2f};
    const f64 light = changed(r.frame(), base);
    r.settings.lens.wet = 1.0f;
    r.settings.lens.trickle = 0.55f;
    const auto heavy_img = r.frame();
    const f64 heavy = changed(heavy_img, base);
    INFO("light " << light << " heavy " << heavy);
    CHECK(light > 0.005);
    CHECK(heavy > light);
    CHECK(heavy < 0.8); // the scene stays readable
    CHECK(same(r.frame(), heavy_img));
    // No refraction, blur or highlight: drops are invisible.
    r.settings.lens.refraction = 0.0f;
    r.settings.lens.blur = 0.0f;
    r.settings.lens.highlight = 0.0f;
    CHECK(changed(r.frame(), base) < heavy * 0.35);

    r.settings.lens = {.enabled = true, .splash = 1.0f, .trickle = 0.75f, .splash_seed = 1u};
    const auto splash = r.frame();
    CHECK(changed(splash, base) > 0.05);
    r.settings.lens.splash_seed = 2u;
    CHECK_FALSE(same(r.frame(), splash));

    r.settings.lens = {.enabled = true, .dust = 1.0f, .dust_seed = 1u};
    const auto dust = r.frame();
    CHECK(changed(dust, base) > 0.03);
    INFO("mean " << mean(base) << " dust " << mean(dust));
    r.finish();
}
