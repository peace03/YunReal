#include <catch2/catch_test_macros.hpp>

#include "yunreal/render/pbr_passes.hpp"

TEST_CASE("PbrPipeline contract stub links and returns NotImplemented before Phase 2 worker", "[pbr][contract]") {
    yr::render::PbrPipeline pbr;
    auto dev_ret = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = false,
        .enable_gpu_timestamps = false,
    });
    if (!dev_ret) {
        WARN("Skipping PbrPipeline device stub test cleanly on headless environment without Vulkan.");
        return;
    }
    auto init_ret = pbr.initialize(*dev_ret.value());
    REQUIRE(!init_ret.has_value());
    REQUIRE(init_ret.error().code == yr::ErrorCode::NotImplemented);
}
