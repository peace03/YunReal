#pragma once

// Item 235 (Phase G1-b): Proportional MSDF glyph atlas & font metrics built on
// yr::asset::build_msdf_atlas + stb_truetype (MIT, zero FreeType dependency).

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::ui {

struct MsdfGlyphEntry {
    char32_t codepoint = 0;
    f32 u0 = 0.0f;
    f32 v0 = 0.0f;
    f32 u1 = 0.0f;
    f32 v1 = 0.0f;
    /// Normalized to 1.0 line height (ascent - descent = 1.0):
    f32 advance_norm = 0.5f;
    f32 quad_x0_norm = 0.0f; ///< relative to pen X
    f32 quad_y0_norm = 0.0f; ///< relative to baseline (+Y down)
    f32 quad_x1_norm = 0.5f;
    f32 quad_y1_norm = 1.0f;
    bool has_outline = false;
};

struct MsdfFontMetrics {
    f32 ascent_norm = 0.8f;       ///< positive above baseline / line_height
    f32 descent_norm = 0.2f;      ///< positive below baseline / line_height
    f32 line_spacing_norm = 1.2f; ///< baseline-to-baseline / line_height
    f32 x_height_norm = 0.52f;
    f32 underline_pos_norm = 0.12f;
    f32 underline_thick_norm = 0.06f;
    bool has_ttf = false;
};

struct MsdfAtlasSnapshot {
    u32 version = 0;
    u32 width = 0;
    u32 height = 0;
    f32 px_range = 4.0f;
    u32 cell_height_px = 32;
    std::span<const u8> rgba;
};

/// Dynamic incremental MSDF glyph atlas for UI text (ASCII, Korean Hangul, Japanese, German, symbols).
/// Reuses yr::asset::build_msdf_atlas per newly requested codepoint so existing glyphs are never
/// recomputed when new localized strings appear.
class MsdfUiFont {
public:
    MsdfUiFont();
    ~MsdfUiFont();
    MsdfUiFont(const MsdfUiFont&) = delete;
    MsdfUiFont& operator=(const MsdfUiFont&) = delete;
    MsdfUiFont(MsdfUiFont&&) noexcept;
    MsdfUiFont& operator=(MsdfUiFont&&) noexcept;

    [[nodiscard]] Result<void> load_ttf_file(const std::filesystem::path& path);
    [[nodiscard]] Result<void> load_ttf_memory(std::span<const u8> bytes);
    /// Loads a fallback TTF (e.g. Japanese / symbol font) used when primary lacks a glyph.
    [[nodiscard]] Result<void> add_fallback_ttf_file(const std::filesystem::path& path);
    /// Attempts to locate standard Windows system fonts (Malgun Gothic + Segoe UI / Yu Gothic).
    bool load_default_system_fonts();

    [[nodiscard]] const MsdfFontMetrics& metrics() const noexcept;
    /// Ensures `cp` is baked in the MSDF atlas and returns its glyph metrics & atlas UVs.
    [[nodiscard]] const MsdfGlyphEntry& ensure_glyph(char32_t cp);
    /// Starts baking the glyphs of `utf8` on worker threads. ensure_glyph then only copies a finished
    /// tile into the atlas; atlas contents and slot order do not depend on it.
    void prebake(std::string_view utf8);
    /// Glyphs still queued or being baked by the workers.
    [[nodiscard]] u32 prebake_pending() const;
    /// Kerning offset normalized to line height (multiply by font_size_px).
    [[nodiscard]] f32 kerning_norm(char32_t prev, char32_t cur) const noexcept;
    /// Measures UTF-8 string width in pixels at `font_size_px`.
    [[nodiscard]] f32 measure_width_px(std::string_view utf8, f32 font_size_px) const;

    [[nodiscard]] MsdfAtlasSnapshot atlas_snapshot() const noexcept;
    [[nodiscard]] u32 atlas_version() const noexcept;
    [[nodiscard]] u32 cached_glyph_count() const noexcept;
    [[nodiscard]] u32 atlas_rebuild_count() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::ui
