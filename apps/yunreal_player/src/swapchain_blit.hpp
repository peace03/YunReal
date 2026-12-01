#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_device.hpp"

namespace yr::player {

/// Fullscreen triangle blitter that presents EngineRuntime's RGBA8 final_ldr
/// texture onto a windowed swapchain backbuffer (BGRA8_UNORM) via IRhiDevice.
class SwapchainBlitter {
public:
    SwapchainBlitter() = default;
    ~SwapchainBlitter() = default;

    SwapchainBlitter(const SwapchainBlitter&) = delete;
    SwapchainBlitter& operator=(const SwapchainBlitter&) = delete;

    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device);
    void destroy(rhi::IRhiDevice& device);

    [[nodiscard]] Result<void> blit(rhi::IRhiDevice& device,
                                    rhi::TextureHandle src_texture,
                                    rhi::TextureHandle backbuffer,
                                    u32 width,
                                    u32 height) const;

private:
    rhi::ShaderHandle vs_{};
    rhi::ShaderHandle fs_{};
    rhi::SamplerHandle sampler_{};
    rhi::PipelineHandle pso_{};
};

} // namespace yr::player
