#pragma once

#include <span>
#include <string_view>

namespace yr::cli {

/// Phase G4-a: `yunreal_cli pak <keygen|cook|verify|inspect|bench> ...`
[[nodiscard]] int handle_pak(std::span<std::string_view> args);

} // namespace yr::cli
