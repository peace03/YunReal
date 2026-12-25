// Item 235 (Phase G1-b): Proportional MSDF UI font atlas backed by yr::asset::build_msdf_atlas
// and stb_truetype (MIT, zero FreeType dependency).

#include "yunreal/ui/msdf_font_engine.hpp"

#include "yunreal/asset/msdf_font.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace yr::ui {

namespace {

constexpr u32 kCellHeightPx = 32;
constexpr f32 kPxRange = 4.0f;
constexpr f32 kWidthScale = 1.35f; // covers wide Hangul / Kanji / 'W' inside MSDF cell
constexpr u32 kAtlasCols = 16;
constexpr u32 kPrebakeThreads = 4;

[[nodiscard]] Result<std::vector<u8>> read_binary_file(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return make_error(ErrorCode::NotFound, "Cannot open font file: " + path.string());
    const auto sz = f.tellg();
    if (sz <= 64) return make_error(ErrorCode::InvalidArgument, "Font file too small: " + path.string());
    f.seekg(0, std::ios::beg);
    std::vector<u8> bytes(static_cast<usize>(sz));
    if (!f.read(reinterpret_cast<char*>(bytes.data()), sz)) {
        return make_error(ErrorCode::IoError, "Failed to read font file: " + path.string());
    }
    return bytes;
}

struct FontFaceData {
    std::vector<u8> ttf;
    stbtt_fontinfo info{};
    i32 ascent = 0;
    i32 descent = 0;
    i32 line_gap = 0;
    f32 line_height_units = 1000.0f;
    bool valid = false;

    bool init(std::vector<u8> data) {
        if (data.size() < 64) return false;
        const int off = stbtt_GetFontOffsetForIndex(data.data(), 0);
        if (off < 0 || !stbtt_InitFont(&info, data.data(), off)) return false;
        stbtt_GetFontVMetrics(&info, &ascent, &descent, &line_gap);
        if (ascent - descent <= 0) return false;
        line_height_units = static_cast<f32>(ascent - descent);
        ttf = std::move(data);
        valid = true;
        return true;
    }

    [[nodiscard]] bool has_codepoint(char32_t cp) const noexcept {
        return valid && stbtt_FindGlyphIndex(&info, static_cast<int>(cp)) != 0;
    }
};

/// Whitespace needs an advance only, no MSDF cell.
[[nodiscard]] bool is_blank(char32_t cp) noexcept { return cp <= U' ' || cp == 0x00A0u || cp == 0x3000u; }

/// Single-glyph MSDF tile through yr::asset::build_msdf_atlas (10+ ms for a Hangul syllable).
[[nodiscard]] Result<asset::MsdfAtlas> bake_tile(const FontFaceData& face, char32_t cp) {
    const std::array<char32_t, 1> one{cp};
    const asset::MsdfAtlasDesc desc{
        .cell_height_px = kCellHeightPx,
        .px_range = kPxRange,
        .columns = 1,
        .multichannel = true,
        .corner_sin = 0.141f,
        .width_scale = kWidthScale,
    };
    auto tile = asset::build_msdf_atlas(face.ttf, one, desc);
    if (!tile) return tile;
    // Alpha is the true distance. Where it says "far outside", the colour channels can still cross zero along the
    // extended edges of a glyph (the arms of "k" and "x"), which drew a stray dash to the right of the letter.
    for (usize i = 0; i + 3u < tile->rgba.size(); i += 4u) {
        if (tile->rgba[i + 3u] == 0u) tile->rgba[i] = tile->rgba[i + 1u] = tile->rgba[i + 2u] = 0u;
    }
    return tile;
}

/// Phase G1.5: tiles baked ahead on worker threads. The font faces must not change while it runs.
class TilePrebaker {
public:
    ~TilePrebaker() { stop(); }

    void stop() {
        {
            const std::scoped_lock lock(mutex_);
            queue_.clear();
        }
        workers_.clear(); // joins
        tiles_.clear();
        known_.clear();
        busy_ = 0;
    }

