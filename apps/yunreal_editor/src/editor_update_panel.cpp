#include "editor_update_panel.hpp"
#include "editor_math.hpp"

#include "yunreal/editor/editor_app.hpp"
#include "yunreal/editor_overlay/tool_style.hpp"

#include <imgui.h>

#include <algorithm>
#include <string>
#include <utility>

namespace yr::editor {

namespace tool_style = editor_overlay::tool_style;

// ---- EditorApp: engine update ------------------------------------------------------------------

void EditorApp::check_for_updates(bool manual) {
    if (config_.engine_root.empty()) config_.engine_root = find_engine_root();
    update_check_manual_ = update_check_manual_ || manual;
    update_checker_.start(config_.engine_root, config_.update_fetch_timeout_ms);
    if (manual) status_message_ = "엔진 업데이트 확인 중...";
}

void EditorApp::poll_update_check() {
    auto result = update_checker_.take_result();
    if (!result) return;
    const bool manual = std::exchange(update_check_manual_, false);
    update_status_ = std::move(*result);
    if (manual) {
        update_dismissed_ = false; // the user asked again after "나중에"
        switch (update_status_.state) {
        case UpdateState::Available:
            status_message_ = "엔진 업데이트가 있습니다.";
            break;
        case UpdateState::UpToDate:
            status_message_ = "엔진이 최신 버전입니다.";
            break;
        case UpdateState::Skipped:
            status_message_ = "업데이트를 확인하지 못했습니다: " + update_status_.note;
            break;
        }
    }
}

bool EditorApp::has_unsaved_scene_changes() const {
    const std::filesystem::path& path = runtime_.active_scene_path();
    if (path.empty()) return false;
    ecs::World saved_world;
    const auto saved_doc = ecs::load_scene_file(saved_world, path);
    if (!saved_doc) return true;
    const auto saved = ecs::save_scene_json(saved_world, saved_doc->settings.value_or(ecs::SceneSettings{}));
    const auto live = ecs::save_scene_json(runtime_.world(), runtime_.active_scene_settings());
    return !saved || !live || *saved != *live;
}

Result<void> EditorApp::start_engine_update(bool save_scene) {
    if (save_scene) {
        if (auto saved = save_active_scene(); !saved) return saved;
    }
    const std::filesystem::path scene = runtime_.active_scene_path();
    if (auto r = launch_engine_updater({
            .engine_root = config_.engine_root,
            .scene = scene,
            .project = find_scene_project(scene, config_.engine_root),
            .headless = config_.headless,
        });
        !r) {
        return r;
    }
    exit_requested_ = true;
    return {};
}

// ---- Panels ------------------------------------------------------------------------------------

namespace {

constexpr const char* kChangelogPopup = "변경 내역###update_changelog";
constexpr const char* kConfirmPopup = "엔진 업데이트###update_confirm";

void begin_dialog_layout(f32 width) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetWorkCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2((std::min)(width, vp->WorkSize.x - 4.0f * tool_style::kGap), 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 16.0f));
}

/// Moves the cursor so that a row of buttons `width` wide ends at the right edge.
void align_right(f32 width) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (std::max)(0.0f, ImGui::GetContentRegionAvail().x - width));
}

void draw_changelog_dialog(EditorApp& app, bool& open_confirm) {
    begin_dialog_layout(720.0f);
    const bool open = ImGui::BeginPopupModal(kChangelogPopup, nullptr,
                                             ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();
    if (!open) return;
    const UpdateStatus& st = app.update_status();
    ImGui::Text("origin/main에 새 커밋 %u개", st.commit_count);
    ImGui::Dummy(ImVec2(0.0f, tool_style::kTight));
    const f32 list_height = (std::min)(ImGui::GetMainViewport()->WorkSize.y * 0.5f, 400.0f);
    if (ImGui::BeginTable("commits", 2, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter,
                          ImVec2(0.0f, list_height))) {
        ImGui::TableSetupColumn("hash", ImGuiTableColumnFlags_WidthFixed, 88.0f);
        ImGui::TableSetupColumn("subject", ImGuiTableColumnFlags_WidthStretch);
        for (const std::string& line : st.commits) {
            const usize space = line.find(' ');
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", line.substr(0, space).c_str());
            ImGui::TableNextColumn();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(space == std::string::npos ? "" : line.c_str() + space + 1);
            ImGui::PopTextWrapPos();
        }
        if (st.commit_count > st.commits.size()) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(1);
            ImGui::TextDisabled("외 %u개", st.commit_count - static_cast<u32>(st.commits.size()));
        }
        ImGui::EndTable();
    }
    ImGui::Dummy(ImVec2(0.0f, tool_style::kTight));
    align_right(tool_style::button_width("업데이트") + tool_style::kGap + tool_style::button_width("닫기"));
    if (ImGui::Button("업데이트##changelog")) {
        open_confirm = true;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("닫기")) ImGui::CloseCurrentPopup();
    ImGui::SetItemDefaultFocus();
    ImGui::EndPopup();
}

