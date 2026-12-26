#pragma once
// `yunreal_cli compare-html`: two captures -> one offline page with a draggable divider.
#include <span>
#include <string_view>

namespace yr::cli {

/// `yunreal_cli compare-html <left.png> <right.png> --out <page.html> [--title t] [--left-label l]
/// [--right-label r] [--position 0..100]`; returns a process exit code.
int handle_compare_html(std::span<std::string_view> args);

} // namespace yr::cli