    /// `face_of` maps a codepoint to its face, or nullptr to skip it.
    template <typename FaceOf>
    void add(std::span<const char32_t> cps, FaceOf&& face_of) {
        {
            const std::scoped_lock lock(mutex_);
            for (const char32_t cp : cps) {
                if (known_.contains(cp)) continue;
                const FontFaceData* face = face_of(cp);
                if (!face) continue;
                known_.insert(cp);
                queue_.push_back({cp, face});
            }
            if (queue_.empty() || running_ > 0) return;
            running_ = kPrebakeThreads;
        }
        workers_.clear(); // finished ones
        for (u32 i = 0; i < kPrebakeThreads; ++i) workers_.emplace_back([this] { run(); });
    }

    [[nodiscard]] std::optional<asset::MsdfAtlas> take(char32_t cp) {
        const std::scoped_lock lock(mutex_);
        auto node = tiles_.extract(cp);
        if (node.empty()) return std::nullopt;
        return std::move(node.mapped());
    }

    [[nodiscard]] u32 pending() const {
        const std::scoped_lock lock(mutex_);
        return static_cast<u32>(queue_.size()) + busy_;
    }

private:
    struct Job {
        char32_t cp = 0;
        const FontFaceData* face = nullptr;
    };

    void run() {
        std::unique_lock lock(mutex_);
        while (!queue_.empty()) {
            const Job job = queue_.back();
            queue_.pop_back();
            ++busy_;
            lock.unlock();
            auto tile = bake_tile(*job.face, job.cp);
            lock.lock();
            --busy_;
            if (tile) tiles_.emplace(job.cp, std::move(*tile));
        }
        --running_;
    }

    mutable std::mutex mutex_;
    std::vector<Job> queue_;
    std::unordered_set<char32_t> known_;
    std::unordered_map<char32_t, asset::MsdfAtlas> tiles_;
    u32 busy_ = 0;
    u32 running_ = 0;
    std::vector<std::jthread> workers_; // last: joined before the data above goes away
};

} // namespace

struct MsdfUiFont::Impl {
    FontFaceData primary;
    std::vector<FontFaceData> fallbacks;
    MsdfFontMetrics metrics{};

    // Persistent dynamic MSDF atlas storing individually baked glyph cells from yr::asset::build_msdf_atlas.
    u32 cell_w = 0;
    u32 cell_h = 0;
    u32 pad_px = 3;
    u32 atlas_w = 0;
    u32 atlas_h = 0;
    u32 atlas_rows = 0;
    u32 next_slot = 0;
    u32 version = 1;
    u32 rebuild_count = 0;
    std::vector<u8> atlas_rgba;
    std::unordered_map<char32_t, MsdfGlyphEntry> glyphs;
    TilePrebaker prebaker; // after the faces it reads

    void reset_atlas() {
        glyphs.clear();
        atlas_rgba.clear();
        cell_w = 0;
        cell_h = 0;
        atlas_w = 0;
        atlas_h = 0;
        atlas_rows = 0;
        next_slot = 0;
        ++version;
    }

    void update_metrics_from_primary() {
        if (!primary.valid) {
            metrics = MsdfFontMetrics{};
            return;
        }
        const f32 inv_lh = 1.0f / primary.line_height_units;
        metrics.ascent_norm = static_cast<f32>(primary.ascent) * inv_lh;
        metrics.descent_norm = static_cast<f32>(-primary.descent) * inv_lh;
        metrics.line_spacing_norm =
            static_cast<f32>(primary.ascent - primary.descent + primary.line_gap) * inv_lh;
        if (metrics.line_spacing_norm < 1.05f) metrics.line_spacing_norm = 1.15f;
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        if (stbtt_GetCodepointBox(&primary.info, 'x', &x0, &y0, &x1, &y1) && y1 > y0) {
            metrics.x_height_norm = static_cast<f32>(y1 - y0) * inv_lh;
        } else {
            metrics.x_height_norm = 0.52f;
        }
        metrics.underline_pos_norm = metrics.descent_norm * 0.55f;
        metrics.underline_thick_norm = 0.06f;
        metrics.has_ttf = true;
    }

