#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::player {

/// Reference resolution of UI virtual pixels.
inline constexpr f32 kUiVirtualWidth = 1920.0f;
inline constexpr f32 kUiVirtualHeight = 1080.0f;
/// Trust-boundary limits of a ctx.ui.draw tree.
inline constexpr std::size_t kUiMaxJsonBytes = 256u * 1024u;
inline constexpr u32 kUiMaxDepth = 16u;
inline constexpr u32 kUiMaxNodes = 512u;

/// Compass / minimap marker.
struct UiMarker {
    std::array<f32, 3> world_pos{0.0f, 0.0f, 0.0f};
    std::array<f32, 4> color{1.0f, 1.0f, 1.0f, 1.0f};
    std::string label;
};

/// One node of a ctx.ui.draw tree (JSON keys are camelCase: fontSize, worldPos, ...).
/// Lengths are virtual pixels; anchor/pivot are fractions of the parent / own rect.
struct UiNode {
    std::string type = "panel"; ///< panel stack text image compass minimap viewfinder subtitle worldPrompt
    std::array<f32, 2> anchor{0.0f, 0.0f};
    std::optional<std::array<f32, 2>> pivot; ///< default: same as anchor
    std::array<f32, 2> offset{0.0f, 0.0f};
    std::array<f32, 2> size{0.0f, 0.0f}; ///< 0 = automatic (content / widget default)
    f32 padding = 0.0f;
    f32 gap = 0.0f;                     ///< stack spacing
    std::string direction = "column";   ///< stack: row | column
    std::string align = "start";        ///< stack cross axis / text: start | center | end
    std::array<f32, 4> color{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<f32, 4> background{0.0f, 0.0f, 0.0f, 0.0f};
    f32 corner_radius = 0.0f;
    std::string text;
    f32 font_size = 24.0f;
    f32 wrap_width = 0.0f; ///< 0 = no wrapping
    std::string image;     ///< image / minimap: scene-relative PNG
    std::array<f32, 3> world_pos{0.0f, 0.0f, 0.0f}; ///< worldPrompt
    f32 fade_start = 15.0f; ///< worldPrompt: fully visible up to this distance (m)
    f32 fade_end = 25.0f;   ///< ... and invisible from here
    bool clamp_to_edge = true;
    std::array<f32, 2> world_min{-50.0f, -50.0f}; ///< minimap XZ bounds of the image
    std::array<f32, 2> world_max{50.0f, 50.0f};
    f32 fov_deg = 180.0f; ///< compass: visible heading range
    bool grid = true;     ///< viewfinder rule-of-thirds grid
    bool horizon = true;  ///< viewfinder level line (camera roll)
    std::vector<UiMarker> markers;
    std::vector<UiNode> children;
};

/// Parses and validates a tree: size, nesting depth, node count, finite numbers, known types and
/// enums, sane ranges. Never throws; malformed input becomes an error.
[[nodiscard]] Result<UiNode> parse_ui_tree(std::string_view json);

/// min(width / 1920, height / 1080) * user_scale (ui.scale, clamped to 0.5..2).
[[nodiscard]] f32 ui_scale_for(u32 width, u32 height, f32 user_scale) noexcept;

struct UiRect {
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 w = 0.0f;
    f32 h = 0.0f;
};

struct UiLayoutItem {
    const UiNode* node = nullptr;
    UiRect rect; ///< framebuffer pixels
};

/// Text size in pixels for (text, font pixel size, wrap width in pixels or 0).
using UiTextMeasure = std::function<std::array<f32, 2>(std::string_view, f32, f32)>;

/// Lays `root` out inside `screen` (framebuffer pixels) with `scale` pixels per virtual pixel.
/// Appends nodes in draw order (parents before children).
void layout_ui(const UiNode& root,
               const UiRect& screen,
               f32 scale,
               const UiTextMeasure& measure,
               std::vector<UiLayoutItem>& out);

} // namespace yr::player
