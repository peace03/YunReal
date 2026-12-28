// Item 235 (Phase G1-b): RmlUi 6.3 RML + RCSS templates for all 9 game flow screens.
// Uses RmlUi 6.3 custom properties var(--name), CSS transitions, data-model="flow"
// bindings, {{@key}} localization tokens, and zero-overflow responsive geometry across ko/en/ja/de.

#include "yunreal/flow/game_flow.hpp"

#include <string>

namespace yr::flow {

namespace {

// Layout follows the ui-layout-spec skill (Apple HIG + Fluent 2). 1dp = 1px from 1280x720 up to
// 1920x1080 (ui::reference_dp_ratio), so every number below is the size on both screens.
//  - Every length is a token: 4 px base, 8 px rhythm. Row heights follow from the tokens:
//    target 48 = 2 x (ring 2 + ring offset 2) + 2 x (border 2 + padding 4) + line 28.
//  - RmlUi 6.3 resolves var() in plain properties, shorthands and custom properties (not calc()).
//    It has no `outline`, so the 2 px focus ring + 2 px offset is the button's own border and padding,
//    and .face draws the visible control inside it.
constexpr const char* kSharedStyle = R"rcss(
div {
    display: block;
}
body {
    font-family: default;
    font-size: var(--type-body);
    line-height: var(--line-body);
    color: var(--text-main);
    margin: 0;
    padding: 0;
    width: 100%;
    height: 100%;
    overflow: hidden;

    --space-050: 2dp;
    --space-100: 4dp;
    --space-200: 8dp;
    --space-300: 12dp;
    --space-400: 16dp;
    --space-600: 24dp;
    --space-800: 32dp;
    --safe-area: 5%;

    --type-title: 32dp;
    --line-title: 44dp;
    --type-body: 20dp;
    --line-body: 28dp;
    --type-caption: 16dp;
    --line-caption: 24dp;

    --bg-backdrop: rgba(8, 14, 24, 215);
    --bg-backdrop-light: rgba(6, 11, 20, 145);
    --bg-card: rgba(16, 26, 42, 242);
    --bg-hud: rgba(10, 18, 30, 217);
    --bg-btn: #1c2c44;
    --bg-btn-hover: #28405f;
    --bg-btn-focus: #2c76b2;
    --border-subtle: #6484a8;
    --accent: #38bdf8;
    --accent-warm: #f59e0b;
    --focus-ring: #ffffff;
    --text-main: #eef4fb;
    --text-muted: #9eb4cc;
}
.backdrop, .backdrop-light, .hud-root {
    position: absolute;
    left: 0; top: 0; right: 0; bottom: 0;
}
.backdrop, .backdrop-light {
    display: flex;
    align-items: center;
    justify-content: center;
    background-color: var(--bg-backdrop);
}
.backdrop-light {
    background-color: var(--bg-backdrop-light);
}
.backdrop-opaque {
    background-color: rgb(8, 14, 24);
}
.card {
    box-sizing: border-box;
    width: 640dp;
    padding: var(--space-600) var(--space-800);
    background-color: var(--bg-card);
    border: var(--space-050) var(--border-subtle);
    border-radius: var(--space-200);
}
.card-wide {
    width: 832dp;
}
.card-settings {
    width: 1104dp;
    padding: var(--space-400) var(--space-600);
}
.title {
    font-size: var(--type-title);
    line-height: var(--line-title);
    color: var(--accent);
    margin-bottom: var(--space-200);
}
.subtitle {
    color: var(--text-muted);
    margin-bottom: var(--space-600);
}
.menu-list {
    display: flex;
    flex-direction: column;
    gap: var(--space-200);
}
button {
    display: block;
    box-sizing: border-box;
    width: 100%;
    padding: var(--space-050);
    border: var(--space-050) transparent;
    border-radius: var(--space-200);
    text-align: left;
}
button:focus {
    border-color: var(--focus-ring);
}
.face {
    padding: var(--space-100) var(--space-400);
    border: var(--space-050) var(--border-subtle);
    border-radius: var(--space-100);
    background-color: var(--bg-btn);
    white-space: nowrap;
    transition: background-color 0.14s quadratic-out;
}
button:hover .face {
    background-color: var(--bg-btn-hover);
    border-color: var(--accent);
}
button:focus .face {
    background-color: var(--bg-btn-focus);
    border-color: var(--accent);
    color: #ffffff;
}
.row {
    display: flex;
    flex-direction: row;
    gap: var(--space-200);
    margin-top: var(--space-600);
}
.row button {
    flex: 1;
    text-align: center;
}
.row .face {
    padding: var(--space-100) var(--space-200);
}
.hint, .status-line {
    font-size: var(--type-caption);
    line-height: var(--line-caption);
    margin-top: var(--space-400);
    color: var(--text-muted);
}
.status-line {
    color: var(--accent-warm);
}
.lead {
    margin-top: 0;
    margin-bottom: var(--space-600);
}
.split {
    display: flex;
    flex-direction: row;
    gap: var(--space-600);
}
.settings-list {
    width: 656dp;
}
.settings-side {
    display: flex;
    flex-direction: column;
    justify-content: space-between;
    flex: 1;
}
.settings-side .status-line {
    margin-top: 0;
    margin-bottom: var(--space-400);
}
.setting-row {
    display: flex;
    flex-direction: row;
    align-items: center;
    gap: var(--space-400);
}
.setting-label {
    flex: 1;
}
.setting-row button {
    width: 320dp;
}
.slider {
    drag: drag;
}
.slider .face {
    display: flex;
    flex-direction: row;
    align-items: center;
    gap: var(--space-300);
}
.slider-track {
    box-sizing: border-box;
    flex: 1;
    height: var(--space-300);
    padding: var(--space-050);
    background-color: var(--bg-card);
    border: var(--space-050) var(--border-subtle);
    border-radius: var(--space-100);
}
.slider-fill {
    height: var(--space-100);
    background-color: var(--accent);
    border-radius: var(--space-050);
}
button:focus .slider-fill {
    background-color: #ffffff;
}
.slider-value {
    width: 96dp;
    text-align: right;
}
.hud-reticle {
    position: absolute;
    left: 50%;
    top: 50%;
    margin-left: -4dp;
    margin-top: -4dp;
    box-sizing: border-box;
    width: var(--space-200);
    height: var(--space-200);
    background-color: #ffffff;
    border: var(--space-050) rgba(0, 0, 0, 160);
    border-radius: var(--space-100);
}
.progress-track {
    box-sizing: border-box;
    height: var(--space-600);
    padding: var(--space-050);
    background-color: var(--bg-btn);
    border: var(--space-050) var(--border-subtle);
    border-radius: var(--space-100);
}
.progress-fill {
    height: var(--space-400);
    background-color: var(--accent);
    border-radius: var(--space-050);
}
.hud-top {
    position: absolute;
    left: var(--safe-area);
    top: var(--safe-area);
    max-width: 640dp;
    padding: var(--space-200) var(--space-400);
    background-color: var(--bg-hud);
    border-radius: var(--space-100);
}
.hud-sub {
    font-size: var(--type-caption);
    line-height: var(--line-caption);
    color: var(--accent);
}
.hud-subtitle-row {
    position: absolute;
    left: var(--safe-area);
    right: var(--safe-area);
    bottom: var(--safe-area);
    display: flex;
    justify-content: center;
}
.hud-subtitle {
    max-width: 832dp;
    padding: var(--space-200) var(--space-400);
    background-color: var(--bg-hud);
    border-radius: var(--space-100);
    color: #ffffff;
}
.credits-text {
    font-size: var(--type-caption);
    line-height: var(--line-caption);
    white-space: pre-wrap;
    margin-bottom: var(--space-600);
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
      <button id="btn_new_game" data-nav="1" data-action="title.new_game"><div class="face">{{@title.new_game}}</div></button>
      <button id="btn_save_load" data-nav="1" data-action="title.save_load"><div class="face">{{@title.save_load}}</div></button>
      <button id="btn_settings" data-nav="1" data-action="title.settings"><div class="face">{{@title.settings}}</div></button>
      <button id="btn_credits" data-nav="1" data-action="title.credits" data-class-hud-hidden="credits_hidden"><div class="face">{{@title.credits}}</div></button>
      <button id="btn_ending" data-nav="1" data-action="title.ending" data-class-hud-hidden="host_gameplay"><div class="face">{{@title.ending_preview}}</div></button>
      <button id="btn_quit" data-nav="1" data-action="title.quit"><div class="face">{{@title.quit}}</div></button>
    </div>
    <div id="title_status" class="status-line">{{title_status}}</div>
    <div id="title_hint" class="hint">{{@title.hint}}</div>
  </div>
</div>
)rml");

