#pragma once

// Phase H-b biome presets of the procedural grass ("one blade, any biome"): a .yun.grass.json holds
// the look fields of a GrassField ("params": partial GrassField). Applying one overlays them and
// leaves every other field (visible, layer_density, altitude limits, max_blades, seed ...) alone.
// Shared by the MCP tools (grass.set) and the editor overlay panel.

#include "yunreal/core/result.hpp"
#include "yunreal/ecs/components.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace yr::ecs {

struct GrassBiome {
    std::string name;
    std::string description;
    std::string params_json; ///< partial GrassField
    std::filesystem::path path;
};

/// Folder of the shipped presets (samples/grass/biomes, searched upward from the working directory
/// and the source tree); empty when missing.
[[nodiscard]] std::filesystem::path grass_biome_dir();
/// Presets of a folder, sorted by name; unreadable files are skipped.
[[nodiscard]] std::vector<GrassBiome> list_grass_biomes(const std::filesystem::path& dir);
[[nodiscard]] Result<GrassBiome> load_grass_biome(const std::filesystem::path& path);

/// Overlays a partial GrassField JSON on `field`. Unknown keys, wrong types and values outside the
/// scene schema's ranges are errors and leave `field` unchanged.
[[nodiscard]] Result<void> apply_grass_params(GrassField& field, std::string_view params_json);
/// Range check of the numeric fields (the limits of schemas/yun.scene.schema.json).
[[nodiscard]] Result<void> validate_grass_field(const GrassField& field);

} // namespace yr::ecs
