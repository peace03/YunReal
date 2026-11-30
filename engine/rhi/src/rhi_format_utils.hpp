#pragma once

#include "yunreal/rhi/rhi_types.hpp"

#include <nvrhi/nvrhi.h>

namespace yr::rhi {

[[nodiscard]] constexpr bool is_depth_format(Format format) noexcept {
    return format == Format::D32_FLOAT || format == Format::D24_UNORM_S8_UINT;
}

[[nodiscard]] constexpr nvrhi::Format to_nvrhi_format(Format format) noexcept {
    switch (format) {
    case Format::RGBA8_UNORM:
        return nvrhi::Format::RGBA8_UNORM;
    case Format::RGBA8_SRGB:
        return nvrhi::Format::SRGBA8_UNORM;
    case Format::BGRA8_UNORM:
        return nvrhi::Format::BGRA8_UNORM;
    case Format::BGRA8_SRGB:
        return nvrhi::Format::SBGRA8_UNORM;
    case Format::RG32_FLOAT:
        return nvrhi::Format::RG32_FLOAT;
    case Format::RGB32_FLOAT:
        return nvrhi::Format::RGB32_FLOAT;
    case Format::RGBA16_FLOAT:
        return nvrhi::Format::RGBA16_FLOAT;
    case Format::RGBA32_FLOAT:
        return nvrhi::Format::RGBA32_FLOAT;
    case Format::RG16_FLOAT:
        return nvrhi::Format::RG16_FLOAT;
    case Format::D32_FLOAT:
        return nvrhi::Format::D32;
    case Format::D24_UNORM_S8_UINT:
        return nvrhi::Format::D24S8;
    case Format::Unknown:
    default:
        return nvrhi::Format::UNKNOWN;
    }
}

[[nodiscard]] constexpr u32 format_bytes_per_pixel(Format format) noexcept {
    switch (format) {
    case Format::RGBA8_UNORM:
    case Format::RGBA8_SRGB:
    case Format::BGRA8_UNORM:
    case Format::BGRA8_SRGB:
    case Format::D32_FLOAT:
    case Format::D24_UNORM_S8_UINT:
    case Format::RG16_FLOAT:
        return 4;
    case Format::RG32_FLOAT:
    case Format::RGBA16_FLOAT:
        return 8;
    case Format::RGB32_FLOAT:
        return 12;
    case Format::RGBA32_FLOAT:
        return 16;
    case Format::Unknown:
    default:
        return 4;
    }
}

} // namespace yr::rhi
