#include "yunreal/rhi/rhi_device.hpp"

namespace yr::rhi {

Result<std::unique_ptr<IRhiDevice>> create_rhi_device(const RhiDeviceDesc& /*desc*/) {
    return make_error(ErrorCode::NotImplemented,
                      "NVRHI + vk-bootstrap Vulkan 1.4 RHI backend is scheduled for Phase 1.");
}

} // namespace yr::rhi
