#include "yunreal/flow/game_flow.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <glaze/glaze.hpp>

namespace yr::flow {

namespace {

constexpr std::array<ScreenId, 9> kBuiltInScreens = {
    ScreenId::Title,
    ScreenId::SaveLoad,
    ScreenId::Loading,
    ScreenId::Gameplay,
    ScreenId::Pause,
    ScreenId::Settings,
    ScreenId::CameraComfort,
    ScreenId::Ending,
    ScreenId::Credits,
};

constexpr std::array<std::pair<u32, u32>, 4> kResolutions = {{
    {1280u, 720u},
    {1600u, 900u},
    {1920u, 1080u},
    {2560u, 1440u},
}};

constexpr std::array<const char*, 4> kLocales = {"ko", "en", "ja", "de"};

[[nodiscard]] std::string pct_str(f32 v, f32 max = 1.0f) {
    return std::to_string(static_cast<int>(std::lround(std::clamp(v, 0.0f, max) * 100.0f))) + "%";
}

[[nodiscard]] std::string window_mode_str(platform::WindowMode m) {
    switch (m) {
        case platform::WindowMode::Borderless: return "borderless";
        case platform::WindowMode::Fullscreen: return "fullscreen";
        default: return "windowed";
    }
}

/// Pause layer above the gameplay script's own contexts (its choice menu sits at kUi).
constexpr i32 kSystemLayerPriority = platform::input_priority::kUi + 5;
constexpr i32 kFocusLostPriority = platform::input_priority::kUi + 100;

[[nodiscard]] std::string clock_str(f64 seconds) {
    const auto total = static_cast<u64>((std::max)(0.0, seconds));
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%02llu:%02llu", static_cast<unsigned long long>(total / 60u),
                  static_cast<unsigned long long>(total % 60u));
    return buf;
}

/// Next step of a "cycle" setting: the first entry above `now`, else the first one.
template <usize N>
[[nodiscard]] f32 next_step(const std::array<f32, N>& steps, f32 now) {
    const auto it = std::ranges::find_if(steps, [&](f32 s) { return s > now + 0.01f; });
    return it == steps.end() ? steps.front() : *it;
}
constexpr std::array<f32, 8> kSensitivities = {0.25f, 0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f, 3.0f};

/// Sliders of the camera comfort screen. `off_notch`: one more notch below `lo` that stores 0.
struct ComfortSlider {
    std::string_view name;
    f32 camera::Comfort::*field;
    f32 lo;
    f32 hi;
    f32 step;
    bool off_notch = false;

    [[nodiscard]] i32 notches() const noexcept { return static_cast<i32>(std::lround((hi - lo) / step)) + (off_notch ? 1 : 0); }
    [[nodiscard]] i32 notch(f32 value) const noexcept {
        if (off_notch && value <= 0.0f) return 0;
        return std::clamp(static_cast<i32>(std::lround((value - lo) / step)) + (off_notch ? 1 : 0), 0, notches());
    }
    [[nodiscard]] f32 value(i32 notch) const noexcept {
        const i32 n = std::clamp(notch, 0, notches());
        if (off_notch && n == 0) return 0.0f;
        return n == notches() ? hi : lo + step * static_cast<f32>(n - (off_notch ? 1 : 0));
    }
};
constexpr std::array<ComfortSlider, 5> kComfortSliders{{
    {"shake", &camera::Comfort::shake, 0.0f, 1.0f, 0.05f},
    {"head_bob", &camera::Comfort::head_bob, 0.0f, 1.0f, 0.05f},
    {"fov", &camera::Comfort::fov_deg, 50.0f, 100.0f, 5.0f, true},
    {"fov_kick", &camera::Comfort::fov_kick_cap_deg, 0.0f, 30.0f, 2.0f},
    {"vignette", &camera::Comfort::speed_vignette, 0.0f, 1.0f, 0.05f},
}};

} // namespace

std::string_view screen_id_name(ScreenId id) noexcept {
    switch (id) {
        case ScreenId::Title: return "title";
        case ScreenId::SaveLoad: return "saveload";
        case ScreenId::Loading: return "loading";
        case ScreenId::Gameplay: return "gameplay";
        case ScreenId::Pause: return "pause";
        case ScreenId::Settings: return "settings";
        case ScreenId::Ending: return "ending";
        case ScreenId::CameraComfort: return "camera_comfort";
        case ScreenId::Credits: return "credits";
        case ScreenId::Custom: return "custom";
    }
    return "unknown";
}

ScreenId parse_screen_id(std::string_view name) noexcept {
    if (name == "title") return ScreenId::Title;
    if (name == "saveload" || name == "save_load") return ScreenId::SaveLoad;
    if (name == "loading") return ScreenId::Loading;
    if (name == "gameplay") return ScreenId::Gameplay;
    if (name == "pause") return ScreenId::Pause;
    if (name == "settings") return ScreenId::Settings;
    if (name == "camera_comfort") return ScreenId::CameraComfort;
    if (name == "ending") return ScreenId::Ending;
    if (name == "credits") return ScreenId::Credits;
    return ScreenId::Custom;
}

std::string_view graphics_preset_name(GraphicsPreset preset) noexcept {
    switch (preset) {
        case GraphicsPreset::Low: return "Low";
        case GraphicsPreset::Medium: return "Medium";
        case GraphicsPreset::High: return "High";
        case GraphicsPreset::Ultra: return "Ultra";
    }
    return "High";
}