    void ensure_atlas_capacity(u32 needed_slot, u32 cw, u32 ch) {
        if (cell_w == 0) {
            cell_w = cw;
            cell_h = ch;
        }
        const u32 target_rows = (needed_slot / kAtlasCols) + 1u;
        if (target_rows <= atlas_rows && atlas_w == kAtlasCols * cell_w) {
            return;
        }
        const u32 new_rows = (std::max)(target_rows, (std::max)(4u, atlas_rows * 2u));
        const u32 new_w = kAtlasCols * cell_w;
        const u32 new_h = new_rows * cell_h;
        std::vector<u8> grown(usize{new_w} * new_h * 4u, 0u);
        if (!atlas_rgba.empty() && atlas_w == new_w && atlas_h > 0u) {
            std::memcpy(grown.data(), atlas_rgba.data(), atlas_rgba.size());
        }
        // Remap existing glyph V coordinates for the taller atlas height.
        if (atlas_h > 0u && new_h != atlas_h) {
            const f32 v_scale = static_cast<f32>(atlas_h) / static_cast<f32>(new_h);
            for (auto& [_, g] : glyphs) {
                g.v0 *= v_scale;
                g.v1 *= v_scale;
            }
        }
        atlas_w = new_w;
        atlas_h = new_h;
        atlas_rows = new_rows;
        atlas_rgba = std::move(grown);
    }

    const FontFaceData* face_for(char32_t cp) const noexcept {
        if (primary.has_codepoint(cp)) return &primary;
        for (const auto& fb : fallbacks) {
            if (fb.has_codepoint(cp)) return &fb;
        }
        return primary.valid ? &primary : nullptr;
    }

    /// Glyph sizes are relative to the face's own line height, which differs between fonts. This factor gives
    /// a fallback face the em size of the primary one, or kanji come out larger than the text around them.
    f32 em_match_of(const FontFaceData& face) const noexcept {
        if (&face == &primary || !primary.valid) return 1.0f;
        const auto em_norm = [](const FontFaceData& f) {
            return 1.0f / (stbtt_ScaleForMappingEmToPixels(&f.info, 1.0f) * f.line_height_units);
        };
        return em_norm(primary) / em_norm(face);
    }

    const MsdfGlyphEntry& bake_glyph(char32_t cp) {
        if (auto it = glyphs.find(cp); it != glyphs.end()) {
            return it->second;
        }

        MsdfGlyphEntry entry;
        entry.codepoint = cp;
        const FontFaceData* face = face_for(cp);
        if (!face) {
            // Synthetic monospace fallback when no TTF is present (headless unit tests).
            const bool wide = (cp >= 0x1100u && cp <= 0xD7FFu) || (cp >= 0x3000u && cp <= 0x9FFFu);
            entry.advance_norm = (cp == U' ') ? 0.32f : (wide ? 0.92f : 0.56f);
            entry.has_outline = false;
            return glyphs.emplace(cp, entry).first->second;
        }

        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&face->info, static_cast<int>(cp), &adv, &lsb);
        entry.advance_norm = static_cast<f32>(adv) / face->line_height_units;
        if (entry.advance_norm <= 0.0f) {
            entry.advance_norm = (cp == U' ') ? 0.30f : 0.55f;
        }
        const f32 em_match = em_match_of(*face);
        entry.advance_norm *= em_match;

        if (is_blank(cp)) {
            entry.has_outline = false;
            return glyphs.emplace(cp, entry).first->second;
        }

        auto ready = prebaker.take(cp);
        auto tile_res = ready ? Result<asset::MsdfAtlas>(std::move(*ready)) : bake_tile(*face, cp);
        if (!tile_res || tile_res->rgba.empty()) {
            entry.has_outline = false;
            return glyphs.emplace(cp, entry).first->second;
        }
        const asset::MsdfAtlas& tile = *tile_res;
        pad_px = tile.pad_px;

        const u32 slot = next_slot++;
        ensure_atlas_capacity(slot, tile.cell_width_px, tile.cell_height_px);

        const u32 col = slot % kAtlasCols;
        const u32 row = slot / kAtlasCols;
        const u32 dst_x = col * cell_w;
        const u32 dst_y = row * cell_h;
        const u32 copy_w = (std::min)(tile.cell_width_px, cell_w);
        const u32 copy_h = (std::min)(tile.cell_height_px, cell_h);