        case ScreenId::SaveLoad:
            return wrap_rml(R"rml(
<div class="backdrop">
  <div class="card card-wide">
    <div id="saveload_header" class="title">{{@saveload.header}}</div>
    <div id="saveload_status" class="status-line lead">{{save_status}}</div>
    <div class="menu-list">
      <button id="btn_slot_0" data-nav="1" data-action="saveload.select" data-arg="0"><div class="face">{{@saveload.slot1}} — {{slot_0_summary}}</div></button>
      <button id="btn_slot_1" data-nav="1" data-action="saveload.select" data-arg="1"><div class="face">{{@saveload.slot2}} — {{slot_1_summary}}</div></button>
      <button id="btn_slot_2" data-nav="1" data-action="saveload.select" data-arg="2"><div class="face">{{@saveload.slot3}} — {{slot_2_summary}}</div></button>
    </div>
    <div class="row">
      <button id="btn_do_load" data-nav="1" data-action="saveload.load"><div class="face">{{@saveload.load_btn}}</div></button>
      <button id="btn_do_save" data-nav="1" data-action="saveload.save"><div class="face">{{@saveload.save_btn}}</div></button>
      <button id="btn_saveload_back" data-nav="1" data-action="flow.back"><div class="face">{{@saveload.back}}</div></button>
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
  <div id="hud_reticle" class="hud-reticle" data-class-hud-hidden="reticle_hidden"></div>
  <div class="hud-top" data-class-hud-hidden="host_gameplay">
    <div id="hud_objective" class="hud-title">{{@hud.objective}}</div>
    <div id="hud_meta" class="hud-sub">{{hud_status}} | {{@hud.controls}}</div>
  </div>
  <div class="hud-subtitle-row" data-class-hud-hidden="subtitle_hidden">
    <div id="hud_subtitle" class="hud-subtitle">{{subtitle_text}}</div>
  </div>
</div>
)rml");