Result<void> AtomicFlowTransaction::apply_context_and_audio(
    IInputContextPort& input,
    AudioSnapshotController& audio,
    std::string_view next_context,
    const AudioSnapshot& next_audio,
    FlowTransactionStats* stats,
    i32 priority) {
    const InputContextSnapshot prev_input = input.capture();
    const AudioSnapshot prev_audio = audio.current();

    const bool is_gameplay = (next_context == "gameplay");
    Result<void> in_res = is_gameplay
                              ? input.set_base_context(next_context)
                              : input.push_layer(next_context, priority, true);
    if (!in_res) {
        if (stats) ++stats->rollbacks;
        return std::unexpected(in_res.error());
    }
    if (auto au_res = audio.apply(next_audio); !au_res) {
        // Atomic rollback: restore input context so input and audio never diverge.
        (void)input.restore(prev_input);
        (void)audio.apply(prev_audio);
        if (stats) ++stats->rollbacks;
        return std::unexpected(au_res.error());
    }
    if (stats) ++stats->commits;
    return {};
}

Result<void> AtomicFlowTransaction::restore_snapshot(
    IInputContextPort& input,
    AudioSnapshotController& audio,
    const InputContextSnapshot& saved_input,
    const AudioSnapshot& saved_audio,
    FlowTransactionStats* stats) {
    const InputContextSnapshot prev_input = input.capture();
    const AudioSnapshot prev_audio = audio.current();

    if (auto in_res = input.restore(saved_input); !in_res) {
        if (stats) ++stats->rollbacks;
        return std::unexpected(in_res.error());
    }
    if (auto au_res = audio.apply(saved_audio); !au_res) {
        (void)input.restore(prev_input);
        (void)audio.apply(prev_audio);
        if (stats) ++stats->rollbacks;
        return std::unexpected(au_res.error());
    }
    if (stats) ++stats->commits;
    return {};
}

ScreenPolicy GameFlowStack::policy_for(ScreenId screen) {
    switch (screen) {
        case ScreenId::Title:
            return {.id = screen, .doc_id = "title", .input_context = "ui_title",
                    .audio_snapshot = make_menu_audio_snapshot(), .pauses_simulation = true, .transparent = false};
        case ScreenId::SaveLoad:
            return {.id = screen, .doc_id = "saveload", .input_context = "ui_saveload",
                    .audio_snapshot = make_menu_audio_snapshot(), .pauses_simulation = true, .transparent = false};
        case ScreenId::Loading:
            return {.id = screen, .doc_id = "loading", .input_context = "ui_loading",
                    .audio_snapshot = make_menu_audio_snapshot(), .pauses_simulation = true, .transparent = false};
        case ScreenId::Gameplay:
            return {.id = screen, .doc_id = "gameplay", .input_context = "gameplay",
                    .audio_snapshot = make_gameplay_audio_snapshot(), .pauses_simulation = false, .transparent = true, .locks_cursor = true};
        case ScreenId::Pause:
            return {.id = screen, .doc_id = "pause", .input_context = "ui_pause",
                    .audio_snapshot = make_pause_audio_snapshot(), .pauses_simulation = true, .transparent = true};
        case ScreenId::Settings:
            return {.id = screen, .doc_id = "settings", .input_context = "ui_settings",
                    .audio_snapshot = make_pause_audio_snapshot(), .pauses_simulation = true, .transparent = true};
        case ScreenId::CameraComfort:
            return {.id = screen, .doc_id = "camera_comfort", .input_context = "ui_camera",
                    .audio_snapshot = make_pause_audio_snapshot(), .pauses_simulation = true, .transparent = true};
        case ScreenId::Ending:
            return {.id = screen, .doc_id = "ending", .input_context = "ui_ending",
                    .audio_snapshot = make_ending_audio_snapshot(), .pauses_simulation = true, .transparent = false};
        case ScreenId::Credits:
            return {.id = screen, .doc_id = "credits", .input_context = "ui_title",
                    .audio_snapshot = make_menu_audio_snapshot(), .pauses_simulation = true, .transparent = false};
        default:
            return {.id = ScreenId::Custom, .doc_id = "custom", .input_context = "ui_title",
                    .audio_snapshot = make_menu_audio_snapshot(), .pauses_simulation = true, .transparent = false};
    }
}

GameFlowStack::GameFlowStack(ui::IUIBackend* ui_backend,
                             IInputContextPort* input_port,
                             AudioSnapshotController* audio_ctrl,
                             platform::UserStore* user_store)
    : ui_(ui_backend), input_(input_port), audio_(audio_ctrl), store_(user_store), save_slots_(user_store) {}

GameFlowStack::~GameFlowStack() { shutdown(); }

Result<void> GameFlowStack::initialize(ScreenId initial_screen) {
    if (!ui_ || !input_ || !audio_) {
        return make_error(ErrorCode::InvalidArgument, "GameFlowStack requires non-null UI, Input, and Audio controllers.");
    }
    if (!ui_->is_initialized()) {
        return make_error(ErrorCode::InvalidArgument, "IUIBackend must be initialized before GameFlowStack::initialize().");
    }

    load_settings_from_store();
    draft_settings_ = settings_;
    audio_->set_user_volumes(settings_.master_volume, settings_.music_volume, settings_.sfx_volume, settings_.voice_volume);
    ui_->set_locale(settings_.locale);

    ui_->set_action_callback([this](std::string_view action, std::string_view arg) {
        (void)handle_action(action, arg);
    });

    refresh_slots();
    // Register model variables BEFORE loading documents so RmlUi data-model bindings bind immediately.
    sync_data_model();

    for (const ScreenId sid : kBuiltInScreens) {
        const ScreenPolicy p = policy_for(sid);
        if (auto r = ui_->load_document(p.doc_id, build_screen_rml(sid), false); !r) {
            return r;
        }
    }

    stack_.clear();
    quit_requested_ = false;
    window_focused_ = true;
    initialized_ = true;

    if (auto r = push(initial_screen); !r) {
        initialized_ = false;
        return r;
    }
    return {};
}

