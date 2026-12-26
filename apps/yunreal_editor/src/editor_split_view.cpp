// Split view: clay or wireframe on the left of a draggable divider, the final image on the right.
// The idea comes from nano-code2video (NVlabs/nanolize, Apache-2.0); design reference only, no code of it.
#include "editor_split_view.hpp"
#include "editor_math.hpp"

#include "yunreal/asset/split_compare.hpp"
#include "yunreal/editor/editor_app.hpp"
#include "yunreal/editor_overlay/tool_style.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

namespace yr::editor {

namespace tool_style = editor_overlay::tool_style;
using runtime::DebugView;

namespace {

struct ViewChoice {
    DebugView view;
    const char* aov;
    const char* label;
};
constexpr std::array<ViewChoice, 3> kChoices{{{DebugView::Off, "", "끔"},
                                              {DebugView::Clay, "clay", "클레이"},
                                              {DebugView::Wireframe, "wireframe", "와이어프레임"}}};
constexpr const char* kFinalLabel = "최종 렌더";

[[nodiscard]] const ViewChoice& choice(DebugView view) { return kChoices[static_cast<usize>(view)]; }

/// Name tag in a bottom corner of its side; left out when the side is too narrow for it.
void draw_tag(ImDrawList* dl, const char* text, f32 left, f32 right, f32 bottom, bool align_right) {
    const ImVec2 size = ImGui::CalcTextSize(text);
    const f32 width = size.x + 2.0f * tool_style::kGap;
    if (right - left < width + 2.0f * tool_style::kGap) return;
    const ImVec2 box(std::floor(align_right ? right - tool_style::kGap - width : left + tool_style::kGap),
                     std::floor(bottom - tool_style::kGap - size.y - 2.0f * tool_style::kMicro));
    dl->AddRectFilled(box, ImVec2(box.x + width, box.y + size.y + 2.0f * tool_style::kMicro), IM_COL32(15, 18, 24, 224), 4.0f);
    dl->AddText(ImVec2(box.x + tool_style::kGap, box.y + tool_style::kMicro), IM_COL32(230, 238, 250, 255), text);
}

} // namespace

Result<std::filesystem::path> EditorApp::export_split_compare(const std::filesystem::path& output) {
    const DebugView view = runtime_.debug_view();
    if (!initialized_ || view == DebugView::Off) {
        return make_error(ErrorCode::InvalidArgument, "클레이나 와이어프레임을 먼저 고르십시오.");
    }
    const auto stamp = std::chrono::system_clock::now().time_since_epoch();
    const std::string id = std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(stamp).count());
    const std::string scene = detail::path_to_utf8(runtime_.active_scene_path().filename().replace_extension().replace_extension().replace_extension());
    std::filesystem::path page_path = output;
    std::error_code ec;
    if (page_path.empty()) {
        page_path = std::filesystem::current_path(ec) / "captures" / "split_compare" /
                    detail::path_from_utf8(std::format("{}_{}_{}.html", scene, choice(view).aov, id));
    }

    // Both images come from one frame at the output size, whatever the quality preset renders at.
    struct TempDir {
        std::filesystem::path path;
        ~TempDir() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } const temp{std::filesystem::temp_directory_path(ec) / ("yr_split_" + id)};
    auto files = runtime_.capture_aov({.width = config_.width, .height = config_.height, .aovs = {choice(view).aov, "lit"},
                                       .output_dir = detail::path_to_utf8(temp.path), .frames = 1});
    if (!files) return std::unexpected(files.error());
    const auto read = [&](const char* aov) {
        std::ifstream in(temp.path / (std::string(aov) + ".png"), std::ios::binary);
        return std::vector<u8>{std::istreambuf_iterator<char>(in), {}};
    };
    if (auto r = asset::write_split_compare_html(page_path, {.title = std::format("{}: {} · {}", scene, choice(view).label, kFinalLabel),
                                                             .left = {.image = read(choice(view).aov), .label = choice(view).label},
                                                             .right = {.image = read("lit"), .label = kFinalLabel},
                                                             .position = split_position_});
        !r) {
        return std::unexpected(r.error());
    }
    return page_path;
}

