#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/rhi/rhi_device.hpp"

namespace yr::render {

/// Phase G4-c: FSR 1.0 spatial upscale (EASU + RCAS, MIT) of the tone-mapped RGBA8 frame to the
/// output size. Created and used only while the internal render size is below the output size.
class SpatialUpscaler {
public:
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device);
    [[nodiscard]] bool initialized() const noexcept { return easu_pso_.is_valid(); }
    /// Records both passes; the result is output() until the next call.
    [[nodiscard]] Result<void> record(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, rhi::TextureHandle src,
                                      u32 src_width, u32 src_height, u32 dst_width, u32 dst_height,
                                      f32 sharpness_stops = 0.25f);
    [[nodiscard]] rhi::TextureHandle output() const noexcept { return output_; }
    void destroy(rhi::IRhiDevice& device);

private:
    [[nodiscard]] Result<void> ensure_targets(rhi::IRhiDevice& device, u32 width, u32 height);
    void destroy_targets(rhi::IRhiDevice& device);

    rhi::ShaderHandle easu_{};
    rhi::ShaderHandle rcas_{};
    rhi::ComputePipelineHandle easu_pso_{};
    rhi::ComputePipelineHandle rcas_pso_{};
    static constexpr u32 kUboRing = 16; ///< two slots per call, reused after 8 calls (> frames in flight)
    rhi::BufferHandle ubo_{};
    u32 ubo_next_ = 0;
    rhi::TextureHandle easu_target_{};
    rhi::TextureHandle output_{};
    u32 width_ = 0;
    u32 height_ = 0;
};

} // namespace yr::render
