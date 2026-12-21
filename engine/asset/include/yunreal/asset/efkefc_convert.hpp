#pragma once

// Item 214 (Phase E4): partial Effekseer `.efkefc` -> engine VFX recipe (`*.yun.vfx.json`, schema v0)
// converter, the fallback path of the Effekseer spike. Reads the editor data the `.efkefc`
// container carries (chunk `EDIT`: zlib + key / value dictionaries + element tree, the editor's
// XML project), maps each drawing node (sprite -> sprite layer, ribbon / track -> ribbon layer) to
// a layer and reports every field it could not carry (node hierarchy motion, textures, curves...).
// The runtime `BIN_` chunk is not read. Offline tool only.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <span>
#include <string_view>
#include <string>
#include <vector>

namespace yr::asset {

/// One element of the editor tree (`<Name>value</Name>` or a parent with children).
struct EfkElement {
    std::string name;
    std::string value;
    std::vector<EfkElement> children;
    [[nodiscard]] const EfkElement* child(std::string_view n) const noexcept;
    /// Child path "A/B/C"; nullptr when any step is missing.
    [[nodiscard]] const EfkElement* find(std::string_view path) const noexcept;
};

struct EfkefcFile {
    i32 version = 0;
    std::vector<std::string> chunks; ///< chunk tags in file order
    EfkElement project;              ///< root element (EffekseerProject)
};

/// Parses the container and decodes the EDIT chunk (fails without one: a runtime-only file).
[[nodiscard]] Result<EfkefcFile> read_efkefc(std::span<const u8> bytes);
[[nodiscard]] Result<EfkefcFile> load_efkefc(const std::string& path);

struct EfkLayerReport {
    std::string node;             ///< node name path ("Root/Spinner/RibbonL")
    std::string drawing;          ///< sprite | ribbon | track
    std::string layer;            ///< produced layer name ("" = not converted)
    f64 alive_estimate = 0.0;     ///< steady-state instances (life / generation interval, capped by max generation)
    u32 count = 0;                ///< layer count written
    f64 lifetime_sec = 0.0;
    std::array<f64, 4> color_start{};
    std::array<f64, 4> color_end{};
    std::vector<std::string> dropped; ///< fields that could not be carried
};

struct EfkConvertReport {
    std::string name;
    u32 nodes = 0;
    u32 drawing_nodes = 0;
    u32 layers = 0;
    std::vector<EfkLayerReport> layer_reports;
    std::vector<std::string> warnings;
};

struct EfkConvertResult {
    std::string recipe_json; ///< `*.yun.vfx.json` text (schema v0)
    EfkConvertReport report;
};

[[nodiscard]] Result<EfkConvertResult> convert_efkefc_to_vfx_recipe(const EfkefcFile& file, std::string_view name);
[[nodiscard]] std::string to_json(const EfkConvertReport& report);

} // namespace yr::asset
