#pragma once

// Item 235 (Phase G1-b): Custom Rml::FontEngineInterface bridging RmlUi 6.3 (RMLUI_FONT_ENGINE=none)
// to yr::ui::MsdfUiFont (yr::asset::build_msdf_atlas + stb_truetype, pure MIT, zero FreeType).

#include "yunreal/ui/msdf_font_engine.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <RmlUi/Core/FontEngineInterface.h>
#include <RmlUi/Core/RenderManager.h>
#include <RmlUi/Core/StringUtilities.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace yr::ui::detail {

class RmlMsdfFontEngine final : public Rml::FontEngineInterface {
public:
    struct FaceKey {
        std::string family;
        int size = 16;
        bool operator==(const FaceKey&) const = default;
    };

    struct FaceHandleData {
        std::string family;
        int size = 16;
        Rml::FontMetrics metrics{};
        MsdfUiFont* font = nullptr;
        u32 font_id = 0;
    };

    RmlMsdfFontEngine() = default;

    void configure_default_font(const std::filesystem::path& primary,
                                const std::filesystem::path& fallback) {
        auto f = std::make_unique<MsdfUiFont>();
        bool loaded = false;
        if (!primary.empty()) {
            loaded = static_cast<bool>(f->load_ttf_file(primary));
        }
        if (!loaded) {
            (void)f->load_default_system_fonts();
        }
        if (!fallback.empty()) {
            (void)f->add_fallback_ttf_file(fallback);
        }
        default_font_id_ = register_font("default", std::move(f));
    }

    [[nodiscard]] MsdfAtlasSnapshot atlas_for_uri(std::string_view uri) const noexcept {
        // Format: yr_msdf://<font_id>_v<version>
        constexpr std::string_view kPrefix = "yr_msdf://";
        if (uri.rfind(kPrefix, 0) != 0) return {};
        const std::string_view rest = uri.substr(kPrefix.size());
        const usize sep = rest.find('_');
        u32 id = default_font_id_;
        if (sep != std::string_view::npos) {
            id = static_cast<u32>(std::strtoul(std::string(rest.substr(0, sep)).c_str(), nullptr, 10));
        }
        if (const auto it = fonts_by_id_.find(id); it != fonts_by_id_.end()) {
            return it->second->atlas_snapshot();
        }
        return {};
    }

    void prebake(std::string_view utf8) {
        if (const auto it = fonts_by_id_.find(default_font_id_); it != fonts_by_id_.end()) it->second->prebake(utf8);
    }

    [[nodiscard]] u32 total_cached_glyphs() const noexcept {
        u32 total = 0;
        for (const auto& [_, f] : fonts_by_id_) total += f->cached_glyph_count();
        return total;
    }

    [[nodiscard]] u32 total_atlas_rebuilds() const noexcept {
        u32 total = 0;
        for (const auto& [_, f] : fonts_by_id_) total += f->atlas_rebuild_count();
        return total;
    }

    // ---- Rml::FontEngineInterface ----
    void Initialize() override {}
    void Shutdown() override {
        faces_.clear();
        fonts_by_family_.clear();
        fonts_by_id_.clear();
    }

    bool LoadFontFace(const Rml::String& file_name, int /*face_index*/, bool /*fallback_face*/,
                      Rml::Style::FontWeight /*weight*/) override {
        return LoadFontFace(file_name, 0, file_name, Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal, false);
    }

    bool LoadFontFace(const Rml::String& file_name, int /*face_index*/, const Rml::String& family,
                      Rml::Style::FontStyle /*style*/, Rml::Style::FontWeight /*weight*/,
                      bool /*fallback_face*/) override {
        auto f = std::make_unique<MsdfUiFont>();
        if (!f->load_ttf_file(std::filesystem::path(file_name))) return false;
        register_font(family.empty() ? "default" : family, std::move(f));
        return true;
    }

