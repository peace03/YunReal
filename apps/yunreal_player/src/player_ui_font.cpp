#include "player_ui_font.hpp"

#include <imgui_freetype.h>
#include <imgui_internal.h> // ImTextCharFromUtf8

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <span>

namespace yr::player {

namespace {

constexpr const char* kKoreanFont = "C:/Windows/Fonts/malgun.ttf";
constexpr const char* kEmojiFont = "C:/Windows/Fonts/seguiemj.ttf";
constexpr const char* kSymbolFont = "C:/Windows/Fonts/seguisym.ttf";
constexpr std::array<f32, 7> kBuckets = {16.0f, 24.0f, 32.0f, 48.0f, 64.0f, 96.0f, 128.0f};
constexpr f32 kDefaultPx = 24.0f;
/// Frames a smaller size must persist before the atlas shrinks (avoids rebuild ping-pong).
constexpr u32 kShrinkFrames = 300u;
/// ponytail: glyph-count based size cap; a real glyph page cache would lift it.
constexpr std::size_t kLargeGlyphSet = 3000u;
constexpr f32 kLargeGlyphSetMaxPx = 48.0f;

/// Frequent Hangul syllables (everyday words, UI/game vocabulary, verb endings) baked up front.
/// ponytail: hand-picked list; swap for a corpus-ranked KS X 1001 subset if rebuilds still show.
constexpr std::string_view kCommonHangul =
    "이다의는에을를가한하고서지로기도수있사대자인전정나어없것거그아우리시해제부보주게"
    "면만상들소장일오비원생무내되여요물동성러적때방라연회경문화말모중더신국민실관안녕"
    "세감합니네예괜찮잠깐려디야빨조심위험와줘살뭐왜떻누구언저금늘좋싫알았르겠래맞틀렸"
    "진짜같혼친엄마빠형선님왕공법검패활몬스터던숲산강바땅불람번개얼음작종료계속설옵션"
    "량막키드확취돌택열닫용버획득완퀘트임목표치레벨체력격점간남은초분발견착출프달앉숨"
    "매판골코템갑옷반걸포쇠침북왼쪽른앞뒤했습까입였데으처럼테께과랑든너녀당두엇새운된"
    "큰많높낮느린약쁜";

constexpr char32_t kRockCodepoint = 0x1FAA8; // Emoji 13: absent from Windows 10 system fonts
constexpr f32 kRockFraction = 22.0f / 24.0f;  // painted rock size relative to the font size

[[nodiscard]] bool symbol_block(char32_t c) noexcept {
    return (c >= 0x2600 && c <= 0x27BF) || (c >= 0x1F300 && c <= 0x1FAFF);
}

[[nodiscard]] std::vector<char> read_file(const char* path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return {};
    }
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

[[nodiscard]] bool inside_polygon(std::span<const ImVec2> poly, f32 x, f32 y) {
    bool inside = false;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const ImVec2 a = poly[i];
        const ImVec2 b = poly[j];
        if ((a.y > y) != (b.y > y) && x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x) {
            inside = !inside;
        }
    }
    return inside;
}

/// Paints a small boulder into the reserved atlas rect and registers it as U+1FAA8, only when no
/// loaded font supplied that code point (ECR-12). Must run after the atlas is built.
void add_rock_fallback(ImFontAtlas& atlas, int rect_id, int rock_px) {
    ImFont* font = atlas.Fonts[0];
    if (font->FindGlyphNoFallback(static_cast<ImWchar>(kRockCodepoint)) != nullptr) {
        return;
    }
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    atlas.GetTexDataAsRGBA32(&pixels, &width, &height);
    const ImFontAtlasCustomRect* rect = atlas.GetCustomRectByIndex(rect_id);
    if (pixels == nullptr || !rect->IsPacked()) {
        return;
    }
    // Unit-square outline and the lit upper-left facet.
    static const ImVec2 kBody[] = {{0.04f, 0.76f}, {0.14f, 0.46f}, {0.32f, 0.22f}, {0.57f, 0.14f}, {0.80f, 0.30f},
                                   {0.96f, 0.64f}, {0.90f, 0.84f}, {0.70f, 0.92f}, {0.20f, 0.90f}};
    static const ImVec2 kFacet[] = {{0.14f, 0.46f}, {0.32f, 0.22f}, {0.57f, 0.14f}, {0.52f, 0.46f}, {0.34f, 0.56f}};
    constexpr int kSamples = 4; // per axis, for anti-aliased edges
    // Never write past the packed rect or the atlas buffer, whatever the packer returned.
    const int draw_w = std::min({rock_px, static_cast<int>(rect->Width), width - static_cast<int>(rect->X)});
    const int draw_h = std::min({rock_px, static_cast<int>(rect->Height), height - static_cast<int>(rect->Y)});
    const f32 inv = 1.0f / static_cast<f32>(rock_px * kSamples);
    for (int py = 0; py < draw_h; ++py) {
        for (int px = 0; px < draw_w; ++px) {
            int covered = 0;
            for (int s = 0; s < kSamples * kSamples; ++s) {
                const f32 u = (static_cast<f32>(px * kSamples + s % kSamples) + 0.5f) * inv;
                const f32 v = (static_cast<f32>(py * kSamples + s / kSamples) + 0.5f) * inv;
                covered += inside_polygon(kBody, u, v) ? 1 : 0;
            }
            const f32 u = (static_cast<f32>(px) + 0.5f) / static_cast<f32>(rock_px);
            const f32 v = (static_cast<f32>(py) + 0.5f) / static_cast<f32>(rock_px);
            const int shade = inside_polygon(kFacet, u, v) ? 180 : (v > 0.68f ? 100 : 138);
            unsigned char* out =
                pixels + (static_cast<std::size_t>(rect->Y + py) * width + static_cast<std::size_t>(rect->X + px)) * 4u;
            out[0] = static_cast<unsigned char>(shade + 8); // slightly warm grey
            out[1] = static_cast<unsigned char>(shade);
            out[2] = static_cast<unsigned char>(shade - 10);
            out[3] = static_cast<unsigned char>(covered * 255 / (kSamples * kSamples));
        }
    }
    ImVec2 uv0;
    ImVec2 uv1;
    atlas.CalcCustomRectUV(rect, &uv0, &uv1);
    const f32 min = font->FontSize / 24.0f;
    const f32 max = min + static_cast<f32>(rock_px);
    font->AddGlyph(nullptr, static_cast<ImWchar>(kRockCodepoint), min, min, max, max, uv0.x, uv0.y, uv1.x, uv1.y,
                   font->FontSize);
    font->BuildLookupTable();
    font->FindGlyphNoFallback(static_cast<ImWchar>(kRockCodepoint))->Colored = 1; // keep its colors, like emoji
    atlas.TexPixelsUseColors = true;
}

} // namespace