void GameFlowStack::shutdown() {
    if (!initialized_) return;
    if (ui_) {
        ui_->set_action_callback({});
        for (const ScreenId sid : kBuiltInScreens) {
            ui_->unload_document(policy_for(sid).doc_id);
        }
    }
    stack_.clear();
    initialized_ = false;
}

i32 GameFlowStack::priority_for(ScreenId screen) const noexcept {
    if (screen == ScreenId::Gameplay) return platform::input_priority::kMovement;
    const i32 base = profile_.system_layer ? kSystemLayerPriority + 5 : platform::input_priority::kUi;
    return base + static_cast<i32>(stack_.size());
}

bool GameFlowStack::wants_cursor_lock() const noexcept {
    return initialized_ && window_focused_ && !stack_.empty() && stack_.back().policy.locks_cursor;
}

Result<void> GameFlowStack::push(ScreenId screen) {
    if (!initialized_) return make_error(ErrorCode::InvalidArgument, "GameFlowStack is not initialized.");

    const ScreenPolicy pol = policy_for(screen);
    StackFrame frame;
    frame.policy = pol;
    frame.had_previous = !stack_.empty();
    frame.pre_push_input = input_->capture();
    frame.pre_push_audio = audio_->current();

    // Atomic transaction: switch both input context layer (via G1-a stack) and audio snapshot.
    const i32 prio = priority_for(screen);
    const InputContextSnapshot rollback_in = input_->capture();
    const AudioSnapshot rollback_au = audio_->current();

    Result<void> in_res = (screen == ScreenId::Gameplay)
                              ? input_->set_base_context(profile_.gameplay_context)
                              : input_->push_layer(pol.input_context, prio, true);
    if (in_res && screen == ScreenId::Gameplay && profile_.system_layer) {
        in_res = input_->push_layer(kFlowSystemContext, kSystemLayerPriority, false);
    }
    if (!in_res) {
        (void)input_->restore(rollback_in);
        ++tx_stats_.rollbacks;
        return std::unexpected(in_res.error());
    }
    if (auto au_res = audio_->apply(pol.audio_snapshot); !au_res) {
        (void)input_->restore(rollback_in);
        (void)audio_->apply(rollback_au);
        ++tx_stats_.rollbacks;
        return std::unexpected(au_res.error());
    }

    if (frame.had_previous) {
        ++tx_stats_.focus_lost_count;
    }
    ++tx_stats_.commits;
    ++tx_stats_.pushes;
    stack_.push_back(std::move(frame));

    if (screen == ScreenId::Loading) {
        loading_progress_ = 0.0f;
    } else if (screen == ScreenId::Settings ||
               (screen == ScreenId::CameraComfort && !(stack_.size() > 1u && stack_[stack_.size() - 2u].policy.id == ScreenId::Settings))) {
        draft_settings_ = settings_;
    } else if (screen == ScreenId::SaveLoad) {
        last_save_status_.clear();
        refresh_slots();
    }

    sync_data_model();
    sync_document_visibility();
    return {};
}

Result<void> GameFlowStack::pop(bool allow_empty) {
    if (!initialized_) return make_error(ErrorCode::InvalidArgument, "GameFlowStack is not initialized.");
    if (stack_.empty()) return make_error(ErrorCode::InvalidArgument, "Screen stack is empty.");
    if (stack_.size() == 1u && !allow_empty) {
        return make_error(ErrorCode::InvalidArgument, "Cannot pop the root screen.");
    }

    const StackFrame top = stack_.back();
    // OnPop: restore previous input context and audio snapshot in one atomic transaction.
    if (auto r = AtomicFlowTransaction::restore_snapshot(
            *input_, *audio_, top.pre_push_input, top.pre_push_audio, &tx_stats_); !r) {
        return r;
    }

    stack_.pop_back();
    ++tx_stats_.pops;
    if (!stack_.empty()) {
        ++tx_stats_.focus_gained_count;
    }

    sync_data_model();
    sync_document_visibility();
    return {};
}

Result<void> GameFlowStack::replace_all(ScreenId screen) {
    if (!initialized_) return make_error(ErrorCode::InvalidArgument, "GameFlowStack is not initialized.");
    while (stack_.size() > 1u) {
        if (auto r = pop(false); !r) return r;
    }
    if (!stack_.empty()) {
        if (auto r = pop(true); !r) return r;
    }
    return push(screen);
}

Result<void> GameFlowStack::on_window_focus_lost() {
    if (!initialized_ || !window_focused_) return {};
    pre_focus_loss_input_ = input_->capture();
    pre_focus_loss_audio_ = audio_->current();

    if (auto r = AtomicFlowTransaction::apply_context_and_audio(
            *input_, *audio_, "ui_focus_lost", make_focus_lost_audio_snapshot(), &tx_stats_, kFocusLostPriority); !r) {
        return r;
    }
    window_focused_ = false;
    ++tx_stats_.focus_lost_count;
    return {};
}

Result<void> GameFlowStack::on_window_focus_gained() {
    if (!initialized_ || window_focused_) return {};
    if (auto r = AtomicFlowTransaction::restore_snapshot(
            *input_, *audio_, pre_focus_loss_input_, pre_focus_loss_audio_, &tx_stats_); !r) {
        return r;
    }
    window_focused_ = true;
    ++tx_stats_.focus_gained_count;
    return {};
}

bool GameFlowStack::handle_nav(ui::UiNavAction action) {
    if (!initialized_ || stack_.empty() || !window_focused_) return false;
    const ScreenId top = top_screen();

    if (top == ScreenId::Gameplay) {
        if (action == ui::UiNavAction::Pause || action == ui::UiNavAction::Cancel) {
            return static_cast<bool>(push(ScreenId::Pause));
        }
        return false;
    }
    if (top == ScreenId::Loading) {
        return false;
    }
    if (action == ui::UiNavAction::Pause && top == ScreenId::Pause) {
        return static_cast<bool>(pop());
    }
    if (action == ui::UiNavAction::Cancel) {
        return handle_action("__cancel");
    }
    return ui_->process_nav(action);
}