void draw_split_view_menu(EditorApp& app) {
    const DebugView current = app.runtime().debug_view();
    const std::string label = (current == DebugView::Off ? std::string("분할 비교") : std::string("분할 비교: ") + choice(current).label) + "###split_view";
    if (ImGui::Button(label.c_str())) ImGui::OpenPopup("split_view_menu");
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + tool_style::kTight));
    if (!ImGui::BeginPopup("split_view_menu")) return;
    ImGui::TextDisabled("왼쪽 화면");
    for (const ViewChoice& c : kChoices) {
        if (ImGui::RadioButton(c.label, current == c.view)) app.runtime().set_debug_view(c.view);
        if (c.view != DebugView::Wireframe) ImGui::SameLine(0.0f, 2.0f * tool_style::kGap);
    }
    ImGui::BeginDisabled(current == DebugView::Off);
    ImGui::Dummy(ImVec2(0.0f, tool_style::kTight));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("경계 위치");
    ImGui::SameLine();
    f32 percent = app.split_position() * 100.0f;
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::SliderFloat("##split_position", &percent, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) {
        app.set_split_position(percent / 100.0f);
    }
    ImGui::Dummy(ImVec2(0.0f, tool_style::kTight));
    if (ImGui::Button("비교 페이지 저장 (HTML)", ImVec2(-FLT_MIN, 0.0f))) {
        app.defer_ui_action([&app] {
            const auto page = app.export_split_compare();
            app.set_status_message(page ? "비교 페이지 저장: " + detail::path_to_utf8(*page)
                                        : "비교 페이지를 저장하지 못했습니다: " + page.error().message);
        });
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::EndPopup();
}

void draw_split_view(EditorApp& app, ImVec2 rect_min, ImVec2 rect_size, const char* right_label) {
    const ViewChoice& view = choice(app.runtime().debug_view());
    if (view.view == DebugView::Off) return;
    const rhi::TextureHandle texture = app.runtime().aov_texture(view.aov);
    if (!texture.is_valid()) return; // chosen during this frame: the next one renders it
    const ImVec2 rect_max(rect_min.x + rect_size.x, rect_min.y + rect_size.y);
    const auto divider = [&] { return std::round(rect_min.x + rect_size.x * app.split_position()); };

    // Submitted before the gizmo, so a drag on the divider never moves the selected entity.
    constexpr f32 kHit = 24.0f;
    const f32 hit_x = std::clamp(divider() - 0.5f * kHit, rect_min.x, (std::max)(rect_min.x, rect_max.x - kHit));
    ImGui::SetCursorScreenPos(ImVec2(hit_x, rect_min.y));
    ImGui::InvisibleButton("##split_divider", ImVec2(kHit, rect_size.y));
    const bool active = ImGui::IsItemActive();
    const bool hot = active || ImGui::IsItemHovered();
    if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    const f32 mouse_x = ImGui::GetIO().MousePos.x;
    static f32 grab = 0.0f; // pointer to divider distance when the drag began
    if (ImGui::IsItemActivated()) grab = mouse_x - (rect_min.x + rect_size.x * app.split_position());
    if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) app.set_split_position((mouse_x - grab - rect_min.x) / rect_size.x);
    if (hot && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) app.set_split_position(0.5f);

    const f32 x = divider();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (x > rect_min.x) { // same rectangle as the final image, clipped: both sides line up pixel for pixel
        dl->PushClipRect(rect_min, ImVec2(x, rect_max.y), true);
        dl->AddImage(ImGuiRhiRenderer::encode_texture_id(texture), rect_min, rect_max);
        dl->PopClipRect();
    }
    dl->PushClipRect(rect_min, rect_max, true);
    dl->AddRectFilled(ImVec2(x - 2.0f, rect_min.y), ImVec2(x + 2.0f, rect_max.y), IM_COL32(0, 0, 0, 160));
    const ImU32 color = hot ? IM_COL32(120, 190, 255, 255) : IM_COL32(255, 255, 255, 255);
    dl->AddRectFilled(ImVec2(x - 1.0f, rect_min.y), ImVec2(x + 1.0f, rect_max.y), color);
    const f32 y = std::round(rect_min.y + 0.5f * rect_size.y);
    dl->AddCircleFilled(ImVec2(x, y), 13.0f, IM_COL32(0, 0, 0, 160));
    dl->AddCircleFilled(ImVec2(x, y), 12.0f, color);
    for (const f32 s : {-1.0f, 1.0f}) {
        const ImVec2 tip(x + s * 8.0f, y), a(x + s * 4.0f, y - 4.0f), b(x + s * 4.0f, y + 4.0f);
        dl->AddTriangleFilled(tip, s < 0.0f ? b : a, s < 0.0f ? a : b, IM_COL32(15, 18, 24, 255));
    }
    draw_tag(dl, view.label, rect_min.x, x, rect_max.y, false);
    draw_tag(dl, right_label, x, rect_max.x, rect_max.y, true);
    dl->PopClipRect();
}

} // namespace yr::editor