        for (u32 y = 0; y < copy_h; ++y) {
            const u8* src_row = &tile.rgba[usize{y} * tile.width * 4u];
            u8* dst_row = &atlas_rgba[(usize{dst_y + y} * atlas_w + dst_x) * 4u];
            std::memcpy(dst_row, src_row, usize{copy_w} * 4u);
        }

        const f32 inv_w = 1.0f / static_cast<f32>(atlas_w);
        const f32 inv_h = 1.0f / static_cast<f32>(atlas_h);
        // Half-texel inset prevents linear filtering from bleeding into adjacent MSDF cells.
        entry.u0 = (static_cast<f32>(dst_x) + 0.5f) * inv_w;
        entry.v0 = (static_cast<f32>(dst_y) + 0.5f) * inv_h;
        entry.u1 = (static_cast<f32>(dst_x + copy_w) - 0.5f) * inv_w;
        entry.v1 = (static_cast<f32>(dst_y + copy_h) - 0.5f) * inv_h;

        // Cell mapping in build_msdf_atlas (adjusted for the 0.5-texel inset on each side):
        const f32 inv_cell_h = 1.0f / static_cast<f32>(kCellHeightPx);
        const f32 pad_norm = (static_cast<f32>(tile.pad_px) - 0.5f) * inv_cell_h;
        const f32 face_ascent_norm = static_cast<f32>(face->ascent) / face->line_height_units;
        entry.quad_x0_norm = -pad_norm;
        entry.quad_y0_norm = -face_ascent_norm - pad_norm;
        entry.quad_x1_norm = entry.quad_x0_norm + (static_cast<f32>(copy_w) - 1.0f) * inv_cell_h;
        entry.quad_y1_norm = entry.quad_y0_norm + (static_cast<f32>(copy_h) - 1.0f) * inv_cell_h;
        for (f32* v : {&entry.quad_x0_norm, &entry.quad_y0_norm, &entry.quad_x1_norm, &entry.quad_y1_norm}) *v *= em_match;
        entry.has_outline = true;

        ++version;
        ++rebuild_count;
        return glyphs.emplace(cp, entry).first->second;
    }
};

MsdfUiFont::MsdfUiFont() : impl_(std::make_unique<Impl>()) {}
MsdfUiFont::~MsdfUiFont() = default;
MsdfUiFont::MsdfUiFont(MsdfUiFont&&) noexcept = default;
MsdfUiFont& MsdfUiFont::operator=(MsdfUiFont&&) noexcept = default;

Result<void> MsdfUiFont::load_ttf_file(const std::filesystem::path& path) {
    auto bytes = read_binary_file(path);
    if (!bytes) return std::unexpected(bytes.error());
    return load_ttf_memory(*bytes);
}

Result<void> MsdfUiFont::load_ttf_memory(std::span<const u8> bytes) {
    std::vector<u8> copy(bytes.begin(), bytes.end());
    impl_->prebaker.stop();
    if (!impl_->primary.init(std::move(copy))) {
        return make_error(ErrorCode::InvalidArgument, "Not a valid TrueType font for MsdfUiFont.");
    }
    impl_->reset_atlas();
    impl_->update_metrics_from_primary();
    return {};
}

Result<void> MsdfUiFont::add_fallback_ttf_file(const std::filesystem::path& path) {
    auto bytes = read_binary_file(path);
    if (!bytes) return std::unexpected(bytes.error());
    FontFaceData fb;
    if (!fb.init(std::move(*bytes))) {
        return make_error(ErrorCode::InvalidArgument, "Invalid fallback TrueType font: " + path.string());
    }
    impl_->prebaker.stop();
    impl_->fallbacks.push_back(std::move(fb));
    return {};
}

