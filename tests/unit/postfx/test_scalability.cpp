// Phase G4-c: hardware tiers, the dynamic resolution controller and the FSR1 upscaler.
#include "yunreal/render/scalability.hpp"
#include "yunreal/render/spatial_upscaler.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <utility>
#include <vector>

using namespace yr;
using namespace yr::render;

namespace {

rhi::DeviceCapabilities adapter(f64 gb, bool rt, bool integrated = false) {
    rhi::DeviceCapabilities c;
    c.adapter_name = "test";
    c.dedicated_vram_bytes = static_cast<u64>(gb * 1024.0 * 1024.0 * 1024.0);
    c.ray_query_supported = rt;
    c.integrated_gpu = integrated;
    return c;
}

} // namespace

TEST_CASE("Hardware tiers follow RT units, memory and integration", "[scalability]") {
    CHECK(classify_hardware(adapter(7.8, true)).tier == HardwareTier::High);
    CHECK(classify_hardware(adapter(6.0, true)).tier == HardwareTier::Medium);
    CHECK(classify_hardware(adapter(2.0, true)).tier == HardwareTier::Low);
    CHECK(classify_hardware(adapter(8.0, false)).tier == HardwareTier::Medium); // no RT never defaults to High
    CHECK(classify_hardware(adapter(4.0, false)).tier == HardwareTier::Low);
    CHECK(classify_hardware(adapter(15.9, true, true)).tier == HardwareTier::Low); // shared memory
    CHECK(classify_hardware(adapter(8.0, true)).hardware_rt);
    CHECK_FALSE(classify_hardware(adapter(8.0, false)).hardware_rt);
}

TEST_CASE("Emulated ray tracing adapters are recognised by name", "[scalability][rhi]") {
    for (const char* name : {"NVIDIA GeForce GTX 1060 6GB", "NVIDIA GeForce GTX 1660 Ti", "NVIDIA TITAN Xp",
                             "NVIDIA TITAN V", "Quadro P2000", "NVIDIA GeForce MX450"}) {
        CHECK(rhi::is_emulated_ray_tracing(0x10DEu, name));
    }
    for (const char* name : {"NVIDIA GeForce RTX 3070 Laptop GPU", "NVIDIA TITAN RTX", "Quadro RTX 4000", "NVIDIA GeForce RTX 2050"}) {
        CHECK_FALSE(rhi::is_emulated_ray_tracing(0x10DEu, name));
    }
    CHECK_FALSE(rhi::is_emulated_ray_tracing(0x1002u, "AMD Radeon RX 6600"));
}

TEST_CASE("scaled_extent keeps full size, stays even and bounded", "[scalability]") {
    CHECK(scaled_extent(1080, 1.0f) == 1080u);
    CHECK(scaled_extent(1081, 1.0f) == 1081u);
    CHECK(scaled_extent(1920, 0.67f) == 1286u);
    CHECK(scaled_extent(17, 0.5f) == 16u);
    CHECK(scaled_extent(8, 0.5f) == 8u);
    CHECK(scaled_extent(1080, std::nanf("")) == 1080u);
    for (const f32 s : kRenderScales) {
        if (s < 1.0f) CHECK(scaled_extent(1080, s) % 2u == 0u);
    }
}

TEST_CASE("Dynamic resolution settles under the budget without oscillating", "[scalability]") {
    DynamicResolution d;
    d.configure({.target_ms = 15.0f, .min_scale = 0.5f, .max_scale = 1.0f}, 1.0f);
    CHECK(d.scale() == 1.0f);
    // GPU model: 4 ms fixed + 24 ms at full size. 28 ms at 1.0; 14.7 ms at 0.67; 18.2 ms at 0.77.
    const auto gpu = [](f32 s) { return 4.0 + 24.0 * s * s; };
    for (int i = 0; i < 1200; ++i) d.update(gpu(d.scale()));
    CHECK(gpu(d.scale()) <= 15.0);
    const u32 settled = d.changes();
    CHECK(settled <= 3u);
    for (int i = 0; i < 2000; ++i) d.update(gpu(d.scale()));
    CHECK(d.changes() == settled);
    // Load goes away: back up to the top, one step at a time.
    for (int i = 0; i < 2000; ++i) d.update(3.0);
    CHECK(d.scale() == 1.0f);
}

TEST_CASE("Dynamic resolution ignores spikes, bad samples and respects its range", "[scalability]") {
    DynamicResolution d;
    d.configure({.target_ms = 15.0f, .min_scale = 0.67f, .max_scale = 0.85f}, 1.0f);
    CHECK(d.scale() == 0.85f);
    for (int i = 0; i < 300; ++i) d.update(i == 150 ? 120.0 : 10.0);
    CHECK(d.scale() == 0.85f);
    for (int i = 0; i < 100; ++i) d.update(i % 2 == 0 ? 0.0 : std::nan(""));
    CHECK(d.scale() == 0.85f);
    for (int i = 0; i < 3000; ++i) d.update(200.0);
    CHECK(d.scale() == 0.67f);
}

TEST_CASE("FSR1 upscaler keeps flat colour and edges at the output size", "[postfx][upscale][vulkan]") {
    auto created = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    REQUIRE(created.has_value());
    const auto dev = std::move(*created);
    constexpr u32 kSrcW = 64, kSrcH = 36, kDstW = 96, kDstH = 54;
    std::vector<u8> src(kSrcW * kSrcH * 4u);
    for (u32 y = 0; y < kSrcH; ++y) {
        for (u32 x = 0; x < kSrcW; ++x) {
            const u8 v = x < kSrcW / 2 ? 40 : 200;
            u8* p = &src[(y * kSrcW + x) * 4u];
            p[0] = v;
            p[1] = 90;
            p[2] = static_cast<u8>(255 - v);
            p[3] = 255;
        }
    }
    auto tex = dev->create_texture({.width = kSrcW, .height = kSrcH, .debug_name = "fsr_src"});
    REQUIRE(tex.has_value());
    REQUIRE(dev->upload_texture(*tex, src).has_value());
    SpatialUpscaler up;
    REQUIRE(up.initialize(*dev).has_value());
    auto cmd = dev->create_command_list();
    REQUIRE(cmd.has_value());
    (*cmd)->begin();
    REQUIRE(up.record(*dev, **cmd, *tex, kSrcW, kSrcH, kDstW, kDstH).has_value());
    (*cmd)->end();
    REQUIRE(dev->submit(**cmd).has_value());
    auto out = dev->readback_texture(up.output());
    REQUIRE(out.has_value());
    REQUIRE(out->size() == usize{kDstW} * kDstH * 4u);
    for (u32 y = 0; y < kDstH; ++y) {
        for (u32 x = 0; x < kDstW; ++x) {
            const u8* p = &(*out)[(y * kDstW + x) * 4u];
            REQUIRE(std::abs(int{p[1]} - 90) <= 1); // flat channel, borders included
            if (x + 3 < kDstW / 2) REQUIRE(std::abs(int{p[0]} - 40) <= 1);
            if (x > kDstW / 2 + 2) REQUIRE(std::abs(int{p[0]} - 200) <= 1);
        }
    }
    CHECK(dev->validation_error_count() == 0u);
    up.destroy(*dev);
}
