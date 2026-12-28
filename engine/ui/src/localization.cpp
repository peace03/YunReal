#include "yunreal/ui/localization.hpp"
#include "yunreal/ui/ui_backend.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>

namespace yr::ui {

namespace loc_detail {

struct StringTableJson {
    std::string fallback = "en";
    std::map<std::string, std::map<std::string, std::string>> locales;
};

} // namespace loc_detail

void StringTable::set(std::string_view locale, std::string_view key, std::string value) {
    if (locale.empty() || key.empty()) return;
    table_[std::string(locale)][std::string(key)] = std::move(value);
}

bool StringTable::has_locale(std::string_view locale) const noexcept {
    return table_.contains(locale);
}

std::vector<std::string> StringTable::locales() const {
    std::vector<std::string> out;
    out.reserve(table_.size());
    for (const auto& [loc, _] : table_) {
        out.push_back(loc);
    }
    return out;
}

usize StringTable::entry_count(std::string_view locale) const noexcept {
    const auto it = table_.find(locale);
    return it == table_.end() ? 0u : it->second.size();
}

std::string StringTable::translate(std::string_view locale, std::string_view key) const {
    if (const auto lit = table_.find(locale); lit != table_.end()) {
        if (const auto kit = lit->second.find(key); kit != lit->second.end()) {
            return kit->second;
        }
    }
    if (!fallback_locale_.empty() && fallback_locale_ != locale) {
        if (const auto fit = table_.find(fallback_locale_); fit != table_.end()) {
            if (const auto kit = fit->second.find(key); kit != fit->second.end()) {
                return kit->second;
            }
        }
    }
    return std::string(key);
}

std::string StringTable::all_text(std::string_view locale) const {
    std::string out;
    for (char c = '!'; c <= '~'; ++c) out += c; // numbers, names and paths filled in at run time
    for (const std::string_view source : {locale, std::string_view(fallback_locale_)}) {
        if (const auto it = table_.find(source); it != table_.end()) {
            for (const auto& [key, _] : it->second) out += translate(locale, key);
        }
    }
    return out;
}

std::string StringTable::format(
    std::string_view locale,
    std::string_view key,
    std::span<const std::pair<std::string_view, std::string_view>> params) const {
    std::string out = translate(locale, key);
    for (const auto& [k, v] : params) {
        const std::string token = "{" + std::string(k) + "}";
        usize pos = 0;
        while ((pos = out.find(token, pos)) != std::string::npos) {
            out.replace(pos, token.size(), v);
            pos += v.size();
        }
    }
    return out;
}

void StringTable::add_pseudo_locale(std::string_view source_locale, std::string_view target_locale) {
    const auto it = table_.find(source_locale);
    if (it == table_.end()) return;
    auto& dst = table_[std::string(target_locale)];
    for (const auto& [k, v] : it->second) {
        std::string expanded;
        expanded.reserve(v.size() + v.size() / 2 + 8);
        expanded += "[";
        bool in_placeholder = false;
        for (char c : v) {
            if (c == '{') in_placeholder = true;
            if (c == '}') in_placeholder = false;
            if (!in_placeholder) {
                switch (c) {
                    case 'a': expanded += "\xC3\xA1"; break; // á
                    case 'e': expanded += "\xC3\xA9"; break; // é
                    case 'i': expanded += "\xC3\xAD"; break; // í
                    case 'o': expanded += "\xC3\xB3"; break; // ó
                    case 'u': expanded += "\xC3\xBA"; break; // ú
                    case 'A': expanded += "\xC3\x81"; break; // Á
                    case 'E': expanded += "\xC3\x89"; break; // É
                    default: expanded.push_back(c); break;
                }
            } else {
                expanded.push_back(c);
            }
        }
        const usize extra = (std::max<usize>)(2u, v.size() / 4u);
        expanded.push_back(' ');
        for (usize i = 0; i < extra; ++i) expanded.push_back('~');
        expanded += "]";
        dst[k] = std::move(expanded);
    }
}

Result<void> StringTable::load_json(std::string_view json) {
    loc_detail::StringTableJson parsed;
    if (auto ec = glz::read<glz::opts{.error_on_unknown_keys = false}>(parsed, json); ec) {
        return make_error(ErrorCode::ParseError, "Failed to parse localization StringTable JSON.");
    }
    fallback_locale_ = parsed.fallback.empty() ? "en" : std::move(parsed.fallback);
    table_.clear();
    for (auto& [loc, entries] : parsed.locales) {
        auto& dst = table_[loc];
        for (auto& [k, v] : entries) {
            dst[k] = std::move(v);
        }
    }
    return {};
}

void StringTable::merge(const StringTable& other) {
    for (const auto& [locale, entries] : other.table_) {
        for (const auto& [key, value] : entries) table_[locale].insert_or_assign(key, value);
    }
}

Result<std::string> StringTable::to_json() const {
    loc_detail::StringTableJson out;
    out.fallback = fallback_locale_;
    for (const auto& [loc, entries] : table_) {
        auto& dst = out.locales[loc];
        for (const auto& [k, v] : entries) {
            dst[k] = v;
        }
    }
    std::string json;
    if (glz::write_json(out, json)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize StringTable JSON.");
    }
    return json;
}

StringTable make_default_frontend_strings() {
    StringTable st;
    st.set_fallback_locale("en");

    auto add = [&](std::string_view key, const char* ko, const char* en, const char* ja, const char* de) {
        st.set("ko", key, ko);
        st.set("en", key, en);
        st.set("ja", key, ja);
        st.set("de", key, de);
    };

    add("game.title", "YUNREAL // 심해 기지", "YUNREAL // ABYSS STATION", "YUNREAL // 深海基地", "YUNREAL // TIEFSEE-BASIS");
    add("game.subtitle", "AI-네이티브 3D 인터랙티브 프론트엔드", "AI-Native 3D Interactive Frontend",
        "AIネイティブ 3D フロントエンド", "KI-Natives 3D-Frontend");

    // Title screen
    add("title.new_game", "새 게임 시작", "New Game", "ニューゲーム", "Neues Spiel");
    add("title.save_load", "저장 / 불러오기", "Save / Load", "セーブ / ロード", "Speichern / Laden");
    add("title.settings", "환경 설정", "Settings", "設定", "Einstellungen");
    add("title.ending_preview", "엔딩 보기", "View Ending", "エンディング", "Ende ansehen");
    add("title.credits", "크레딧", "Credits", "クレジット", "Mitwirkende");
    add("credits.header", "크레딧", "Credits", "クレジット", "Mitwirkende");
    add("credits.back", "뒤로", "Back", "戻る", "Zurück");
    add("title.quit", "종료", "Quit", "終了", "Beenden");
    add("title.hint", "방향키 / 패드 D-Pad 이동 · Enter / A 확인 · Esc / B 뒤로",
        "Arrows / D-Pad Move · Enter / A Confirm · Esc / B Back",
        "方向キー / D-Pad 移動 · Enter / A 決定 · Esc / B 戻る",
        "Pfeile / D-Pad Navigieren · Enter / A Bestätigen · Esc / B Zurück");

    // Save / Load screen
    add("saveload.header", "델타 세이브 슬롯", "Delta Save Slots", "差分セーブスロット", "Delta-Speicherplätze");
    add("saveload.slot1", "슬롯 1", "Slot 1", "スロット 1", "Platz 1");
    add("saveload.slot2", "슬롯 2", "Slot 2", "スロット 2", "Platz 2");
    add("saveload.slot3", "슬롯 3", "Slot 3", "スロット 3", "Platz 3");
    add("saveload.empty", "비어 있음", "Empty", "空きスロット", "Leer");
    add("saveload.save_btn", "현재 슬롯 저장", "Save Selected", "選択スロットに保存", "Auswahl speichern");
    add("saveload.load_btn", "선택 슬롯 불러오기", "Load Selected", "選択スロットをロード", "Auswahl laden");
    add("saveload.back", "뒤로", "Back", "戻る", "Zurück");

    add("saveload.active", "선택한 슬롯:", "Selected slot:", "選択中のスロット:", "Gewählter Platz:");
    add("saveload.saved", "저장했습니다", "Saved", "セーブしました", "Gespeichert");
    add("saveload.save_failed", "저장 실패", "Save failed", "セーブ失敗", "Speichern fehlgeschlagen");
    add("saveload.load_failed", "불러오기 실패", "Load failed", "ロード失敗", "Laden fehlgeschlagen");
    add("saveload.nothing_to_save", "진행 중인 게임이 없습니다", "No game in progress", "進行中のゲームがありません",
        "Kein laufendes Spiel");

    // Loading screen
    add("loading.header", "장면 불러오는 중...", "Loading Scene...", "シーンを読み込み中...", "Szene wird geladen...");
    add("loading.tip", "팁: 일시정지 메뉴에서 입력과 오디오 스냅샷이 원자적으로 복원됩니다.",
        "Tip: Input context and audio snapshot restore atomically on Pause/Settings.",
        "ヒント: 一時停止時に操作と音声スナップショットが原子的に復元されます。",
        "Tipp: Eingabe und Audio-Snapshot werden atomar wiederhergestellt.");

    // Gameplay HUD
    add("hud.objective", "목표: 시설 구역 탐색 및 상태 점검", "Objective: Explore Sector & Inspect Systems",
        "目標: 施設エリアを探索して点検する", "Ziel: Sektor erkunden und Systeme prüfen");
    add("hud.subtitle_sample", "[자막] 수압 격벽 점검 완료. 전 구역 정상 작동 중.",
        "[Subtitle] Bulkhead pressure check complete. All systems nominal.",
        "[字幕] 隔壁の圧力確認完了。全システム正常稼働中。",
        "[Untertitel] Schottdruckprüfung abgeschlossen. Alle Systeme nominal.");
    add("hud.controls", "Esc / Start: 일시정지", "Esc / Start: Pause", "Esc / Start: ポーズ", "Esc / Start: Pause");

    // Pause screen
    add("pause.header", "일시정지", "Paused", "一時停止", "Pausiert");
    add("pause.resume", "게임 계속하기", "Resume", "ゲームに戻る", "Fortsetzen");
    add("pause.saveload", "저장 / 불러오기", "Save / Load", "セーブ / ロード", "Speichern / Laden");
    add("pause.settings", "환경 설정", "Settings", "設定", "Einstellungen");
    add("pause.ending", "엔딩으로 이동", "Complete Mission", "エンディングへ", "Mission abschließen");
    add("pause.title", "타이틀로 돌아가기", "Return to Title", "タイトルへ戻る", "Zum Titelbildschirm");

    // Settings screen
    add("settings.header", "환경 설정", "Settings", "環境設定", "Einstellungen");
    add("settings.resolution", "해상도", "Resolution", "解像度", "Auflösung");
    add("settings.window_mode", "화면 모드", "Display Mode", "表示モード", "Anzeigemodus");
    add("settings.preset", "그래픽 프리셋", "Graphics Preset", "品質プリセット", "Grafikvoreinstellung");
    add("settings.preset_low", "낮음: 렌더 해상도 50~77% (자동), 안개·블룸·AO 끔, 프로브 GI",
        "Low: 50-77% render resolution (automatic), no fog, bloom or AO, probe GI",
        "低: レンダー解像度 50～77%（自動）、霧・ブルーム・AO オフ、プローブ GI",
        "Niedrig: 50-77 % Renderauflösung (automatisch), ohne Nebel, Bloom und AO, Probe-GI");
    add("settings.preset_medium", "중간: 렌더 해상도 67~100% (자동), 그림자 해상도 절반, RT 절반 해상도",
        "Medium: 67-100% render resolution (automatic), half shadow resolution, half-resolution RT",
        "中: レンダー解像度 67～100%（自動）、影の解像度半分、RT 半解像度",
        "Mittel: 67-100 % Renderauflösung (automatisch), halbe Schattenauflösung, RT in halber Auflösung");
    add("settings.preset_high", "높음: 장면이 정한 그대로, 원래 해상도",
        "High: as authored, native resolution", "高: シーンの設定どおり、ネイティブ解像度",
        "Hoch: wie gestaltet, native Auflösung");
    add("settings.preset_ultra", "최고: 높음 + 4096 그림자", "Ultra: High with 4096 shadows",
        "最高: 高 + 4096 シャドウ", "Ultra: Hoch mit 4096er-Schatten");
    add("settings.recommended", "권장:", "recommended:", "推奨:", "empfohlen:");
    add("settings.master_vol", "마스터 음량", "Master Volume", "マスター音量", "Gesamtlautstärke");
    add("settings.music_vol", "배경음 음량", "Music Volume", "BGM 音量", "Musiklautstärke");
    add("settings.sfx_vol", "효과음 음량", "SFX Volume", "効果音音量", "Effektlautstärke");
    add("settings.subtitles", "자막 표시", "Subtitles", "字幕表示", "Untertitel");
    add("settings.mouse_sens", "마우스 감도", "Mouse Sensitivity", "マウス感度", "Mausempfindlichkeit");
    add("settings.pad_sens", "패드 스틱 감도", "Stick Sensitivity", "スティック感度", "Stick-Empfindlichkeit");
    add("settings.invert_y", "시점 상하 반전", "Invert Look Y", "視点の上下反転", "Blick-Y invertieren");
    add("settings.locale", "언어", "Language", "言語", "Sprache");
    add("settings.apply", "적용 및 돌아가기", "Apply & Back", "適用して戻る", "Übernehmen & Zurück");
    add("settings.back", "취소", "Cancel", "キャンセル", "Abbrechen");

    // Camera comfort screen (Phase K)
    add("settings.camera", "카메라·멀미 방지", "Camera Comfort", "カメラ・酔い対策", "Kamerakomfort");
    add("camera.header", "카메라·멀미 방지", "Camera Comfort", "カメラ・酔い対策", "Kamerakomfort");
    add("camera.shake", "카메라 흔들림", "Camera Shake", "カメラの揺れ", "Kamerawackeln");
    add("camera.head_bob", "걷기 흔들림", "Head Bob", "歩行の揺れ", "Kopfbewegung");
    add("camera.fov", "시야각 (세로)", "Field of View (vertical)", "視野角（縦）", "Sichtfeld (vertikal)");
    add("camera.fov_scene", "기본", "Default", "標準", "Standard");
    add("camera.fov_kick", "대시 시야각 상한", "Dash FOV Limit", "ダッシュ視野角上限", "Sprint-Sichtfeld max.");
    add("camera.vignette", "고속 이동 비네팅", "Speed Vignette", "高速移動ビネット", "Tempo-Vignette");
    add("camera.horizon_lock", "수평선 고정", "Horizon Lock", "水平線の固定", "Horizont fixieren");
    add("camera.reticle", "중앙 고정 점", "Center Dot", "中央の固定点", "Mittelpunkt");
    add("camera.tip", "멀미가 나면 흔들림을 0%로 낮추고 수평선 고정과 중앙 고정 점을 켜세요.",
        "Feeling sick? Set both shakes to 0% and turn on the horizon lock and center dot.",
        "酔いやすい場合は揺れを 0% にし、水平線の固定と中央の固定点をオンにしてください。",
        "Bei Übelkeit: Wackeln auf 0 %, Horizont fixieren und Mittelpunkt an.");
    add("camera.apply_hint", "환경 설정에서 '적용 및 돌아가기'를 누르면 저장됩니다.",
        "Saved when you choose Apply & Back in Settings.", "設定画面の「適用して戻る」で保存されます。",
        "Gespeichert mit „Übernehmen & Zurück“ in den Einstellungen.");
    add("camera.reset", "기본값으로", "Reset to Default", "初期値に戻す", "Zurücksetzen");
    add("camera.back", "환경 설정으로", "Back to Settings", "設定へ戻る", "Zu Einstellungen");

    // Ending screen
    add("ending.header", "임무 완료 // 엔딩", "Mission Complete // Ending",
        "任務完了 // エンディング", "Mission abgeschlossen // Ende");
    add("ending.summary", "모든 프론트엔드 흐름과 델타 세이브, 설정 검증을 완료했습니다.",
        "Completed full frontend flow, delta saves, and settings verification.",
        "全フロントエンド遷移・差分セーブ・設定検証を完了しました。",
        "Vollständiger Frontend-Ablauf, Delta-Saves und Einstellungen geprüft.");
    add("ending.title", "타이틀로 돌아가기", "Back to Title", "タイトルへ", "Zum Titel");
    add("ending.quit", "종료", "Quit", "終了", "Beenden");

    return st;
}

f32 reference_dp_ratio(u32 width, u32 height) noexcept {
    const f32 w = static_cast<f32>(width);
    const f32 h = static_cast<f32>(height);
    const f32 small = (std::min)(w / 1280.0f, h / 720.0f);
    return small < 1.0f ? small : (std::max)(1.0f, (std::min)(w / 1920.0f, h / 1080.0f));
}

LocalizationQaReport run_localization_overflow_qa(IUIBackend& backend,
                                                  std::string_view document_id,
                                                  std::span<const std::string> locales) {
    LocalizationQaReport report;
    report.document_id = std::string(document_id);
    report.total_locales = static_cast<u32>(locales.size());

    const std::string prev_locale = backend.locale();
    for (const std::string& loc : locales) {
        backend.set_locale(loc);
        backend.update(0.0f);
        const UiOverflowReport ov = backend.audit_layout_overflow(document_id);
        LocaleOverflowSummary sum;
        sum.locale = loc;
        sum.checked_elements = ov.checked_elements;
        sum.overflow_count = ov.overflow_count;
        for (const auto& item : ov.items) {
            sum.max_overflow_x_px = (std::max)(sum.max_overflow_x_px, item.overflow_x_px);
            sum.max_overflow_y_px = (std::max)(sum.max_overflow_y_px, item.overflow_y_px);
            sum.offending_elements.push_back(item.element_id.empty() ? item.tag_name : item.element_id);
        }
        report.total_overflows += ov.overflow_count;
        if (ov.overflow_count > 0u) report.passed = false;
        sum.layout_violations = ov.layout_violations;
        report.per_locale.push_back(std::move(sum));
    }
    backend.set_locale(prev_locale);
    backend.update(0.0f);
    return report;
}

} // namespace yr::ui
