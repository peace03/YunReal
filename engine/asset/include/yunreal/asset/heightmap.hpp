#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <vector>

namespace yr::asset {

/// Normalized terrain height samples (0..1), row-major: sample (x, z) at `values[z * width + x]`.
struct HeightmapData {
    u32 width = 0;
    u32 height = 0;
    std::vector<f32> values;
};

/// Loads a headerless 16-bit little-endian `.r16` heightmap of exactly `width` x `height`
/// samples (both >= 2); the file size must match. 0 maps to 0.0, 65535 to 1.0.
[[nodiscard]] Result<HeightmapData> load_heightmap(const std::filesystem::path& path,
                                                   u32 width,
                                                   u32 height);

} // namespace yr::asset
