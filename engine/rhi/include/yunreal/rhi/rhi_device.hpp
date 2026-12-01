#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/rhi/rhi_command_list.hpp"
#include "yunreal/rhi/rhi_types.hpp"

#include <memory>
#include <span>
#include <vector>

namespace yr::rhi {

struct RhiDeviceDesc {
    BackendKind backend = BackendKind::Vulkan;
    bool headless = false;
    bool enable_validation = true;
    bool enable_gpu_timestamps = true;
    bool prefer_mesh_shaders = true;
    bool prefer_ray_query = true;
    platform::IWindow* window = nullptr;
};

/// Thin RHI device interface (implemented over NVIDIA NVRHI + vk-bootstrap in Phase 1).
class IRhiDevice {
public:
    virtual ~IRhiDevice() = default;

    [[nodiscard]] virtual const DeviceCapabilities& capabilities() const noexcept = 0;
    [[nodiscard]] virtual Result<TextureHandle> create_texture(const TextureDesc& desc) = 0;
    [[nodiscard]] virtual Result<BufferHandle> create_buffer(const BufferDesc& desc) = 0;
    [[nodiscard]] virtual Result<ShaderHandle> create_shader(const ShaderDesc& desc) = 0;
    [[nodiscard]] virtual Result<PipelineHandle> create_graphics_pipeline(
        const GraphicsPipelineDesc& desc) = 0;
    [[nodiscard]] virtual Result<SamplerHandle> create_sampler(const SamplerDesc& desc) = 0;
    [[nodiscard]] virtual Result<ComputePipelineHandle> create_compute_pipeline(
        const ComputePipelineDesc& desc) = 0;
    /// Fails with ErrorCode::UnsupportedFeature when mesh_shaders_supported is false (default impl).
    [[nodiscard]] virtual Result<MeshletPipelineHandle> create_meshlet_pipeline(
        const MeshletPipelineDesc& /*desc*/) {
        return make_error(ErrorCode::UnsupportedFeature, "Mesh shaders are not supported.");
    }
    /// Fail with ErrorCode::UnsupportedFeature when ray_query_supported is false.
    [[nodiscard]] virtual Result<AccelStructHandle> create_bottom_level_as(const BlasDesc& /*desc*/) {
        return make_error(ErrorCode::UnsupportedFeature, "Ray query is not supported.");
    }
    [[nodiscard]] virtual Result<AccelStructHandle> create_top_level_as(const TlasDesc& /*desc*/) {
        return make_error(ErrorCode::UnsupportedFeature, "Ray query is not supported.");
    }

    virtual void destroy_texture(TextureHandle handle) = 0;
    virtual void destroy_buffer(BufferHandle handle) = 0;
    virtual void destroy_shader(ShaderHandle handle) = 0;
    virtual void destroy_pipeline(PipelineHandle handle) = 0;
    virtual void destroy_sampler(SamplerHandle handle) = 0;
    virtual void destroy_compute_pipeline(ComputePipelineHandle handle) = 0;
    virtual void destroy_meshlet_pipeline(MeshletPipelineHandle /*handle*/) {}
    virtual void destroy_accel_struct(AccelStructHandle /*handle*/) {}

    [[nodiscard]] virtual Result<void> upload_buffer(BufferHandle handle,
                                                     std::span<const u8> data,
                                                     u64 dst_offset_bytes = 0) = 0;
    [[nodiscard]] virtual Result<void> upload_texture(TextureHandle handle,
                                                      std::span<const u8> rgba_data) = 0;

    [[nodiscard]] virtual Result<std::unique_ptr<IRhiCommandList>> create_command_list() = 0;
    [[nodiscard]] virtual Result<void> submit(IRhiCommandList& cmd_list) = 0;

    /// Windowed swapchain hooks (returns active backbuffer TextureHandle).
    [[nodiscard]] virtual Result<TextureHandle> begin_swapchain_frame() = 0;
    [[nodiscard]] virtual Result<void> present_swapchain() = 0;
    /// Actual back-buffer format (BGRA8 preferred, RGBA8 fallback); Unknown without a swapchain.
    [[nodiscard]] virtual Format swapchain_format() const noexcept {
        return Format::Unknown;
    }

    /// Reads back an RGBA8/RGBA16F texture to CPU memory for headless AOV capture.
    [[nodiscard]] virtual Result<std::vector<u8>> readback_texture(TextureHandle handle) = 0;

    [[nodiscard]] virtual std::vector<GpuPassTiming> last_pass_timings() const = 0;
    [[nodiscard]] virtual u32 validation_error_count() const noexcept = 0;
    [[nodiscard]] virtual u64 completed_submission_count() const noexcept {
        return 0;
    }
    virtual void wait_idle() = 0;
};

/// Creates a graphics device (headless or windowed) via the configured RHI backend.
[[nodiscard]] Result<std::unique_ptr<IRhiDevice>> create_rhi_device(const RhiDeviceDesc& desc);

} // namespace yr::rhi