bool MsdfUiFont::load_default_system_fonts() {
    std::error_code ec;
    const std::array<const char*, 5> primary_candidates = {
        "C:\\Windows\\Fonts\\malgun.ttf",
        "C:\\Windows\\Fonts\\segoeui.ttf",
        "C:\\Windows\\Fonts\\arial.ttf",
        "C:\\Windows\\Fonts\\consola.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    };
    bool loaded_primary = false;
    for (const char* p : primary_candidates) {
        if (std::filesystem::is_regular_file(p, ec) && !ec) {
            if (load_ttf_file(p)) {
                loaded_primary = true;
                break;
            }
        }
    }
    // Fallbacks for Japanese kana/kanji & extra symbols (Malgun covers Hangul + Latin + German).
    const std::array<const char*, 4> fallback_candidates = {
        "C:\\Windows\\Fonts\\YuGothM.ttc",
        "C:\\Windows\\Fonts\\meiryo.ttc",
        "C:\\Windows\\Fonts\\msgothic.ttc",
        "C:\\Windows\\Fonts\\seguisym.ttf",
    };
    for (const char* p : fallback_candidates) {
        if (std::filesystem::is_regular_file(p, ec) && !ec) {
            (void)add_fallback_ttf_file(p);
        }
    }
    return loaded_primary;
}

const MsdfFontMetrics& MsdfUiFont::metrics() const noexcept {
    return impl_->metrics;
}

const MsdfGlyphEntry& MsdfUiFont::ensure_glyph(char32_t cp) {
    return impl_->bake_glyph(cp);
}

void MsdfUiFont::prebake(std::string_view utf8) {
    const std::vector<char32_t> cps = asset::utf8_to_codepoints(utf8);
    impl_->prebaker.add(cps, [this](char32_t cp) -> const FontFaceData* {
        return is_blank(cp) || impl_->glyphs.contains(cp) ? nullptr : impl_->face_for(cp);
    });
}

u32 MsdfUiFont::prebake_pending() const { return impl_->prebaker.pending(); }

f32 MsdfUiFont::kerning_norm(char32_t prev, char32_t cur) const noexcept {
    if (prev == 0 || cur == 0 || !impl_->primary.valid) return 0.0f;
    const int k = stbtt_GetCodepointKernAdvance(&impl_->primary.info,
                                                static_cast<int>(prev),
                                                static_cast<int>(cur));
    return static_cast<f32>(k) / impl_->primary.line_height_units;
}

f32 MsdfUiFont::measure_width_px(std::string_view utf8, f32 font_size_px) const {
    const std::vector<char32_t> cps = asset::utf8_to_codepoints(utf8);
    f32 w = 0.0f;
    char32_t prev = 0;
    for (char32_t cp : cps) {
        if (prev != 0) w += kerning_norm(prev, cp) * font_size_px;
        if (auto it = impl_->glyphs.find(cp); it != impl_->glyphs.end()) {
            w += it->second.advance_norm * font_size_px;
        } else if (const FontFaceData* face = impl_->face_for(cp)) {
            int adv = 0, lsb = 0;
            stbtt_GetCodepointHMetrics(&face->info, static_cast<int>(cp), &adv, &lsb);
            const f32 norm =
                adv > 0 ? static_cast<f32>(adv) / face->line_height_units * impl_->em_match_of(*face) : 0.5f;
            w += norm * font_size_px;
        } else {
            const bool wide = (cp >= 0x1100u && cp <= 0xD7FFu) || (cp >= 0x3000u && cp <= 0x9FFFu);
            w += (cp == U' ' ? 0.32f : (wide ? 0.92f : 0.56f)) * font_size_px;
        }
        prev = cp;
    }
    return w;
}

MsdfAtlasSnapshot MsdfUiFont::atlas_snapshot() const noexcept {
    return MsdfAtlasSnapshot{
        .version = impl_->version,
        .width = impl_->atlas_w,
        .height = impl_->atlas_h,
        .px_range = kPxRange,
        .cell_height_px = kCellHeightPx,
        .rgba = impl_->atlas_rgba,
    };
}

u32 MsdfUiFont::atlas_version() const noexcept { return impl_->version; }
u32 MsdfUiFont::cached_glyph_count() const noexcept { return static_cast<u32>(impl_->glyphs.size()); }
u32 MsdfUiFont::atlas_rebuild_count() const noexcept { return impl_->rebuild_count; }

} // namespace yr::ui
