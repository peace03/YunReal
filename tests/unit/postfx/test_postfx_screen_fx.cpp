// Phase I-4 screen effects pass on a synthetic image: an idle frame does nothing, a pixel no effect
// reaches keeps its bytes, reveal ends are exact, refraction stays in its rect, validation clean.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/surface_fx.hpp"
#include "yunreal/render/screen_fx.hpp"

#include <functional>
#include <vector>

namespace {

using namespace yr;
constexpr u32 kW = 192;
constexpr u32 kH = 108;
using Image = std::vector<u8>;

struct Rig {
    std::unique_ptr<rhi::IRhiDevice> device;
    render::ScreenFxPass pass;
    rhi::TextureHandle target{};
    rhi::TextureHandle ui{}; ///< the image a UI was drawn on
    Image scene;

    bool init() {
        auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true, .enable_validation = true});
        if (!dev) return false;
        device = std::move(*dev);
        for (rhi::TextureHandle* t : {&target, &ui}) {
            auto r = device->create_texture({.width = kW, .height = kH, .format = rhi::Format::RGBA8_UNORM, .render_target = true});
            REQUIRE(r.has_value());
            *t = *r;
        }
        scene.resize(static_cast<usize>(kW) * kH * 4u);
        for (u32 y = 0; y < kH; ++y) {
            for (u32 x = 0; x < kW; ++x) {
                const u8 v = ((x / 5u + y / 5u) % 2u) != 0u ? 200 : 30;
                const usize i = (static_cast<usize>(y) * kW + x) * 4u;
                scene[i] = v;
                scene[i + 1u] = static_cast<u8>(v / 2);
                scene[i + 2u] = static_cast<u8>(x);
                scene[i + 3u] = 255;
            }
        }
        return true;
    }
    void commands(const std::function<void(rhi::IRhiCommandList&)>& f) {
        auto cmd = device->create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        f(**cmd);
        (*cmd)->end();
        REQUIRE(device->submit(**cmd).has_value());
    }
    Image run(const render::ScreenFxFrame& f, const render::ScreenFxInputs& extra = {}) {
        REQUIRE(device->upload_texture(target, scene).has_value());
        commands([&](rhi::IRhiCommandList& cmd) {
            render::ScreenFxInputs in = extra;
            in.target = target;
            REQUIRE(pass.record(*device, cmd, f, in, true).has_value());
        });
        auto r = device->readback_texture(target);
        REQUIRE(r.has_value());
        return *r;
    }
    void finish() {
        device->wait_idle();
        pass.destroy(*device);
        device->destroy_texture(target);
        device->destroy_texture(ui);
        CHECK(device->validation_error_count() == 0u);
    }
};

f64 changed(const Image& a, const Image& b) {
    usize n = 0;
    for (usize i = 0; i < a.size(); i += 4u) n += (a[i] != b[i] || a[i + 1u] != b[i + 1u] || a[i + 2u] != b[i + 2u]) ? 1u : 0u;
    return static_cast<f64>(n) / static_cast<f64>(a.size() / 4u);
}

render::ScreenFxFrame reveal(f32 progress, u32 mask, u32 cover = 0) {
    const auto t = ecs::fx_threshold(progress, 0.05f);
    render::ScreenFxFrame f;
    f.reveal = {.enabled = true, .threshold = t.t, .band = t.band, .mask = mask, .cover = cover, .cover_color = {1.0f, 0.0f, 0.0f}};
    return f;
}

} // namespace

TEST_CASE("Screen effects: an idle frame creates nothing and keeps the image", "[postfx][vulkan][fx]") {
    Rig r;
    if (!r.init()) SKIP("Vulkan unavailable");
    const u64 psos = r.device->pipeline_create_counters().created;
    CHECK((r.run({}) == r.scene));
    CHECK_FALSE(r.pass.initialized());
    CHECK(r.device->pipeline_create_counters().created == psos);
    r.finish();
}

