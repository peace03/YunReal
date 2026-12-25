#include "yunreal/editor_overlay/tool_style.hpp"

#include "yunreal/core/source_path.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <string>
#include <system_error>

namespace yr::editor_overlay::tool_style {

void apply() {
    ImGui::StyleColorsDark();
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowPadding = ImVec2(kPanelPadding, kGap);
    st.FramePadding = ImVec2(kGap, kMicro);
    st.ItemSpacing = ImVec2(kGap, kTight);
    st.ItemInnerSpacing = ImVec2(kTight, kTight);
    st.CellPadding = ImVec2(kGap, kMicro);
    st.IndentSpacing = 16.0f;
    st.ScrollbarSize = 12.0f;
    st.GrabMinSize = 8.0f;
    st.WindowRounding = 4.0f;
    st.ChildRounding = 2.0f;
    st.PopupRounding = 4.0f;
    st.FrameRounding = 2.0f;
    st.GrabRounding = 2.0f;
    st.TabRounding = 2.0f;
    st.ScrollbarRounding = 2.0f;
    st.SeparatorTextPadding = ImVec2(0.0f, kMicro);
    st.WindowMinSize = ImVec2(200.0f, 72.0f);
    // Text stays above 4.5:1 even over a white scene.
    st.Colors[ImGuiCol_WindowBg].w = 0.94f;
    st.Colors[ImGuiCol_TextDisabled] = ImVec4(0.66f, 0.69f, 0.73f, 1.0f);
    st.Colors[ImGuiCol_NavCursor] = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
}

std::filesystem::path korean_font_path() {
    const std::filesystem::path rel = "assets/fonts/noto_sans_kr/NotoSansKR-Regular.otf";
    std::error_code ec;
    for (std::filesystem::path dir : {std::filesystem::current_path(ec), yr::source_path(__FILE__).parent_path()}) {
        for (int depth = 0; depth < 10 && !dir.empty(); ++depth) {
            if (std::filesystem::is_regular_file(dir / rel, ec)) return (dir / rel).lexically_normal();
            const std::filesystem::path parent = dir.parent_path();
            if (parent == dir) break;
            dir = parent;
        }
    }
    return {};
}

bool add_font(ImFontAtlas& atlas) {
    if (const std::filesystem::path path = korean_font_path(); !path.empty()) {
        const std::u8string utf8 = path.generic_u8string();
        if (atlas.AddFontFromFileTTF(reinterpret_cast<const char*>(utf8.c_str()), kFontPx) != nullptr) return true;
    }
    atlas.AddFontDefault();
    return false;
}

void field_label(const char* text, const char* tip) {
    const char* end = ImGui::FindRenderedTextEnd(text);
    const f32 column = ImGui::GetCursorPosX() + kLabelColumn;
    const f32 width = kLabelColumn - kGap;
    const bool cut = ImGui::CalcTextSize(text, end).x > width;
    ImGui::AlignTextToFramePadding();
    if (cut) {
        const ImVec2 pos(ImGui::GetCursorScreenPos().x, ImGui::GetCursorScreenPos().y + ImGui::GetStyle().FramePadding.y);
        const f32 line = ImGui::GetTextLineHeight();
        ImGui::Dummy(ImVec2(width, line));
        ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), pos, ImVec2(pos.x + width, pos.y + line),
                                  pos.x + width, text, end, nullptr);
    } else {
        ImGui::TextUnformatted(text, end);
    }
    if ((tip != nullptr || cut) && ImGui::IsItemHovered()) {
        if (tip != nullptr) ImGui::SetTooltip("%s", tip);
        else ImGui::SetTooltip("%.*s", static_cast<int>(end - text), text);
    }
    ImGui::SameLine(column);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

void section(const char* text) {
    ImGui::Dummy(ImVec2(0.0f, kTight));
    ImGui::SeparatorText(text);
}

void same_line_if_fits(f32 item_width) {
    const f32 right = ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + item_width <= right) ImGui::SameLine();
}

f32 button_width(const char* text) {
    return ImGui::CalcTextSize(text, nullptr, true).x + 2.0f * ImGui::GetStyle().FramePadding.x;
}

f32 checkbox_width(const char* text) {
    return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(text, nullptr, true).x;
}

} // namespace yr::editor_overlay::tool_style
