#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/rhi/rhi_types.hpp"

#include <memory>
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
    virtual void destroy_texture(TextureHandle handle) = 0;
    virtual void destroy_buffer(BufferHandle handle) = 0;

    /// Reads back an RGBA8/RGBA16F texture to CPU memory for headless AOV capture.
    [[nodiscard]] virtual Result<std::vector<u8>> readback_texture(TextureHandle handle) = 0;
    virtual void wait_idle() = 0;
};

/// Creates a graphics device (headless or windowed) via the configured RHI backend.
[[nodiscard]] Result<std::unique_ptr<IRhiDevice>> create_rhi_device(const RhiDeviceDesc& desc);

} // namespace yr::rhi