UiFontCache::UiFontCache() {
    request(kCommonHangul, 0.0f);
    frame_max_px_ = 0.0f;
}

f32 UiFontCache::bucket_for(f32 pixel_size) noexcept {
    for (const f32 b : kBuckets) {
        if (pixel_size <= b) return b;
    }
    return kBuckets.back();
}

void UiFontCache::request(std::string_view utf8, f32 pixel_size) {
    if (std::isfinite(pixel_size)) {
        frame_max_px_ = std::max(frame_max_px_, pixel_size);
    }
    const char* p = utf8.data();
    const char* end = p + utf8.size();
    while (p < end) {
        unsigned int c = 0;
        const int n = ImTextCharFromUtf8(&c, p, end);
        if (n <= 0) break;
        p += n;
        if (c >= 0x20u && c != 0xFFFDu && c <= 0x10FFFFu && codepoints_.insert(static_cast<char32_t>(c)).second) {
            dirty_ = true;
        }
    }
}

bool UiFontCache::build_if_needed(ImFontAtlas& atlas) {
    f32 want = frame_max_px_ > 0.0f ? bucket_for(frame_max_px_) : (baked_px_ > 0.0f ? baked_px_ : kDefaultPx);
    if (codepoints_.size() > kLargeGlyphSet) {
        want = std::min(want, kLargeGlyphSetMaxPx);
    }
    frame_max_px_ = 0.0f;
    smaller_frames_ = want < baked_px_ ? smaller_frames_ + 1u : 0u;
    const bool resize = baked_px_ == 0.0f || want > baked_px_ || smaller_frames_ >= kShrinkFrames;
    if (!dirty_ && !resize) {
        return false;
    }
    build(atlas, resize ? want : baked_px_);
    return true;
}

void UiFontCache::build(ImFontAtlas& atlas, f32 px) {
    if (!files_loaded_) {
        korean_ttf_ = read_file(kKoreanFont);
        emoji_ttf_ = read_file(kEmojiFont);
        symbol_ttf_ = read_file(kSymbolFont);
        files_loaded_ = true;
    }
    ImFontGlyphRangesBuilder base;
    base.AddRanges(atlas.GetGlyphRangesDefault()); // Basic Latin + Latin-1
    base.AddRanges(std::array<ImWchar, 3>{0x3131, 0x318E, 0}.data()); // Hangul compatibility jamo
    ImFontGlyphRangesBuilder symbols;
    bool any_symbol = false;
    for (const char32_t c : codepoints_) {
        base.AddChar(static_cast<ImWchar>(c));
        if (symbol_block(c)) {
            symbols.AddChar(static_cast<ImWchar>(c));
            any_symbol = true;
        }
    }
    base_ranges_.clear();
    symbol_ranges_.clear();
    base.BuildRanges(&base_ranges_);
    symbols.BuildRanges(&symbol_ranges_);

    atlas.Clear();
    bool has_base = false;
    if (!korean_ttf_.empty()) {
        ImFontConfig cfg{};
        cfg.OversampleH = 1;
        cfg.OversampleV = 1;
        cfg.FontDataOwnedByAtlas = false;
        has_base = atlas.AddFontFromMemoryTTF(korean_ttf_.data(), static_cast<int>(korean_ttf_.size()), px, &cfg,
                                              base_ranges_.Data) != nullptr;
    }
    if (!has_base) {
        atlas.AddFontDefault();
    }
    // Merge order is priority: color emoji first, then Segoe UI Symbol fills what it lacks
    // (e.g. U+2605, which seguiemj.ttf does not contain).
    for (std::vector<char>* ttf : {&emoji_ttf_, &symbol_ttf_}) {
        if (ttf->empty() || !any_symbol) {
            continue;
        }
        ImFontConfig cfg{};
        cfg.MergeMode = true;
        cfg.OversampleH = 1;
        cfg.OversampleV = 1;
        cfg.FontDataOwnedByAtlas = false;
        cfg.FontBuilderFlags |= ImGuiFreeTypeBuilderFlags_LoadColor;
        atlas.AddFontFromMemoryTTF(ttf->data(), static_cast<int>(ttf->size()), px, &cfg, symbol_ranges_.Data);
    }
    const f32 font_px = has_base ? px : 13.0f; // AddFontDefault is ProggyClean 13 px
    const int rock_px = std::max(8, static_cast<int>(std::lround(font_px * kRockFraction)));
    const int rock_rect = atlas.AddCustomRectRegular(rock_px, rock_px);
    if (atlas.Build()) {
        add_rock_fallback(atlas, rock_rect, rock_px);
    }
    baked_px_ = px;
    dirty_ = false;
    smaller_frames_ = 0;
}

} // namespace yr::player