        case ScreenId::Pause:
            return wrap_rml(R"rml(
<div class="backdrop-light">
  <div class="card">
    <div id="pause_header" class="title">{{@pause.header}}</div>
    <div id="pause_tx" class="subtitle">{{pause_status}}</div>
    <div class="menu-list">
      <button id="btn_pause_resume" data-nav="1" data-action="pause.resume"><div class="face">{{@pause.resume}}</div></button>
      <button id="btn_pause_saveload" data-nav="1" data-action="pause.saveload"><div class="face">{{@pause.saveload}}</div></button>
      <button id="btn_pause_settings" data-nav="1" data-action="pause.settings"><div class="face">{{@pause.settings}}</div></button>
      <button id="btn_pause_ending" data-nav="1" data-action="pause.ending" data-class-hud-hidden="host_gameplay"><div class="face">{{@pause.ending}}</div></button>
      <button id="btn_pause_title" data-nav="1" data-action="pause.title"><div class="face">{{@pause.title}}</div></button>
    </div>
    <div class="hint">{{@title.hint}}</div>
  </div>
</div>
)rml");

        case ScreenId::Settings:
            return wrap_rml(R"rml(
<div class="backdrop-light">
  <div class="card card-settings">
    <div id="settings_header" class="title">{{@settings.header}}</div>
    <div class="split">
    <div class="settings-list menu-list">
    <div class="setting-row">
      <div class="setting-label">{{@settings.resolution}}</div>
      <button id="btn_set_res" data-nav="1" data-action="settings.cycle_resolution"><div class="face">{{res_label}}</div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.window_mode}}</div>
      <button id="btn_set_mode" data-nav="1" data-action="settings.cycle_window_mode"><div class="face">{{window_mode_label}}</div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.preset}}</div>
      <button id="btn_set_preset" data-nav="1" data-action="settings.cycle_preset"><div class="face">{{preset_label}}</div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.master_vol}}</div>
      <button id="btn_set_master" data-nav="1" data-action="settings.cycle_master_vol"><div class="face">{{master_vol_label}}</div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.music_vol}}</div>
      <button id="btn_set_music" data-nav="1" data-action="settings.cycle_music_vol"><div class="face">{{music_vol_label}}</div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.subtitles}}</div>
      <button id="btn_set_subtitles" data-nav="1" data-action="settings.toggle_subtitles"><div class="face">{{subtitles_label}}</div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.mouse_sens}}</div>
      <button id="btn_set_mouse_sens" data-nav="1" data-action="settings.cycle_mouse_sensitivity"><div class="face">{{mouse_sens_label}}</div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.pad_sens}}</div>
      <button id="btn_set_pad_sens" data-nav="1" data-action="settings.cycle_gamepad_sensitivity"><div class="face">{{pad_sens_label}}</div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.invert_y}}</div>
      <button id="btn_set_invert_y" data-nav="1" data-action="settings.toggle_invert_y"><div class="face">{{invert_y_label}}</div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@settings.locale}}</div>
      <button id="btn_set_locale" data-nav="1" data-action="settings.cycle_locale"><div class="face">{{locale_label}}</div></button>
    </div>
    </div>
    <div class="settings-side">
      <div>
        <div id="settings_preset_hint" class="status-line">{{preset_hint}}</div>
        <div id="settings_adapter" class="status-line">{{adapter_label}}</div>
      </div>
      <div class="menu-list">
        <button id="btn_settings_camera" data-nav="1" data-action="settings.camera"><div class="face">{{@settings.camera}}</div></button>
        <button id="btn_settings_apply" data-nav="1" data-action="settings.apply"><div class="face">{{@settings.apply}}</div></button>
        <button id="btn_settings_back" data-nav="1" data-action="settings.cancel"><div class="face">{{@settings.back}}</div></button>
      </div>
    </div>
    </div>
  </div>
