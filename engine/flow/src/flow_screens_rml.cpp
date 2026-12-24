// Item 235 (Phase G1-b): RmlUi 6.3 RML + RCSS templates for all 7 game flow screens.
// Uses RmlUi 6.3 custom properties var(--name, fallback), CSS transitions, data-model="flow"
// bindings, {{@key}} localization tokens, and zero-overflow responsive geometry across ko/en/ja/de.

#include "yunreal/flow/game_flow.hpp"

#include <string>

namespace yr::flow {

namespace {

constexpr const char* kSharedStyle = R"rcss(
div {
    display: block;
}
body {
    font-family: default;
    font-size: 20dp;
    color: var(--text-main, #eef4fb);
    margin: 0;
    padding: 0;
    width: 100%;
    height: 100%;
    overflow: hidden;
    --bg-backdrop: rgba(8, 14, 24, 215);
    --bg-card: rgba(16, 26, 42, 238);
    --bg-btn: rgba(28, 44, 68, 225);
    --bg-btn-focus: rgba(44, 118, 178, 245);
    --border-subtle: rgba(110, 152, 196, 120);
    --accent: #38bdf8;
    --accent-warm: #f59e0b;
    --text-main: #eef4fb;
    --text-muted: #9eb4cc;
}
.backdrop {
    position: absolute;
    left: 0; top: 0; right: 0; bottom: 0;
    background-color: var(--bg-backdrop, rgba(8, 14, 24, 215));
    display: flex;
    align-items: center;
    justify-content: center;
}
.backdrop-light {
    position: absolute;
    left: 0; top: 0; right: 0; bottom: 0;
    background-color: rgba(6, 11, 20, 145);
    display: flex;
    align-items: center;
    justify-content: center;
}
.card {
    width: 820dp;
    padding: 32dp 40dp;
    background-color: var(--bg-card, rgba(16, 26, 42, 238));
    border-width: 2dp;
    border-color: var(--border-subtle, #5278a0);
    border-radius: 10dp;
}
.card-wide {
    width: 980dp;
    padding: 28dp 36dp;
    background-color: var(--bg-card, rgba(16, 26, 42, 238));
    border-width: 2dp;
    border-color: var(--border-subtle, #5278a0);
    border-radius: 10dp;
}
.title {
    font-size: 34dp;
    color: var(--accent, #38bdf8);
    margin-bottom: 6dp;
    line-height: 44dp;
}
.subtitle {
    font-size: 18dp;
    color: var(--text-muted, #9eb4cc);
    margin-bottom: 22dp;
    line-height: 26dp;
}
.menu-list {
    display: flex;
    flex-direction: column;
    gap: 10dp;
}
button {
    display: block;
    width: 100%;
    height: 48dp;
    line-height: 38dp;
    padding: 3dp 20dp;
    box-sizing: border-box;
    background-color: var(--bg-btn, rgba(28, 44, 68, 225));
    color: var(--text-main, #eef4fb);
    border-width: 2dp;
    border-color: var(--border-subtle, #5278a0);
    border-radius: 6dp;
    font-size: 19dp;
    text-align: left;
    transition: background-color 0.14s quadratic-out, border-color 0.14s quadratic-out;
}
button:focus, button:hover {
    background-color: var(--bg-btn-focus, rgba(44, 118, 178, 245));
    border-color: var(--accent, #38bdf8);
    color: #ffffff;
}
.row {
    display: flex;
    flex-direction: row;
    gap: 12dp;
    margin-top: 12dp;
}
.row button {
    flex: 1;
    text-align: center;
}
.hint {
    margin-top: 18dp;
    font-size: 15dp;
    line-height: 22dp;
    color: var(--text-muted, #9eb4cc);
}
.status-line {
    margin-top: 10dp;
    font-size: 16dp;
    line-height: 24dp;
    color: var(--accent-warm, #f59e0b);
}
.setting-row {
    display: flex;
    flex-direction: row;
    align-items: center;
    justify-content: space-between;
    height: 40dp;
    margin-bottom: 5dp;
}
.setting-label {
    width: 320dp;
    font-size: 18dp;
    line-height: 34dp;
    color: var(--text-main, #eef4fb);
}
.setting-btn {
    width: 480dp;
    height: 38dp;
    line-height: 28dp;
    padding: 3dp 16dp;
    font-size: 18dp;
}
.progress-track {
    width: 100%;
    height: 24dp;
    box-sizing: border-box;
    padding: 2dp;
    background-color: rgba(20, 32, 50, 240);
    border-width: 1dp;
    border-color: var(--border-subtle, #5278a0);
    border-radius: 4dp;
    margin-top: 16dp;
    margin-bottom: 12dp;
}
.progress-fill {
    height: 18dp;
    background-color: var(--accent, #38bdf8);
    border-radius: 3dp;
}
.hud-root {
    position: absolute;
    left: 0; top: 0; right: 0; bottom: 0;
}
.hud-top {
    position: absolute;
    left: 28dp;
    top: 22dp;
    width: 760dp;
    padding: 12dp 18dp;
    background-color: rgba(10, 18, 30, 175);
    border-width: 1dp;
    border-color: var(--border-subtle, #5278a0);
    border-radius: 6dp;
}
.hud-title {
    font-size: 18dp;
    line-height: 26dp;
    color: var(--text-main, #eef4fb);
}
.hud-sub {
    font-size: 14dp;
    line-height: 20dp;
    color: var(--accent, #38bdf8);
    margin-top: 2dp;
}
.hud-subtitle {
    position: absolute;
    left: 190dp;
    bottom: 32dp;
    width: 900dp;
    padding: 10dp 18dp;
    background-color: rgba(8, 12, 20, 195);
    border-radius: 6dp;
    font-size: 20dp;
    line-height: 28dp;
    text-align: center;
    color: #ffffff;
}
.backdrop-opaque {
    background-color: rgb(8, 14, 24);
}
.hud-hidden {
    display: none;
}
)rcss";

[[nodiscard]] std::string wrap_rml(const std::string& body_inner) {
    return std::string("<rml><head><style>") + kSharedStyle +
           "</style></head><body data-model=\"flow\">" + body_inner + "</body></rml>";
}

} // namespace

std::string GameFlowStack::build_screen_rml(ScreenId screen) {
    switch (screen) {
        case ScreenId::Title:
            return wrap_rml(R"rml(
<div class="backdrop">
  <div class="card">
    <div id="title_header" class="title">{{@game.title}}</div>
    <div id="title_sub" class="subtitle">{{@game.subtitle}}</div>
    <div class="menu-list">
      <button id="btn_new_game" data-nav="1" data-action="title.new_game">{{@title.new_game}}</button>
      <button id="btn_save_load" data-nav="1" data-action="title.save_load">{{@title.save_load}}</button>
      <button id="btn_settings" data-nav="1" data-action="title.settings">{{@title.settings}}</button>
      <button id="btn_ending" data-nav="1" data-action="title.ending" data-class-hud-hidden="host_gameplay">{{@title.ending_preview}}</button>
      <button id="btn_quit" data-nav="1" data-action="title.quit">{{@title.quit}}</button>
    </div>
    <div id="title_status" class="status-line">{{title_status}}</div>
    <div id="title_hint" class="hint">{{@title.hint}}</div>
  </div>
</div>
)rml");

        case ScreenId::SaveLoad:
            return wrap_rml(R"rml(
<div class="backdrop">
  <div class="card-wide">
    <div id="saveload_header" class="title">{{@saveload.header}}</div>
    <div id="saveload_status" class="status-line">{{save_status}}</div>
    <div class="menu-list">
      <button id="btn_slot_0" data-nav="1" data-action="saveload.select" data-arg="0">{{@saveload.slot1}} — {{slot_0_summary}}</button>
      <button id="btn_slot_1" data-nav="1" data-action="saveload.select" data-arg="1">{{@saveload.slot2}} — {{slot_1_summary}}</button>
      <button id="btn_slot_2" data-nav="1" data-action="saveload.select" data-arg="2">{{@saveload.slot3}} — {{slot_2_summary}}</button>
    </div>
    <div class="row">
      <button id="btn_do_load" data-nav="1" data-action="saveload.load">{{@saveload.load_btn}}</button>
      <button id="btn_do_save" data-nav="1" data-action="saveload.save">{{@saveload.save_btn}}</button>
      <button id="btn_saveload_back" data-nav="1" data-action="flow.back">{{@saveload.back}}</button>
    </div>
    <div class="hint">{{@title.hint}}</div>
  </div>
</div>
)rml");

        case ScreenId::Loading:
            return wrap_rml(R"rml(
<div class="backdrop backdrop-opaque">
  <div class="card">
    <div id="loading_header" class="title">{{@loading.header}}</div>
    <div id="loading_pct" class="subtitle">{{loading_label}}</div>
    <div class="progress-track">
      <div id="loading_bar_fill" class="progress-fill" data-style-width="loading_width_pct"></div>
    </div>
    <div id="loading_tip" class="hint">{{@loading.tip}}</div>
  </div>
</div>
)rml");

        case ScreenId::Gameplay:
            return wrap_rml(R"rml(
<div class="hud-root">
  <div class="hud-top" data-class-hud-hidden="host_gameplay">
    <div id="hud_objective" class="hud-title">{{@hud.objective}}</div>
    <div id="hud_meta" class="hud-sub">{{hud_status}} | {{@hud.controls}}</div>
  </div>
  <div id="hud_subtitle" class="hud-subtitle" data-class-hud-hidden="subtitle_hidden">{{subtitle_text}}</div>
</div>
)rml");

        case ScreenId::Pause:
            return wrap_rml(R"rml(
<div class="backdrop-light">
  <div class="card">
    <div id="pause_header" class="title">{{@pause.header}}</div>
    <div id="pause_tx" class="subtitle">{{pause_status}}</div>
    <div class="menu-list">
      <button id="btn_pause_resume" data-nav="1" data-action="pause.resume">{{@pause.resume}}</button>
      <button id="btn_pause_saveload" data-nav="1" data-action="pause.saveload">{{@pause.saveload}}</button>
      <button id="btn_pause_settings" data-nav="1" data-action="pause.settings">{{@pause.settings}}</button>
      <button id="btn_pause_ending" data-nav="1" data-action="pause.ending" data-class-hud-hidden="host_gameplay">{{@pause.ending}}</button>
      <button id="btn_pause_title" data-nav="1" data-action="pause.title">{{@pause.title}}</button>
    </div>
    <div class="hint">{{@title.hint}}</div>
  </div>
</div>
)rml");

        case ScreenId::Settings:
            return wrap_rml(R"rml(
<div class="backdrop-light">
  <div class="card-wide">
    <div id="settings_header" class="title">{{@settings.header}}</div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.resolution}}</div>
      <button id="btn_set_res" class="setting-btn" data-nav="1" data-action="settings.cycle_resolution">{{res_label}}</button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.window_mode}}</div>
      <button id="btn_set_mode" class="setting-btn" data-nav="1" data-action="settings.cycle_window_mode">{{window_mode_label}}</button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.preset}}</div>
      <button id="btn_set_preset" class="setting-btn" data-nav="1" data-action="settings.cycle_preset">{{preset_label}}</button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.master_vol}}</div>
      <button id="btn_set_master" class="setting-btn" data-nav="1" data-action="settings.cycle_master_vol">{{master_vol_label}}</button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.music_vol}}</div>
      <button id="btn_set_music" class="setting-btn" data-nav="1" data-action="settings.cycle_music_vol">{{music_vol_label}}</button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.subtitles}}</div>
      <button id="btn_set_subtitles" class="setting-btn" data-nav="1" data-action="settings.toggle_subtitles">{{subtitles_label}}</button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.mouse_sens}}</div>
      <button id="btn_set_mouse_sens" class="setting-btn" data-nav="1" data-action="settings.cycle_mouse_sensitivity">{{mouse_sens_label}}</button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.pad_sens}}</div>
      <button id="btn_set_pad_sens" class="setting-btn" data-nav="1" data-action="settings.cycle_gamepad_sensitivity">{{pad_sens_label}}</button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.invert_y}}</div>
      <button id="btn_set_invert_y" class="setting-btn" data-nav="1" data-action="settings.toggle_invert_y">{{invert_y_label}}</button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.locale}}</div>
      <button id="btn_set_locale" class="setting-btn" data-nav="1" data-action="settings.cycle_locale">{{locale_label}}</button>
    </div>
    <div id="settings_preset_hint" class="status-line">{{preset_hint}}</div>
    <div id="settings_adapter" class="status-line">{{adapter_label}}</div>
    <div class="row">
      <button id="btn_settings_back" data-nav="1" data-action="settings.cancel">{{@settings.back}}</button>
      <button id="btn_settings_apply" data-nav="1" data-action="settings.apply">{{@settings.apply}}</button>
    </div>
  </div>
</div>
)rml");

        case ScreenId::Ending:
            return wrap_rml(R"rml(
<div class="backdrop">
  <div class="card">
    <div id="ending_header" class="title">{{ending_header}}</div>
    <div id="ending_summary" class="subtitle">{{ending_summary}}</div>
    <div id="ending_stats" class="status-line">{{ending_stats}}</div>
    <div class="menu-list">
      <button id="btn_ending_title" data-nav="1" data-action="ending.title">{{@ending.title}}</button>
      <button id="btn_ending_quit" data-nav="1" data-action="ending.quit">{{@ending.quit}}</button>
    </div>
    <div class="hint">{{@title.hint}}</div>
  </div>
</div>
)rml");

        default:
            return wrap_rml("<div class=\"backdrop\"><div class=\"card\"><div class=\"title\">Custom</div></div></div>");
    }
}

} // namespace yr::flow