    bool LoadFontFace(Rml::Span<const Rml::byte> data, int /*face_index*/, const Rml::String& family,
                      Rml::Style::FontStyle /*style*/, Rml::Style::FontWeight /*weight*/,
                      bool /*fallback_face*/) override {
        auto f = std::make_unique<MsdfUiFont>();
        std::span<const u8> bytes(reinterpret_cast<const u8*>(data.data()), data.size());
        if (f->load_ttf_memory(bytes)) {
            register_font(family.empty() ? "default" : family, std::move(f));
            return true;
        }
        // Debugger font or synthetic fallback: still return true so RmlUi Debugger initializes cleanly.
        return family == "rmlui-debugger-font";
    }

    Rml::FontFaceHandle GetFontFaceHandle(const Rml::String& family,
                                          Rml::Style::FontStyle /*style*/,
                                          Rml::Style::FontWeight /*weight*/,
                                          int size) override {
        const int clamped_size = (std::max)(8, size);
        const std::string key = family + "#" + std::to_string(clamped_size);
        if (auto it = faces_.find(key); it != faces_.end()) {
            return reinterpret_cast<Rml::FontFaceHandle>(it->second.get());
        }

        u32 fid = default_font_id_;
        if (auto fit = fonts_by_family_.find(family); fit != fonts_by_family_.end()) {
            fid = fit->second;
        }
        auto font_it = fonts_by_id_.find(fid);
        if (font_it == fonts_by_id_.end()) {
            auto f = std::make_unique<MsdfUiFont>();
            fid = register_font("default", std::move(f));
            default_font_id_ = fid;
            font_it = fonts_by_id_.find(fid);
        }

        auto face = std::make_unique<FaceHandleData>();
        face->family = family;
        face->size = clamped_size;
        face->font = font_it->second.get();
        face->font_id = fid;

        const MsdfFontMetrics& m = face->font->metrics();
        const f32 px = static_cast<f32>(clamped_size);
        face->metrics.size = clamped_size;
        face->metrics.ascent = m.ascent_norm * px;
        face->metrics.descent = m.descent_norm * px;
        face->metrics.line_spacing = m.line_spacing_norm * px;
        face->metrics.x_height = m.x_height_norm * px;
        face->metrics.underline_position = m.underline_pos_norm * px;
        face->metrics.underline_thickness = (std::max)(1.0f, m.underline_thick_norm * px);
        face->metrics.has_ellipsis = false;

        FaceHandleData* raw = face.get();
        faces_.emplace(key, std::move(face));
        return reinterpret_cast<Rml::FontFaceHandle>(raw);
    }

    Rml::FontEffectsHandle PrepareFontEffects(Rml::FontFaceHandle /*handle*/,
                                              const Rml::FontEffectList& /*font_effects*/) override {
        return 0;
    }

    const Rml::FontMetrics& GetFontMetrics(Rml::FontFaceHandle handle) override {
        return reinterpret_cast<FaceHandleData*>(handle)->metrics;
    }

    int GetStringWidth(Rml::FontFaceHandle handle,
                       Rml::StringView string,
                       const Rml::TextShapingContext& text_shaping_context,
                       Rml::Character prior_character) override {
        auto* face = reinterpret_cast<FaceHandleData*>(handle);
        if (!face || !face->font) return 0;
        const f32 px = static_cast<f32>(face->size);
        const f32 letter_spacing = text_shaping_context.letter_spacing;
        f32 width = 0.0f;
        char32_t prev = static_cast<char32_t>(prior_character);
        for (auto it = Rml::StringIteratorU8(string); it; ++it) {
            const char32_t cp = static_cast<char32_t>(*it);
            if (prev != 0) width += face->font->kerning_norm(prev, cp) * px;
            const MsdfGlyphEntry& g = face->font->ensure_glyph(cp);
            width += g.advance_norm * px + letter_spacing;
            prev = cp;
        }
        return static_cast<int>(std::ceil(width));
    }