bool GameFlowStack::handle_action(std::string_view action_id, std::string_view arg) {
    if (!initialized_ || stack_.empty()) return false;

    if (action_id == "__cancel" || action_id == "flow.back") {
        if (top_screen() == ScreenId::Settings) {
            draft_settings_ = settings_;
            return static_cast<bool>(pop());
        }
        if (stack_.size() > 1u) {
            return static_cast<bool>(pop());
        }
        return false;
    }
    if (action_id == "__pause") {
        if (top_screen() == ScreenId::Gameplay) return static_cast<bool>(push(ScreenId::Pause));
        if (top_screen() == ScreenId::Pause) return static_cast<bool>(pop());
        return false;
    }

    // Title actions
    if (action_id == "title.new_game") {
        pending_load_from_slot_ = false;
        play_time_s_ = 0.0;
        if (hooks_.begin_session) return start_session({});
        return static_cast<bool>(push(ScreenId::Loading));
    }
    if (action_id == "title.save_load" || action_id == "pause.saveload") {
        return static_cast<bool>(push(ScreenId::SaveLoad));
    }
    if (action_id == "title.settings" || action_id == "pause.settings") {
        return static_cast<bool>(push(ScreenId::Settings));
    }
    if (action_id == "title.credits") {
        return static_cast<bool>(push(ScreenId::Credits));
    }
    if (action_id == "title.ending" || action_id == "pause.ending") {
        return static_cast<bool>(finish_game({}));
    }
    if (action_id == "title.quit" || action_id == "ending.quit") {
        quit_requested_ = true;
        if (hooks_.on_quit_requested) hooks_.on_quit_requested();
        return true;
    }

    // Save / Load actions
    if (action_id == "saveload.select") {
        const u32 idx = static_cast<u32>(std::strtoul(std::string(arg).c_str(), nullptr, 10));
        if (idx < save_slots_.slot_count()) {
            selected_slot_ = idx;
            last_save_status_.clear(); // the "active slot" line says it
            sync_data_model();
            return true;
        }
        return false;
    }
    if (action_id == "saveload.save") {
        if (hooks_.can_save && !hooks_.can_save()) {
            last_save_status_ = ui_->translate("saveload.nothing_to_save");
            sync_data_model();
            return false;
        }
        auto res = save_current_to_slot(selected_slot_);
        last_save_status_ = res ? (ui_->translate("saveload.saved") + " (" + std::to_string(res->delta_bytes) + " B)")
                                : (ui_->translate("saveload.save_failed") + ": " + res.error().message);
        sync_data_model();
        return static_cast<bool>(res);
    }
    if (action_id == "saveload.load") {
        const SaveSlotInfo info = save_slots_.inspect_slot(DeltaSaveSlotManager::slot_id_for(selected_slot_));
        if (!info.occupied) {
            last_save_status_ = ui_->translate("saveload.empty");
            sync_data_model();
            return false;
        }
        if (hooks_.begin_session) {
            // Read and merge first: a damaged slot must not cost the running game.
            auto loaded = load_from_slot(selected_slot_);
            if (!loaded) {
                last_save_status_ = ui_->translate("saveload.load_failed") + ": " + loaded.error().message;
                sync_data_model();
                return false;
            }
            return start_session({.scene_json = std::move(loaded->merged_scene_json),
                                  .play_state_json = std::move(loaded->play_state_json)});
        }
        pending_load_from_slot_ = true;
        pending_load_slot_index_ = selected_slot_;
        return static_cast<bool>(push(ScreenId::Loading));
    }

    // Pause actions
    if (action_id == "pause.resume") {
        return static_cast<bool>(pop());
    }
    if (action_id == "pause.title" || action_id == "ending.title") {
        end_session();
        last_save_status_.clear();
        return static_cast<bool>(replace_all(ScreenId::Title));
    }

    // Settings actions
    if (action_id == "settings.cycle_resolution") {
        usize idx = 0;
        for (usize i = 0; i < kResolutions.size(); ++i) {
            if (kResolutions[i].first == draft_settings_.width && kResolutions[i].second == draft_settings_.height) {
                idx = (i + 1u) % kResolutions.size();
                break;
            }
        }
        draft_settings_.width = kResolutions[idx].first;
        draft_settings_.height = kResolutions[idx].second;
        sync_data_model();
        return true;
    }
    if (action_id == "settings.cycle_window_mode") {
        draft_settings_.window_mode =
            draft_settings_.window_mode == platform::WindowMode::Windowed     ? platform::WindowMode::Borderless
            : draft_settings_.window_mode == platform::WindowMode::Borderless ? platform::WindowMode::Fullscreen
                                                                              : platform::WindowMode::Windowed;
        sync_data_model();
        return true;
    }
    if (action_id == "settings.cycle_preset") {
        const u8 next = static_cast<u8>((static_cast<u8>(draft_settings_.graphics_preset) + 1u) % 4u);
        draft_settings_.graphics_preset = static_cast<GraphicsPreset>(next);
        sync_data_model();
        return true;
    }
    if (action_id == "settings.cycle_master_vol") {
        const i32 pct = static_cast<i32>(std::lround(draft_settings_.master_volume * 100.0f));
        draft_settings_.master_volume = static_cast<f32>(((pct + 20) % 120)) / 100.0f;
        sync_data_model();
        return true;
    }
    if (action_id == "settings.cycle_music_vol") {
        const i32 pct = static_cast<i32>(std::lround(draft_settings_.music_volume * 100.0f));
        draft_settings_.music_volume = static_cast<f32>(((pct + 20) % 120)) / 100.0f;
        sync_data_model();
        return true;
    }
    if (action_id == "settings.toggle_subtitles") {
        draft_settings_.subtitles_enabled = !draft_settings_.subtitles_enabled;
        sync_data_model();
        return true;
    }
    if (action_id == "settings.cycle_mouse_sensitivity") {
        draft_settings_.mouse_sensitivity = next_step(kSensitivities, draft_settings_.mouse_sensitivity);
        sync_data_model();
        return true;
    }
    if (action_id == "settings.cycle_gamepad_sensitivity") {
        draft_settings_.gamepad_sensitivity = next_step(kSensitivities, draft_settings_.gamepad_sensitivity);
        sync_data_model();
        return true;
    }
    if (action_id == "settings.toggle_invert_y") {
        draft_settings_.invert_y = !draft_settings_.invert_y;
        sync_data_model();
        return true;
    }
    if (action_id == "settings.cycle_locale") {
        usize idx = 0;
        for (usize i = 0; i < kLocales.size(); ++i) {
            if (draft_settings_.locale == kLocales[i]) {
                idx = (i + 1u) % kLocales.size();
                break;
            }
        }
        draft_settings_.locale = kLocales[idx];
        ui_->set_locale(draft_settings_.locale);
        sync_data_model();
        return true;
    }
    if (action_id == "settings.camera") {
        return top_screen() == ScreenId::Settings && static_cast<bool>(push(ScreenId::CameraComfort));
    }
    if (action_id == "camera.slide") { // "<name>:+1" | "<name>:-1" | "<name>:=<0-1>"
        const usize colon = arg.find(':');
        if (colon == std::string_view::npos) return false;
        const auto it = std::ranges::find(kComfortSliders, arg.substr(0, colon), &ComfortSlider::name);
        const std::string change(arg.substr(colon + 1u));
        if (it == kComfortSliders.end() || change.size() < 2u) return false;
        f32& value = draft_settings_.comfort.*(it->field);
        const f32 amount = std::strtof(change.c_str() + 1, nullptr);
        if (!std::isfinite(amount)) return false;
        const f32 notch = change[0] == '='   ? std::clamp(amount, 0.0f, 1.0f) * static_cast<f32>(it->notches())
                          : change[0] == '-' ? static_cast<f32>(it->notch(value)) - std::clamp(amount, 0.0f, 100.0f)
                                             : static_cast<f32>(it->notch(value)) + std::clamp(amount, 0.0f, 100.0f);
        value = it->value(static_cast<i32>(std::lround(notch)));
        sync_data_model();
        return true;
    }
    if (action_id == "camera.toggle_horizon_lock") {
        draft_settings_.comfort.horizon_lock = !draft_settings_.comfort.horizon_lock;
        sync_data_model();
        return true;
    }
    if (action_id == "camera.toggle_reticle") {
        draft_settings_.comfort.reticle = !draft_settings_.comfort.reticle;
        sync_data_model();
        return true;
    }
    if (action_id == "camera.reset") {
        draft_settings_.comfort = {};
        sync_data_model();
        return true;
    }
    if (action_id == "settings.apply") {
        if (auto r = apply_settings(draft_settings_, true); !r) return false;
        return static_cast<bool>(pop());
    }
    if (action_id == "settings.cancel") {
        draft_settings_ = settings_;
        ui_->set_locale(settings_.locale);
        return static_cast<bool>(pop());
    }

    return false;
}