</div>
)rml");

        case ScreenId::CameraComfort:
            return wrap_rml(R"rml(
<div class="backdrop-light">
  <div class="card card-settings">
    <div id="camera_header" class="title">{{@camera.header}}</div>
    <div class="split">
    <div class="settings-list menu-list">
    <div class="setting-row">
      <div class="setting-label">{{@camera.shake}}</div>
      <button id="sld_shake" class="slider" data-nav="1" data-slider="1" data-action="camera.slide" data-arg="shake"><div class="face"><div class="slider-track"><div class="slider-fill" data-style-width="shake_width"></div></div><div class="slider-value">{{shake_label}}</div></div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@camera.head_bob}}</div>
      <button id="sld_head_bob" class="slider" data-nav="1" data-slider="1" data-action="camera.slide" data-arg="head_bob"><div class="face"><div class="slider-track"><div class="slider-fill" data-style-width="head_bob_width"></div></div><div class="slider-value">{{head_bob_label}}</div></div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@camera.fov}}</div>
      <button id="sld_fov" class="slider" data-nav="1" data-slider="1" data-action="camera.slide" data-arg="fov"><div class="face"><div class="slider-track"><div class="slider-fill" data-style-width="fov_width"></div></div><div class="slider-value">{{fov_label}}</div></div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@camera.fov_kick}}</div>
      <button id="sld_fov_kick" class="slider" data-nav="1" data-slider="1" data-action="camera.slide" data-arg="fov_kick"><div class="face"><div class="slider-track"><div class="slider-fill" data-style-width="fov_kick_width"></div></div><div class="slider-value">{{fov_kick_label}}</div></div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@camera.vignette}}</div>
      <button id="sld_vignette" class="slider" data-nav="1" data-slider="1" data-action="camera.slide" data-arg="vignette"><div class="face"><div class="slider-track"><div class="slider-fill" data-style-width="vignette_width"></div></div><div class="slider-value">{{vignette_label}}</div></div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@camera.horizon_lock}}</div>
      <button id="btn_horizon_lock" data-nav="1" data-action="camera.toggle_horizon_lock"><div class="face">{{horizon_lock_label}}</div></button>
    </div>
    <div class="setting-row">
      <div class="setting-label">{{@camera.reticle}}</div>
      <button id="btn_reticle" data-nav="1" data-action="camera.toggle_reticle"><div class="face">{{reticle_label}}</div></button>
    </div>
    </div>
    <div class="settings-side">
      <div>
        <div id="camera_tip" class="status-line">{{@camera.tip}}</div>
        <div id="camera_apply_hint" class="hint">{{@camera.apply_hint}}</div>
      </div>
      <div class="menu-list">
        <button id="btn_camera_reset" data-nav="1" data-action="camera.reset"><div class="face">{{@camera.reset}}</div></button>
        <button id="btn_camera_back" data-nav="1" data-action="flow.back"><div class="face">{{@camera.back}}</div></button>
      </div>
    </div>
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
    <div id="ending_stats" class="status-line lead">{{ending_stats}}</div>
    <div class="menu-list">
      <button id="btn_ending_title" data-nav="1" data-action="ending.title"><div class="face">{{@ending.title}}</div></button>
      <button id="btn_ending_quit" data-nav="1" data-action="ending.quit"><div class="face">{{@ending.quit}}</div></button>
    </div>
    <div class="hint">{{@title.hint}}</div>
  </div>
</div>
)rml");

        case ScreenId::Credits:
            return wrap_rml(R"rml(
<div class="backdrop">
  <div class="card card-wide">
    <div id="credits_header" class="title">{{@credits.header}}</div>
    <div id="credits_text" class="credits-text">{{credits_text}}</div>
    <div class="menu-list">
      <button id="btn_credits_back" data-nav="1" data-action="flow.back"><div class="face">{{@credits.back}}</div></button>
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
