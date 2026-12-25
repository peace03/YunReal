#pragma once

// Phase I-3: one look for every Dear ImGui tool surface (in-game overlay and editor).
// Tokens follow the ui-layout-spec skill, IBM Carbon density: 2 px micro, 4 px base, 8 px rhythm.
// A row is 24 px (20 px text line + 2 x 2 px) and rows are 4 px apart.

#include "yunreal/core/types.hpp"

#include <filesystem>

struct ImFontAtlas;

namespace yr::editor_overlay::tool_style {

inline constexpr f32 kMicro = 2.0f;         ///< inside a control, above and below the text
inline constexpr f32 kTight = 4.0f;         ///< between rows, icon to label
inline constexpr f32 kGap = 8.0f;           ///< between controls and between panels, screen edge
inline constexpr f32 kPanelPadding = 12.0f; ///< inside a window, left and right
inline constexpr f32 kRowHeight = 24.0f;    ///< buttons, sliders, input fields
inline constexpr f32 kLabelColumn = 136.0f; ///< fixed label column; the control fills the rest
inline constexpr f32 kPanelWidth = 344.0f;
inline constexpr f32 kFontPx = 20.0f;       ///< line height; about 14 px per em with Noto Sans KR

/// Spacing, rounding and colours of the current ImGui context (ImGui::StyleColorsDark base).
void apply();

/// The bundled NotoSansKR-Regular.otf (SIL OFL 1.1), empty when the file is not there.
[[nodiscard]] std::filesystem::path korean_font_path();

/// Adds the bundled Korean font, or ImGui's built-in font when it is missing (returns false then).
/// Glyphs are baked on demand: the renderer has to support ImGuiBackendFlags_RendererHasTextures.
bool add_font(ImFontAtlas& atlas);

/// Label in the fixed column (cut with "..." when too long, `##id` suffixes hidden); the next item
/// fills the rest of the row. The tooltip shows `tip`, or the whole label when it was cut.
void field_label(const char* text, const char* tip = nullptr);

/// Section heading with the gap that separates it from the section above.
void section(const char* text);

/// ImGui::SameLine(), unless an item of `item_width` would leave the window: then a new row starts.
void same_line_if_fits(f32 item_width);
[[nodiscard]] f32 button_width(const char* text);
[[nodiscard]] f32 checkbox_width(const char* text);

} // namespace yr::editor_overlay::tool_style