/// Screen first, host second: a host that fails to start leaves nothing half-loaded on screen.
bool GameFlowStack::start_session(const SessionRequest& request) {
    ending_.reset();
    last_save_status_.clear();
    if (auto r = push(ScreenId::Loading); !r) return false;
    if (auto r = hooks_.begin_session(request); !r) {
        abort_loading(r.error().message);
        return false;
    }
    return true;
}

void GameFlowStack::abort_loading(const std::string& reason) {
    end_session();
    (void)replace_all(ScreenId::Title);
    last_save_status_ = ui_->translate("saveload.load_failed") + ": " + reason;
    sync_data_model();
}

void GameFlowStack::end_session() {
    subtitle_.clear();
    subtitle_left_s_ = 0.0f;
    if (hooks_.session_ended) hooks_.session_ended();
}

Result<void> GameFlowStack::finish_game(EndingInfo info) {
    if (!initialized_) return make_error(ErrorCode::InvalidArgument, "GameFlowStack is not initialized.");
    ending_ = std::move(info);
    end_session();
    return replace_all(ScreenId::Ending);
}

void GameFlowStack::show_subtitle(std::string text, f32 seconds) {
    subtitle_ = std::move(text);
    subtitle_left_s_ = subtitle_.empty() ? 0.0f : (std::max)(seconds, 0.0f);
    sync_data_model();
}

void GameFlowStack::update(f32 unscaled_dt) {
    if (!initialized_) return;
    const f32 dt = std::clamp(unscaled_dt, 0.0f, 0.25f);
    if (!stack_.empty()) {
        const ScreenId top = top_screen();
        if (top == ScreenId::Gameplay && window_focused_) {
            play_time_s_ += static_cast<f64>(dt);
            if (subtitle_left_s_ > 0.0f && (subtitle_left_s_ -= dt) <= 0.0f) show_subtitle({}, 0.0f);
        } else if (top == ScreenId::Loading) {
            if (hooks_.poll_loading_progress) {
                loading_progress_ = std::clamp(hooks_.poll_loading_progress(), 0.0f, 1.0f);
            } else {
                loading_progress_ = std::clamp(loading_progress_ + dt * 2.5f, 0.0f, 1.0f);
            }
            sync_data_model();
            if (hooks_.loading_error) {
                if (const std::string error = hooks_.loading_error(); !error.empty()) {
                    abort_loading(error);
                    ui_->update(dt);
                    return;
                }
            }
            // Held back while the window has no focus: the saved pre-focus-loss contexts belong to
            // this screen, and restoring them over the next one would leave the game without input.
            if (loading_progress_ >= 1.0f && window_focused_) {
                if (pending_load_from_slot_) {
                    pending_load_from_slot_ = false;
                    (void)load_from_slot(pending_load_slot_index_);
                }
                (void)replace_all(ScreenId::Gameplay);
                if (hooks_.session_started) {
                    if (auto r = hooks_.session_started(); !r) abort_loading(r.error().message);
                }
            }
        }
    }
    ui_->update(dt);
}

