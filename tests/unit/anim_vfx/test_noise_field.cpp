// Item 211 (Phase E1): GPU noise field (FastNoise Lite HLSL port under Slang) vs yr::noise on the CPU.
#include "yunreal/render/noise_field.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace yr;

TEST_CASE("GpuNoiseField matches the CPU FastNoise Lite wrapper within 1e-4", "[noise][e1][vulkan]") {
    auto dev_res = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                           .enable_validation = true, .enable_gpu_timestamps = true});
    REQUIRE(dev_res.has_value());
    auto& device = *dev_res.value();
    render::GpuNoiseField field;
    REQUIRE(field.initialize(device).has_value());

    using noise::FractalType;
    using noise::NoiseType;
    struct Case {
        const char* name;
        noise::NoiseDesc desc;
    };
    const Case cases[] = {
        {"opensimplex2_fbm3", {.seed = 1337, .frequency = 0.01f, .fractal = FractalType::FBm, .octaves = 3}},
        {"opensimplex2s_ridged", {.seed = 9, .frequency = 0.03f, .type = NoiseType::OpenSimplex2S, .fractal = FractalType::Ridged}},
        {"perlin_fbm5", {.seed = 4, .frequency = 0.02f, .type = NoiseType::Perlin, .fractal = FractalType::FBm, .octaves = 5}},
        {"cellular_distance", {.seed = 77, .frequency = 0.05f, .type = NoiseType::Cellular}},
        {"value_cubic_pingpong", {.seed = 3, .frequency = 0.04f, .type = NoiseType::ValueCubic, .fractal = FractalType::PingPong}},
        {"value", {.seed = 5, .frequency = 0.08f, .type = NoiseType::Value}},
    };
    const noise::NoiseGrid grid{.width = 256, .height = 256, .origin = {-100.0f, 40.0f}, .step = 0.9f};
    f64 worst = 0.0;
    for (const Case& c : cases) {
        std::vector<f32> cpu(usize{grid.width} * grid.height);
        REQUIRE(noise::fill_noise_2d(c.desc, grid, cpu).has_value());
        f64 gpu_ms = 0.0;
        auto gpu = field.generate(device, c.desc, grid, &gpu_ms);
        REQUIRE(gpu.has_value());
        REQUIRE(gpu->size() == cpu.size());
        f64 max_err = 0.0;
        for (usize i = 0; i < cpu.size(); ++i) max_err = (std::max)(max_err, static_cast<f64>(std::abs(cpu[i] - (*gpu)[i])));
        std::printf("E1_NOISE_GPU %s 256x256 max_abs_err=%.3e gpu_ms=%.4f\n", c.name, max_err, gpu_ms);
        INFO(c.name);
        CHECK(max_err <= 1e-4);
        worst = (std::max)(worst, max_err);
    }
    // Gust-field sized dispatch (256^2, FBm 3) timed a few times after warm-up.
    f64 best = 1e9;
    for (int i = 0; i < 5; ++i) {
        f64 ms = 0.0;
        REQUIRE(field.generate(device, cases[0].desc, grid, &ms).has_value());
        if (ms > 0.0) best = (std::min)(best, ms);
    }
    std::printf("E1_NOISE_GPU gust256_fbm3 best_gpu_ms=%.4f worst_err=%.3e\n", best, worst);
    CHECK(device.validation_error_count() == 0u);
    field.destroy(device);
}
