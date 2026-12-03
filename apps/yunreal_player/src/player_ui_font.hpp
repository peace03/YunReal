#pragma once

#include "yunreal/core/types.hpp"

#include <imgui.h>

#include <set>
#include <string_view>
#include <vector>

namespace yr::player {

/// Dynamic glyph atlas for the HUD: only code points that were actually drawn (plus Latin-1 and
/// Hangul jamo, ~250 frequent Hangul syllables) are baked, at the pixel size they are drawn at, so 4K text is crisp without
/// baking all 11,172 Hangul syllables. Fonts: Malgun Gothic, then color emoji and Segoe UI
/// Symbol merged in for the symbol blocks, then a painted U+1FAA8 rock (ECR-12) when no font
/// has it. Missing fonts never fail (the ImGui default font remains).
class UiFontCache {
public:
    /// Pre-registers the common Hangul syllables (kCommonHangul) so ordinary Korean subtitles and
    /// prompts rarely add a new code point (= an atlas rebuild).
    UiFontCache();

    /// Marks the code points of `utf8` and the pixel size it will be drawn at this frame.
    void request(std::string_view utf8, f32 pixel_size);

    /// Rebuilds `atlas` (fonts cleared and re-added) when new code points appeared, the needed
    /// size bucket grew, or it stayed smaller for a while. Returns true when it rebuilt; the
    /// caller then re-uploads the atlas texture. Call outside ImGui::NewFrame/Render.
    bool build_if_needed(ImFontAtlas& atlas);

    /// Pixel size the atlas was baked at (0 before the first build).
    [[nodiscard]] f32 baked_px() const noexcept { return baked_px_; }
    [[nodiscard]] bool requested(char32_t codepoint) const { return codepoints_.contains(codepoint); }

    /// Smallest bake size bucket that covers `pixel_size` (16..128).
    [[nodiscard]] static f32 bucket_for(f32 pixel_size) noexcept;

private:
    void build(ImFontAtlas& atlas, f32 px);

    std::set<char32_t> codepoints_;
    ImVector<ImWchar> base_ranges_; // must outlive the atlas build
    ImVector<ImWchar> symbol_ranges_;
    std::vector<char> korean_ttf_;
    std::vector<char> emoji_ttf_;
    std::vector<char> symbol_ttf_;
    bool files_loaded_ = false;
    bool dirty_ = true;
    f32 baked_px_ = 0.0f;
    f32 frame_max_px_ = 0.0f;
    u32 smaller_frames_ = 0;
};

} // namespace yr::player