Result<void> GameFlowStack::apply_settings(const FlowSettings& next, bool persist) {
    settings_ = next;
    settings_.master_volume = std::clamp(settings_.master_volume, 0.0f, 1.0f);
    settings_.music_volume = std::clamp(settings_.music_volume, 0.0f, 1.0f);
    settings_.sfx_volume = std::clamp(settings_.sfx_volume, 0.0f, 1.0f);
    settings_.voice_volume = std::clamp(settings_.voice_volume, 0.0f, 1.0f);
    settings_.comfort = camera::sanitize(settings_.comfort);
    draft_settings_ = settings_;

    audio_->set_user_volumes(settings_.master_volume, settings_.music_volume,
                             settings_.sfx_volume, settings_.voice_volume);
    ui_->set_locale(settings_.locale);
    if (persist) persist_settings_to_store();
    if (hooks_.on_settings_applied) hooks_.on_settings_applied(settings_);
    sync_data_model();
    return {};
}

Result<SaveSlotInfo> GameFlowStack::save_current_to_slot(u32 slot_index) {
    const std::string slot_id = DeltaSaveSlotManager::slot_id_for(slot_index);
    std::string baseline = R"({"version":1,"entities":[]})";
    std::string current = R"({"version":1,"entities":[{"id":"player","name":"Player"}]})";
    if (hooks_.capture_baseline_and_current_scene) {
        auto pair = hooks_.capture_baseline_and_current_scene();
        if (!pair) return std::unexpected(pair.error());
        baseline = std::move(pair->first);
        current = std::move(pair->second);
    }
    std::string play_state;
    if (hooks_.capture_play_state) {
        auto state = hooks_.capture_play_state();
        if (!state) return std::unexpected(state.error());
        play_state = std::move(*state);
    }
    auto res = save_slots_.save_slot(slot_id, baseline, current, profile_.scene_label, play_time_s_, play_state);
    refresh_slots();
    sync_data_model();
    return res;
}

Result<LoadedDeltaSlot> GameFlowStack::load_from_slot(u32 slot_index) {
    const std::string slot_id = DeltaSaveSlotManager::slot_id_for(slot_index);
    std::string baseline = R"({"version":1,"entities":[]})";
    if (hooks_.capture_baseline_and_current_scene) {
        auto pair = hooks_.capture_baseline_and_current_scene();
        if (!pair) return std::unexpected(pair.error());
        baseline = std::move(pair->first);
    }
    auto loaded = save_slots_.load_slot(slot_id, baseline);
    if (!loaded) return std::unexpected(loaded.error());
    play_time_s_ = loaded->info.play_time_s;
    if (hooks_.apply_loaded_scene && !hooks_.begin_session) {
        if (auto r = hooks_.apply_loaded_scene(loaded->merged_scene_json); !r) {
            return std::unexpected(r.error());
        }
    }
    sync_data_model();
    return loaded;
}

ScreenId GameFlowStack::top_screen() const noexcept {
    return stack_.empty() ? ScreenId::Title : stack_.back().policy.id;
}

bool GameFlowStack::simulation_paused() const noexcept {
    if (!window_focused_ || stack_.empty()) return true;
    return stack_.back().policy.pauses_simulation;
}

FlowStatus GameFlowStack::status() const {
    FlowStatus st;
    st.initialized = initialized_;
    st.active_screen = stack_.empty() ? "" : std::string(screen_id_name(stack_.back().policy.id));
    for (const auto& f : stack_) st.stack.push_back(std::string(screen_id_name(f.policy.id)));
    st.active_input_context = input_ ? input_->active_context() : "";
    st.active_audio_snapshot = audio_ ? audio_->current().name : "";
    st.effective_master_volume = audio_ ? audio_->effective_master_volume() : 0.0f;
    st.simulation_paused = simulation_paused();
    st.window_focused = window_focused_;
    st.quit_requested = quit_requested_;
    st.selected_save_slot = selected_slot_;
    st.loading_progress = loading_progress_;
    st.locale = settings_.locale;
    st.transactions = tx_stats_;
    return st;
}

void GameFlowStack::refresh_slots() { slots_ = save_slots_.list_slots(); }

void GameFlowStack::sync_document_visibility() {
    if (!ui_) return;
    // Show the topmost active screen; under Pause keep the Gameplay HUD, and hide intermediate modal
    // menus so cards never visually overlap. The Settings card fills the safe area, HUD included.
    const std::string top_doc = stack_.empty() ? std::string{} : stack_.back().policy.doc_id;
    const bool show_gameplay_under =
        !stack_.empty() && stack_.back().policy.id == ScreenId::Pause &&
        std::ranges::any_of(stack_, [](const StackFrame& f) { return f.policy.id == ScreenId::Gameplay; });

    for (const ScreenId sid : kBuiltInScreens) {
        const std::string doc_id = policy_for(sid).doc_id;
        const bool vis = (doc_id == top_doc) || (show_gameplay_under && sid == ScreenId::Gameplay);
        ui_->show_document(doc_id, vis);
    }
}

