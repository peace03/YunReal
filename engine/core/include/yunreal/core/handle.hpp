#pragma once

#include "yunreal/core/types.hpp"

#include <limits>

namespace yr {

/// 64-bit generational handle avoiding dangling pointers across asset/GPU reloads.
template <typename Tag>
struct Handle {
    static constexpr u32 invalid_index = (std::numeric_limits<u32>::max)();

    u32 index = invalid_index;
    u32 generation = 0;

    [[nodiscard]] constexpr bool is_valid() const noexcept {
        return index != invalid_index;
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept {
        return is_valid();
    }

    [[nodiscard]] constexpr bool operator==(const Handle&) const noexcept = default;
};

} // namespace yr