void draw_confirm_dialog(EditorApp& app) {
    begin_dialog_layout(560.0f);
    const bool open = ImGui::BeginPopupModal(kConfirmPopup, nullptr,
                                             ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();
    if (!open) return;
    ImGui::PushTextWrapPos(0.0f);
    const auto start = [&](bool save) {
        app.defer_ui_action([&app, save] {
            if (auto r = app.start_engine_update(save); !r) {
                app.set_status_message("업데이트를 시작하지 못했습니다: " + r.error().message);
            }
        });
        ImGui::CloseCurrentPopup();
    };
    if (const std::string& blocker = app.update_status().blocker; !blocker.empty()) {
        ImGui::TextUnformatted("지금은 업데이트할 수 없습니다.");
        ImGui::TextUnformatted(blocker.c_str());
        ImGui::TextDisabled("정리한 뒤 엔진 메뉴의 \"업데이트 확인\"을 다시 누르십시오.");
        ImGui::PopTextWrapPos();
        ImGui::Dummy(ImVec2(0.0f, tool_style::kGap));
        align_right(tool_style::button_width("닫기"));
        if (ImGui::Button("닫기")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    ImGui::TextUnformatted("에디터를 닫고 새 버전을 받아 빌드한 뒤 다시 엽니다. 빌드하는 동안에는 창이 보이지 않습니다.");
    ImGui::TextUnformatted("실패하면 지금 버전으로 되돌리고 다시 엽니다.");
    ImGui::TextDisabled("진행 기록: %s",
                        detail::path_to_utf8((app.config().engine_root / "build" / "update" / "logs").make_preferred()).c_str());
    if (app.update_unsaved()) {
        ImGui::Dummy(ImVec2(0.0f, tool_style::kTight));
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "저장하지 않은 장면 변경이 있습니다.");
    }
    ImGui::PopTextWrapPos();
    ImGui::Dummy(ImVec2(0.0f, tool_style::kGap));
    const f32 cancel_width = tool_style::kGap + tool_style::button_width("취소");
    if (app.update_unsaved()) {
        align_right(tool_style::button_width("저장하고 업데이트") + tool_style::kGap +
                    tool_style::button_width("저장하지 않고 업데이트") + cancel_width);
        if (ImGui::Button("저장하고 업데이트")) start(true);
        ImGui::SameLine();
        if (ImGui::Button("저장하지 않고 업데이트")) start(false);
    } else {
        align_right(tool_style::button_width("업데이트") + cancel_width);
        if (ImGui::Button("업데이트##confirm")) start(false);
    }
    ImGui::SameLine();
    if (ImGui::Button("취소")) ImGui::CloseCurrentPopup();
    ImGui::SetItemDefaultFocus();
    ImGui::EndPopup();
}

} // namespace

f32 draw_update_banner(EditorApp& app) {
    app.poll_update_check();
    const auto& report = app.update_report();
    if (!report && !app.update_banner_visible()) return 0.0f;

    const bool failed = report && !report->ok;
    const f32 rows = failed ? 2.0f * tool_style::kRowHeight + tool_style::kTight : tool_style::kRowHeight;
    const f32 height = rows + 2.0f * tool_style::kGap;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, height));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, failed ? ImVec4(0.36f, 0.13f, 0.13f, 1.0f) : ImVec4(0.10f, 0.23f, 0.40f, 1.0f));
    ImGui::Begin("##engine_update_banner", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);

    ImGui::AlignTextToFramePadding();
    if (report) {
        ImGui::TextUnformatted(report->message.c_str());
        if (failed) {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("로그: %s", report->log_path.c_str());
            ImGui::SameLine(0.0f, 2.0f * tool_style::kGap);
            if (ImGui::Button("경로 복사")) ImGui::SetClipboardText(report->log_path.c_str());
            ImGui::SameLine();
        } else {
            ImGui::SameLine(0.0f, 2.0f * tool_style::kGap);
        }
        if (ImGui::Button("닫기##report")) app.dismiss_update_report();
        ImGui::End();
        return height;
    }

    bool open_confirm = false;
    ImGui::Text("엔진 업데이트 있음 (%u개 커밋)", app.update_status().commit_count);
    ImGui::SameLine(0.0f, 2.0f * tool_style::kGap);
    if (ImGui::Button("변경 내역")) ImGui::OpenPopup(kChangelogPopup);
    ImGui::SameLine();
    if (ImGui::Button("업데이트##banner")) open_confirm = true;
    ImGui::SameLine();
    if (ImGui::Button("나중에")) app.dismiss_update();
    draw_changelog_dialog(app, open_confirm);
    if (open_confirm) {
        app.refresh_update_unsaved();
        ImGui::OpenPopup(kConfirmPopup);
    }
    draw_confirm_dialog(app);
    ImGui::End();
    return height;
}

void draw_engine_menu(EditorApp& app) {
    if (ImGui::Button("엔진")) ImGui::OpenPopup("engine_menu");
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + tool_style::kTight));
    if (ImGui::BeginPopup("engine_menu")) {
        if (ImGui::MenuItem("업데이트 확인", nullptr, false, !app.update_check_running())) app.check_for_updates(true);
        ImGui::EndPopup();
    }
}

} // namespace yr::editor