TEST_CASE("Screen effects: reveal runs from the exact cover to the exact image", "[postfx][vulkan][fx]") {
    Rig r;
    if (!r.init()) SKIP("Vulkan unavailable");
    for (const u32 mask : {0u, 2u, 3u}) {
        INFO("mask " << mask);
        const Image covered = r.run(reveal(0.0f, mask));
        usize red = 0;
        for (usize i = 0; i < covered.size(); i += 4u) red += covered[i] == 255u && covered[i + 1u] == 0u && covered[i + 2u] == 0u;
        CHECK(red == covered.size() / 4u);
        CHECK((r.run(reveal(1.0f, mask)) == r.scene));
        f64 last = 1.0;
        for (const f32 p : {0.25f, 0.5f, 0.75f}) {
            const f64 c = changed(r.run(reveal(p, mask)), r.scene);
            CHECK(c < last);
            CHECK(c > 0.0);
            last = c;
        }
    }
    // Snapshot cover: with nothing frozen the plain colour, then the frozen image (another size too).
    CHECK(changed(r.run(reveal(0.0f, 0, 1)), r.scene) == 1.0);
    REQUIRE(r.device->upload_texture(r.target, r.scene).has_value());
    r.commands([&](rhi::IRhiCommandList& cmd) { REQUIRE(r.pass.capture_snapshot(*r.device, cmd, r.target).has_value()); });
    CHECK((r.run(reveal(0.0f, 0, 1)) == r.scene));
    auto small = r.device->create_texture({.width = 2, .height = 2, .format = rhi::Format::RGBA8_UNORM, .render_target = true});
    REQUIRE(small.has_value());
    REQUIRE(r.device->upload_texture(*small, std::vector<u8>{0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255, 0, 255}).has_value());
    r.commands([&](rhi::IRhiCommandList& cmd) { REQUIRE(r.pass.capture_snapshot(*r.device, cmd, *small).has_value()); });
    const Image green = r.run(reveal(0.0f, 0, 1));
    CHECK((green[0] == 0u && green[1] == 255u && green[green.size() - 3u] == 255u)); // stretched to the last texel
    r.pass.drop_snapshot(*r.device);
    CHECK_FALSE(r.pass.has_snapshot());
    r.finish(); // the retired snapshot is freed here
    r.device->destroy_texture(*small);
}

TEST_CASE("Screen effects: refraction bends only where it should", "[postfx][vulkan][fx]") {
    Rig r;
    if (!r.init()) SKIP("Vulkan unavailable");
    for (const u32 kind : {0u, 1u, 2u}) {
        INFO("kind " << kind);
        render::ScreenFxFrame f;
        f.distortion = {.enabled = true, .kind = kind, .strength = 1.0f, .time = 1.0f, .rect = {0.0f, 0.0f, 0.5f, 1.0f}, .softness = 0.0f};
        const Image img = r.run(f);
        usize left = 0;
        usize right = 0;
        for (u32 y = 0; y < kH; ++y) {
            for (u32 x = 0; x < kW; ++x) {
                const usize i = (static_cast<usize>(y) * kW + x) * 4u;
                (x < kW / 2u ? left : right) += img[i] != r.scene[i] || img[i + 2u] != r.scene[i + 2u];
            }
        }
        CHECK(left > static_cast<usize>(kW) * kH / 20u);
        CHECK(right == 0u);
        CHECK((r.run(f) == img)); // same input, same image
    }
    render::ScreenFxFrame ring;
    ring.ring_count = 1;
    ring.rings[0] = {.center = {0.5f, 0.5f}, .radius = 0.25f, .width = 0.08f, .strength = 0.05f};
    const Image img = r.run(ring);
    const auto at = [&](u32 x, u32 y) { return (static_cast<usize>(y) * kW + x) * 4u; };
    CHECK(changed(img, r.scene) > 0.02);
    CHECK(changed(img, r.scene) < 0.5);
    for (const usize i : {at(kW / 2u, kH / 2u), at(2, 2), at(kW - 3u, kH - 3u)}) CHECK(img[i] == r.scene[i]); // inside, outside
    r.finish();
}

TEST_CASE("Screen effects: the UI layer reveals over the image below it", "[postfx][vulkan][fx]") {
    Rig r;
    if (!r.init()) SKIP("Vulkan unavailable");
    const Image under(static_cast<usize>(kW) * kH * 4u, 77);
    REQUIRE(r.device->upload_texture(r.ui, under).has_value());
    const Image hidden = r.run(reveal(0.0f, 2), {.under = r.ui});
    CHECK(changed(hidden, under) == 0.0); // no UI: exactly the image below, no cover colour
    CHECK((r.run(reveal(1.0f, 2), {.under = r.ui}) == r.scene));
    REQUIRE(r.device->upload_texture(r.ui, r.scene).has_value());
    CHECK((r.run(reveal(0.5f, 2), {.under = r.ui}) == r.scene)); // nothing drawn: no glowing band either
    r.finish();
}