    int GenerateString(Rml::RenderManager& render_manager,
                       Rml::FontFaceHandle face_handle,
                       Rml::FontEffectsHandle /*font_effects_handle*/,
                       Rml::StringView string,
                       Rml::Vector2f position,
                       Rml::ColourbPremultiplied colour,
                       float /*opacity*/,
                       const Rml::TextShapingContext& text_shaping_context,
                       Rml::TexturedMeshList& mesh_list) override {
        auto* face = reinterpret_cast<FaceHandleData*>(face_handle);
        if (!face || !face->font) return 0;
        const f32 px = static_cast<f32>(face->size);
        const f32 letter_spacing = text_shaping_context.letter_spacing;

        // First pass: ensure every codepoint is baked so atlas UVs are final before emitting quads.
        std::vector<char32_t> cps;
        for (auto it = Rml::StringIteratorU8(string); it; ++it) {
            const char32_t cp = static_cast<char32_t>(*it);
            cps.push_back(cp);
            (void)face->font->ensure_glyph(cp);
        }

        const MsdfAtlasSnapshot snap = face->font->atlas_snapshot();
        const bool has_atlas = snap.width > 0 && snap.height > 0 && !snap.rgba.empty();

        Rml::TexturedMesh tm;
        if (has_atlas) {
            const std::string uri = "yr_msdf://" + std::to_string(face->font_id) + "_v" + std::to_string(snap.version);
            tm.texture = render_manager.LoadTexture(uri);
        }

        f32 pen_x = std::floor(position.x);
        const f32 base_y = std::floor(position.y);
        f32 total_w = 0.0f;
        char32_t prev = 0;

        for (char32_t cp : cps) {
            if (prev != 0) {
                const f32 k = face->font->kerning_norm(prev, cp) * px;
                pen_x += k;
                total_w += k;
            }
            const MsdfGlyphEntry& g = face->font->ensure_glyph(cp);
            if (has_atlas && g.has_outline) {
                const f32 x0 = pen_x + g.quad_x0_norm * px;
                const f32 y0 = base_y + g.quad_y0_norm * px;
                const f32 x1 = pen_x + g.quad_x1_norm * px;
                const f32 y1 = base_y + g.quad_y1_norm * px;
                const int vbase = static_cast<int>(tm.mesh.vertices.size());
                tm.mesh.vertices.push_back({{x0, y0}, colour, {g.u0, g.v0}});
                tm.mesh.vertices.push_back({{x1, y0}, colour, {g.u1, g.v0}});
                tm.mesh.vertices.push_back({{x1, y1}, colour, {g.u1, g.v1}});
                tm.mesh.vertices.push_back({{x0, y1}, colour, {g.u0, g.v1}});
                tm.mesh.indices.push_back(vbase + 0);
                tm.mesh.indices.push_back(vbase + 1);
                tm.mesh.indices.push_back(vbase + 2);
                tm.mesh.indices.push_back(vbase + 0);
                tm.mesh.indices.push_back(vbase + 2);
                tm.mesh.indices.push_back(vbase + 3);
            }
            const f32 adv = g.advance_norm * px + letter_spacing;
            pen_x += adv;
            total_w += adv;
            prev = cp;
        }

        if (!tm.mesh.indices.empty()) {
            mesh_list.push_back(std::move(tm));
        }
        return static_cast<int>(std::ceil(total_w));
    }

    int GetVersion(Rml::FontFaceHandle handle) override {
        auto* face = reinterpret_cast<FaceHandleData*>(handle);
        if (!face || !face->font) return 0;
        return static_cast<int>(face->font->atlas_version());
    }

    void ReleaseFontResources() override {
        faces_.clear();
    }

private:
    u32 register_font(const std::string& family, std::unique_ptr<MsdfUiFont> font) {
        const u32 id = next_font_id_++;
        fonts_by_family_[family] = id;
        fonts_by_id_.emplace(id, std::move(font));
        return id;
    }

    u32 next_font_id_ = 1;
    u32 default_font_id_ = 0;
    std::unordered_map<std::string, u32> fonts_by_family_;
    std::unordered_map<u32, std::unique_ptr<MsdfUiFont>> fonts_by_id_;
    std::unordered_map<std::string, std::unique_ptr<FaceHandleData>> faces_;
};

} // namespace yr::ui::detail