void GameFlowStack::sync_data_model() {
    if (!ui_) return;
    const auto& slots = slots_;
    for (u32 i = 0; i < 3u; ++i) {
        std::string summary = ui_->translate("saveload.empty");
        if (i < slots.size() && slots[i].occupied) {
            summary = slots[i].scene_label + "  " + clock_str(slots[i].play_time_s) + "  (" + slots[i].timestamp_utc + ")";
        }
        if (i == selected_slot_) summary = "[ " + summary + " ]";
        ui_->bind_string("flow", "slot_" + std::to_string(i) + "_summary", summary);
    }

    ui_->bind_string("flow", "save_status",
                     last_save_status_.empty()
                         ? (ui_->translate("saveload.active") + " " + std::to_string(selected_slot_ + 1u))
                         : last_save_status_);
    ui_->bind_string("flow", "title_status", last_save_status_.empty() ? std::string(" ") : last_save_status_);
    const int pct = static_cast<int>(std::lround(loading_progress_ * 100.0f));
    ui_->bind_string("flow", "loading_label", std::to_string(pct) + "%");
    ui_->bind_string("flow", "loading_width_pct", std::to_string(pct) + "%");

    const std::string subtitle = profile_.host_gameplay ? subtitle_ : ui_->translate("hud.subtitle_sample");
    ui_->bind_bool("flow", "host_gameplay", profile_.host_gameplay);
    ui_->bind_string("flow", "subtitle_text", subtitle.empty() ? std::string(" ") : subtitle);
    ui_->bind_bool("flow", "subtitle_hidden", !settings_.subtitles_enabled || subtitle.empty());
    ui_->bind_string("flow", "hud_status",
                     "Preset: " + std::string(graphics_preset_name(settings_.graphics_preset)) +
                         " | Audio: " + pct_str(audio_->effective_master_volume()));
    ui_->bind_string("flow", "pause_status",
                     profile_.host_gameplay
                         ? profile_.scene_label + "  " + clock_str(play_time_s_)
                         : "Input: " + input_->active_context() + " | Audio: " + audio_->current().name +
                               " (" + pct_str(audio_->effective_master_volume()) + ")");

    // translate() returns the key itself when the game has no such string.
    const std::string credits = ui_->translate("credits.text");
    const bool no_credits = credits.empty() || credits == "credits.text";
    ui_->bind_bool("flow", "credits_hidden", no_credits);
    ui_->bind_string("flow", "credits_text", no_credits ? std::string(" ") : credits);

    ui_->bind_bool("flow", "reticle_hidden", !settings_.comfort.reticle);

    const bool editing = top_screen() == ScreenId::Settings || top_screen() == ScreenId::CameraComfort;
    const FlowSettings& s = editing ? draft_settings_ : settings_;
    for (const ComfortSlider& d : kComfortSliders) {
        const f32 v = s.comfort.*(d.field);
        const std::string name(d.name);
        const f32 share = static_cast<f32>(d.notch(v)) / static_cast<f32>(d.notches());
        ui_->bind_string("flow", name + "_width", pct_str(share));
        ui_->bind_string("flow", name + "_label",
                         d.off_notch && v <= 0.0f ? ui_->translate("camera.fov_scene")
                         : d.hi <= 1.0f           ? pct_str(v)
                                                  : std::to_string(static_cast<i32>(std::lround(v))) + "°");
    }
    ui_->bind_string("flow", "horizon_lock_label", s.comfort.horizon_lock ? "ON" : "OFF");
    ui_->bind_string("flow", "reticle_label", s.comfort.reticle ? "ON" : "OFF");
    ui_->bind_string("flow", "res_label", std::to_string(s.width) + " x " + std::to_string(s.height));
    ui_->bind_string("flow", "window_mode_label", window_mode_str(s.window_mode));
    ui_->bind_string("flow", "preset_label", std::string(graphics_preset_name(s.graphics_preset)));
    {
        constexpr std::array<std::string_view, 4> kHints{"settings.preset_low", "settings.preset_medium",
                                                         "settings.preset_high", "settings.preset_ultra"};
        ui_->bind_string("flow", "preset_hint", ui_->translate(kHints[static_cast<usize>(s.graphics_preset) % 4u]));
        ui_->bind_string("flow", "adapter_label",
                         profile_.adapter_label.empty()
                             ? std::string(" ")
                             : profile_.adapter_label + "  |  " + ui_->translate("settings.recommended") + " " +
                                   std::string(graphics_preset_name(profile_.recommended_preset)));
    }
    ui_->bind_string("flow", "master_vol_label", pct_str(s.master_volume));
    ui_->bind_string("flow", "music_vol_label", pct_str(s.music_volume));
    ui_->bind_string("flow", "subtitles_label", s.subtitles_enabled ? "ON" : "OFF");
    ui_->bind_string("flow", "locale_label", s.locale);
    ui_->bind_string("flow", "mouse_sens_label", pct_str(s.mouse_sensitivity, 10.0f));
    ui_->bind_string("flow", "pad_sens_label", pct_str(s.gamepad_sensitivity, 10.0f));
    ui_->bind_string("flow", "invert_y_label", s.invert_y ? "ON" : "OFF");

    if (ending_ && !ending_->id.empty()) {
        const auto fill = [&](std::string_view key) {
            std::string text = ui_->translate(key);
            auto params = ending_->params;
            params.emplace("time", clock_str(play_time_s_));
            for (const auto& [name, value] : params) {
                const std::string token = "{" + name + "}";
                for (usize at = 0; (at = text.find(token, at)) != std::string::npos; at += value.size()) {
                    text.replace(at, token.size(), value);
                }
            }
            return text;
        };
        ui_->bind_string("flow", "ending_header", fill("ending." + ending_->id + ".header"));
        ui_->bind_string("flow", "ending_summary", fill("ending." + ending_->id + ".summary"));
        ui_->bind_string("flow", "ending_stats", fill("ending.stats"));
        ui_->commit_model("flow");
        return;
    }
    ui_->bind_string("flow", "ending_header", ui_->translate("ending.header"));
    ui_->bind_string("flow", "ending_summary", ui_->translate("ending.summary"));
    char buf[192]{};
    std::snprintf(buf, sizeof(buf), "Preset: %s | Res: %ux%u | Locale: %s | Tx: %llu commits / %llu rollbacks",
                  std::string(graphics_preset_name(settings_.graphics_preset)).c_str(),
                  settings_.width, settings_.height, settings_.locale.c_str(),
                  static_cast<unsigned long long>(tx_stats_.commits),
                  static_cast<unsigned long long>(tx_stats_.rollbacks));
    ui_->bind_string("flow", "ending_stats", buf);
    ui_->commit_model("flow");
}

