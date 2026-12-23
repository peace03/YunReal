#include <catch2/catch_test_macros.hpp>

#include "yunreal/editor/editor_app.hpp"

#include <imgui.h>

#include <cstdlib>
#include <filesystem>

// Dear ImGui itself drops the RGB tint for ImFontGlyph::Colored glyphs (ImFont::RenderText).
// The RHI renderer relies on that, so this guards it against ImGui / FreeType upgrades.
TEST_CASE("Editor: color emoji vertices ignore the text tint but keep alpha", "[editor][font]") {
    const std::filesystem::path emoji_path = "C:/Windows/Fonts/seguiemj.ttf";
    if (!std::filesystem::exists(emoji_path)) {
        SKIP("seguiemj.ttf is not installed.");
    }

    IMGUI_CHECKVERSION();
    ImGuiContext* ctx = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(320, 180);
    const bool has_hangul = yr::editor::load_korean_font(io, "C:/Windows/Fonts/malgun.ttf");
    if (!has_hangul) {
        io.Fonts->AddFontDefault();
    }
    REQUIRE(yr::editor::merge_emoji_font(io, emoji_path));
    unsigned char* px = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
    REQUIRE(px != nullptr);

    for (const ImVec4 tint : {ImVec4(1, 0, 0, 0.5f), ImVec4(0, 0, 1, 0.5f)}) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(ImVec2(300, 150)); // wide enough that no glyph is clipped
        ImGui::Begin("tint");
        ImGui::TextColored(tint, "%s", has_hangul ? "A\xED\x95\x9C\xF0\x9F\x98\x80\xF0\x9F\x9A\x80"
                                                  : "A\xF0\x9F\x98\x80\xF0\x9F\x9A\x80");
        const ImU32 text_col = ImGui::GetColorU32(tint);
        const ImDrawList* list = ImGui::GetWindowDrawList();
        ImFont* font = ImGui::GetFont();
        ImFontBaked* baked = font->GetFontBaked(font->LegacySize);
        REQUIRE(baked != nullptr);

        auto check_glyph = [&](ImWchar code, bool colored) {
            CAPTURE(static_cast<unsigned>(code));
            const ImFontGlyph* glyph = baked->FindGlyphNoFallback(code);
            REQUIRE(glyph != nullptr);
            CHECK((glyph->Colored != 0) == colored);
            const ImU32 expected = colored ? (text_col | ~IM_COL32_A_MASK) : text_col;
            int quads = 0;
            for (const ImDrawVert& v : list->VtxBuffer) {
                if (v.uv.x == glyph->U0 && v.uv.y == glyph->V0) {
                    ++quads;
                    CHECK(v.col == expected);
                }
            }
            CHECK(quads == 1);
        };
        check_glyph('A', false);
        if (has_hangul) {
            check_glyph(0xD55C, false);
        }
        check_glyph(0x1F600, true);
        check_glyph(0x1F680, true);

        ImGui::End();
        ImGui::Render();
    }

    // The atlas must hold real chroma for the emoji, otherwise an untinted quad is just white.
    ImFont* font0 = io.Fonts->Fonts[0];
    const ImFontGlyph* face = font0->GetFontBaked(font0->LegacySize)->FindGlyphNoFallback(0x1F600);
    REQUIRE(face != nullptr);
    int chromatic = 0;
    for (int y = static_cast<int>(face->V0 * static_cast<float>(h));
         y < static_cast<int>(face->V1 * static_cast<float>(h)); ++y) {
        for (int x = static_cast<int>(face->U0 * static_cast<float>(w));
             x < static_cast<int>(face->U1 * static_cast<float>(w)); ++x) {
            const unsigned char* p = px + (static_cast<size_t>(y) * w + x) * 4;
            chromatic += (p[3] > 128 && std::abs(p[0] - p[2]) > 60) ? 1 : 0;
        }
    }
    CHECK(chromatic > 10);
    ImGui::DestroyContext(ctx);
}
