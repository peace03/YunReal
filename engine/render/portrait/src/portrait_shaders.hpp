#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/rhi/rhi_types.hpp"

#include <span>
#include <string>
#include <vector>

namespace yr::render::portrait {

/// A resource the entry point of a SPIR-V module really uses.
struct SpirvBinding {
    u32 set = 0;
    u32 binding = 0;
    rhi::BindingKind kind = rhi::BindingKind::ConstantBuffer;
    bool plain_2d = false; ///< non-array 2D image: needs a single-slice view of an array texture

    friend bool operator==(const SpirvBinding&, const SpirvBinding&) = default;
};

/// Reads the descriptor bindings from the module itself: Slang's reflection also lists globals the entry
/// point never touches, and the ported shaders declare many.
[[nodiscard]] Result<std::vector<SpirvBinding>> read_spirv_bindings(std::span<const u8> bytecode);

} // namespace yr::render::portrait