void GameFlowStack::load_settings_from_store() {
    if (!store_) return;
    auto read_f32 = [&](std::string_view key, f32& out) {
        if (auto raw = store_->get_setting(key)) {
            f64 v = 0.0;
            if (!glz::read_json(v, *raw) && std::isfinite(v)) out = static_cast<f32>(v);
        }
    };
    auto read_u32 = [&](std::string_view key, u32& out) {
        if (auto raw = store_->get_setting(key)) {
            f64 v = 0.0;
            if (!glz::read_json(v, *raw) && std::isfinite(v) && v > 0.0) out = static_cast<u32>(v);
        }
    };
    auto read_bool = [&](std::string_view key, bool& out) {
        if (auto raw = store_->get_setting(key)) {
            bool v = false;
            if (!glz::read_json(v, *raw)) out = v;
        }
    };
    auto read_str = [&](std::string_view key, std::string& out) {
        if (auto raw = store_->get_setting(key)) {
            std::string v;
            if (!glz::read_json(v, *raw) && !v.empty()) out = std::move(v);
        }
    };

    read_u32("video.width", settings_.width);
    read_u32("video.height", settings_.height);
    std::string mode;
    read_str("video.window_mode", mode);
    if (mode == "borderless") settings_.window_mode = platform::WindowMode::Borderless;
    else if (mode == "fullscreen") settings_.window_mode = platform::WindowMode::Fullscreen;
    else if (mode == "windowed") settings_.window_mode = platform::WindowMode::Windowed;

    std::string preset;
    read_str("video.graphics_preset", preset);
    if (preset == "Low") settings_.graphics_preset = GraphicsPreset::Low;
    else if (preset == "Medium") settings_.graphics_preset = GraphicsPreset::Medium;
    else if (preset == "Ultra") settings_.graphics_preset = GraphicsPreset::Ultra;
    else if (preset == "High") settings_.graphics_preset = GraphicsPreset::High;

    read_f32("audio.master_volume", settings_.master_volume);
    read_f32("audio.music_volume", settings_.music_volume);
    read_f32("audio.sfx_volume", settings_.sfx_volume);
    read_f32("audio.voice_volume", settings_.voice_volume);
    read_bool("subtitle.enabled", settings_.subtitles_enabled);
    read_f32("subtitle.size", settings_.subtitle_size);
    read_f32("subtitle.background_opacity", settings_.subtitle_bg_opacity);
    read_str("ui.locale", settings_.locale);
    read_f32("input.mouse_sensitivity", settings_.mouse_sensitivity);
    read_f32("input.gamepad_sensitivity", settings_.gamepad_sensitivity);
    read_bool("input.invert_y", settings_.invert_y);
    camera::Comfort& c = settings_.comfort;
    read_f32("camera.shake_strength", c.shake);
    read_f32("camera.head_bob_strength", c.head_bob);
    read_bool("camera.horizon_lock", c.horizon_lock);
    read_bool("camera.reticle", c.reticle);
    read_f32("camera.speed_vignette", c.speed_vignette);
    read_f32("camera.fov", c.fov_deg);
    read_f32("camera.fov_kick_cap", c.fov_kick_cap_deg);
    c = camera::sanitize(c);
}

void GameFlowStack::persist_settings_to_store() const {
    if (!store_) return;
    auto write_json_val = [&](std::string_view key, const auto& val) {
        std::string j;
        if (!glz::write_json(val, j)) (void)store_->set_setting(key, j);
    };
    write_json_val("video.width", settings_.width);
    write_json_val("video.height", settings_.height);
    write_json_val("video.window_mode", window_mode_str(settings_.window_mode));
    write_json_val("video.graphics_preset", std::string(graphics_preset_name(settings_.graphics_preset)));
    write_json_val("audio.master_volume", settings_.master_volume);
    write_json_val("audio.music_volume", settings_.music_volume);
    write_json_val("audio.sfx_volume", settings_.sfx_volume);
    write_json_val("audio.voice_volume", settings_.voice_volume);
    write_json_val("subtitle.enabled", settings_.subtitles_enabled);
    write_json_val("subtitle.size", settings_.subtitle_size);
    write_json_val("subtitle.background_opacity", settings_.subtitle_bg_opacity);
    write_json_val("ui.locale", settings_.locale);
    write_json_val("input.mouse_sensitivity", settings_.mouse_sensitivity);
    write_json_val("input.gamepad_sensitivity", settings_.gamepad_sensitivity);
    write_json_val("input.invert_y", settings_.invert_y);
    const camera::Comfort& c = settings_.comfort;
    write_json_val("camera.shake_strength", c.shake);
    write_json_val("camera.head_bob_strength", c.head_bob);
    write_json_val("camera.horizon_lock", c.horizon_lock);
    write_json_val("camera.reticle", c.reticle);
    write_json_val("camera.speed_vignette", c.speed_vignette);
    write_json_val("camera.fov", c.fov_deg);
    write_json_val("camera.fov_kick_cap", c.fov_kick_cap_deg);
}

} // namespace yr::flow
