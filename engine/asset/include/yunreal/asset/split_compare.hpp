#pragma once
// Interactive before / after page: two captures of one size under a draggable divider, in one HTML file
// that needs no network (images and the Korean font are embedded).

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace yr::asset {

struct SplitCompareSide {
    std::vector<u8> image; ///< an encoded PNG or JPEG file
    std::string label;     ///< UTF-8
};

struct SplitComparePage {
    std::string title; ///< UTF-8
    SplitCompareSide left;
    SplitCompareSide right;
    f32 position = 0.5f; ///< share of the width the left image covers at first
};

/// Writes the page (parent folders are created). InvalidArgument when an image is not a PNG / JPEG or
/// the two sizes differ. `page.html#pos=25` opens with the divider at 25 %.
[[nodiscard]] Result<void> write_split_compare_html(const std::filesystem::path& output, const SplitComparePage& page);

} // namespace yr::asset
