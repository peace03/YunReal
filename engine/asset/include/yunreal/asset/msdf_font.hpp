#pragma once

// Item 195 (Phase C2): multi-channel signed distance field (MSDF) glyph atlas from a TrueType font,
// for crisp text at any scale on diegetic screens. Clean-room implementation of the method of
// Chlumsky's thesis (2015): glyph outlines (stb_truetype, quadratic Beziers flattened) split at
// corners, edges coloured so that two channels meet at every corner, per-channel signed
// pseudo-distance to the nearest edge of that colour (lines extended past corner endpoints keep
// corners sharp), then an error-correction pass replaces texels whose median sign disagrees with
// the true inside test (non-zero winding) by the true signed distance.
//
// Fixed monospace cells: every glyph is placed in an atlas cell that maps the font's advance x line
// height box (plus a padding of px_range / 2), so a terminal grid samples cells without metrics.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <span>
#include <string>
#include <vector>

namespace yr::asset {

struct MsdfAtlasDesc {
    u32 cell_height_px = 40;  ///< atlas pixels of one line height (ascent - descent)
    f32 px_range = 4.0f;      ///< distance range in atlas pixels (0.5 +- range / 2 maps the edge band)
    u32 columns = 16;         ///< atlas grid columns
    bool multichannel = true; ///< false = single-channel SDF (true distance) in all three channels
    /// Two edges meet at a corner when their directions turn by more than 90 deg or |sin| exceeds
    /// this (0.141 = sin 3 rad, ~8 deg; msdfgen's default angle threshold).
    f32 corner_sin = 0.141f;
    /// Optional multiplier on cell width relative to 'M' advance (1.0 = default monospace cell;
    /// >1.0 gives room for wide CJK/proportional glyphs without clipping).
    f32 width_scale = 1.0f;
};

struct MsdfAtlas {
    u32 width = 0;
    u32 height = 0;
    u32 cell_width_px = 0;  ///< including padding
    u32 cell_height_px = 0; ///< including padding
    u32 pad_px = 0;
    u32 columns = 16;
    f32 px_range = 4.0f;
    f32 advance_over_height = 0.5f; ///< monospace advance / line height (cell aspect without padding)
    std::vector<char32_t> codepoints; ///< glyph i sits in cell i (row-major)
    std::vector<u8> rgba;             ///< width * height * 4, linear (distance, not colour)
    u32 corrected_texels = 0;         ///< texels fixed by the error-correction pass
    f64 build_ms = 0.0;
};

/// Builds the atlas of `codepoints` (missing glyphs become empty cells). Errors: unreadable font.
[[nodiscard]] Result<MsdfAtlas> build_msdf_atlas(std::span<const u8> ttf, std::span<const char32_t> codepoints,
                                                 const MsdfAtlasDesc& desc = {});

/// Index of `cp` in atlas.codepoints, or -1.
[[nodiscard]] i32 msdf_glyph_index(const MsdfAtlas& atlas, char32_t cp) noexcept;

/// Printable ASCII (32..126) plus the block / box characters the terminal UI uses.
[[nodiscard]] std::vector<char32_t> msdf_terminal_charset();

/// Decodes UTF-8 to code points (invalid bytes become U+FFFD).
[[nodiscard]] std::vector<char32_t> utf8_to_codepoints(std::string_view utf8);

} // namespace yr::asset
