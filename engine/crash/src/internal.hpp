#pragma once

#include "yunreal/crash/crash.hpp"

#include <cstddef>

namespace yr::crash::detail {

/// The raw ring (fixed-width text lines), registered as a minidump user stream.
[[nodiscard]] const char* flight_data() noexcept;
[[nodiscard]] std::size_t flight_size() noexcept;

} // namespace yr::crash::detail

namespace yr::crash::detail {
void set_root(const std::filesystem::path& root);
} // namespace yr::crash::detail
