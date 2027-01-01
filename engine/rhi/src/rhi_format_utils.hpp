#pragma once

#include "yunreal/rhi/rhi_types.hpp"

#include <nvrhi/nvrhi.h>

namespace yr::rhi {

[[nodiscard]] constexpr bool is_depth_format(Format format) noexcept {
    return format == Format::D32_FLOAT || format == Format::D24_UNORM_S8_UINT || format == Format::D16_UNORM;
}

[[nodiscard]] constexpr BindingKind resolve_binding_kind(const ResourceBindingDesc& desc) noexcept {
    if (desc.kind != BindingKind::ConstantBuffer) {
        return desc.kind;
    }
    return desc.is_texture ? BindingKind::TextureSrv : BindingKind::ConstantBuffer;
}

[[nodiscard]] constexpr nvrhi::SamplerAddressMode to_nvrhi_address_mode(AddressMode mode) noexcept {
    switch (mode) {
    case AddressMode::Repeat:
        return nvrhi::SamplerAddressMode::Repeat;
    case AddressMode::ClampToBorder:
        return nvrhi::SamplerAddressMode::ClampToBorder;
    case AddressMode::ClampToEdge:
    default:
        return nvrhi::SamplerAddressMode::ClampToEdge;
    }
}

[[nodiscard]] constexpr nvrhi::ComparisonFunc to_nvrhi_compare_func(CompareOp op) noexcept {
    switch (op) {
    case CompareOp::Never:
        return nvrhi::ComparisonFunc::Never;
    case CompareOp::Less:
        return nvrhi::ComparisonFunc::Less;
    case CompareOp::LessOrEqual:
        return nvrhi::ComparisonFunc::LessOrEqual;
    case CompareOp::Greater:
        return nvrhi::ComparisonFunc::Greater;
    case CompareOp::GreaterOrEqual:
        return nvrhi::ComparisonFunc::GreaterOrEqual;
    case CompareOp::Always:
    default:
        return nvrhi::ComparisonFunc::Always;
    }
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
    case Format::R16_FLOAT:
        return nvrhi::Format::R16_FLOAT;
    case Format::R32_FLOAT:
        return nvrhi::Format::R32_FLOAT;
    case Format::R11G11B10_FLOAT:
        return nvrhi::Format::R11G11B10_FLOAT;
    case Format::R32_UINT:
        return nvrhi::Format::R32_UINT;
    case Format::BC1_UNORM:
        return nvrhi::Format::BC1_UNORM;
    case Format::BC3_SRGB:
        return nvrhi::Format::BC3_UNORM_SRGB;
    case Format::BC5_UNORM:
        return nvrhi::Format::BC5_UNORM;
    case Format::BC7_UNORM:
        return nvrhi::Format::BC7_UNORM;
    case Format::BC7_SRGB:
        return nvrhi::Format::BC7_UNORM_SRGB;
    case Format::R8_UNORM:
        return nvrhi::Format::R8_UNORM;
    case Format::RG8_UNORM:
        return nvrhi::Format::RG8_UNORM;
    case Format::D16_UNORM:
        return nvrhi::Format::D16;
    case Format::Unknown:
    default:
        return nvrhi::Format::UNKNOWN;
    }
}

/// Bytes per 4x4 block of a block-compressed format, 0 for the others.
[[nodiscard]] constexpr u32 format_block_bytes(Format format) noexcept {
    switch (format) {
    case Format::BC1_UNORM:
        return 8u;
    case Format::BC3_SRGB:
    case Format::BC5_UNORM:
    case Format::BC7_UNORM:
    case Format::BC7_SRGB:
        return 16u;
    default:
        return 0u;
    }
}

[[nodiscard]] constexpr u32 format_bytes_per_pixel(Format format) noexcept {
    switch (format) {
    case Format::R8_UNORM:
        return 1;
    case Format::R16_FLOAT:
    case Format::RG8_UNORM:
    case Format::D16_UNORM:
        return 2;
    case Format::RGBA8_UNORM:
    case Format::RGBA8_SRGB:
    case Format::BGRA8_UNORM:
    case Format::BGRA8_SRGB:
    case Format::D32_FLOAT:
    case Format::D24_UNORM_S8_UINT:
    case Format::RG16_FLOAT:
    case Format::R32_FLOAT:
    case Format::R11G11B10_FLOAT:
    case Format::R32_UINT:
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
