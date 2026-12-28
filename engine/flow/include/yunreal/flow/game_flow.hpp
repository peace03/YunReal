#pragma once

// Item 235 (Phase G1-b): Frontend Game Flow Push/Pop Screen Stack.
// Screens: Title -> Save/Load (delta slots) -> Loading -> Gameplay -> Pause -> Settings -> Ending.
// OnFocusLost and OnPop restore input context and audio snapshot in one atomic transaction.

#include "yunreal/camera/post_offset.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/flow/audio_snapshot.hpp"
#include "yunreal/flow/input_context_port.hpp"
#include "yunreal/flow/save_slots.hpp"
#include "yunreal/platform/user_store.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/ui/ui_backend.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::flow {

enum class ScreenId : u8 {
    Title = 0,
    SaveLoad,
    Loading,
    Gameplay,
    Pause,
    Settings,
    Ending,
    CameraComfort, ///< opened from Settings, edits the same draft
    Credits,       ///< asset credits from the game string `credits.text`; Title shows its button only when set
    Custom,
};

[[nodiscard]] std::string_view screen_id_name(ScreenId id) noexcept;
[[nodiscard]] ScreenId parse_screen_id(std::string_view name) noexcept;

enum class GraphicsPreset : u8 {
    Low = 0,
    Medium,
    High,
    Ultra,
};

[[nodiscard]] std::string_view graphics_preset_name(GraphicsPreset preset) noexcept;

struct FlowSettings {
    u32 width = 1280;
    u32 height = 720;
    platform::WindowMode window_mode = platform::WindowMode::Windowed;
    GraphicsPreset graphics_preset = GraphicsPreset::High;
    f32 master_volume = 0.85f;
    f32 music_volume = 0.75f;
    f32 sfx_volume = 0.90f;
    f32 voice_volume = 1.00f;
    bool subtitles_enabled = true;
    f32 subtitle_size = 32.0f;
    f32 subtitle_bg_opacity = 0.55f;
    std::string locale = "ko";
    f32 mouse_sensitivity = 1.0f;   ///< input.mouse_sensitivity
    f32 gamepad_sensitivity = 1.0f; ///< input.gamepad_sensitivity
    bool invert_y = false;          ///< input.invert_y
    camera::Comfort comfort;        ///< camera.shake_strength ... (Phase K)

    [[nodiscard]] bool operator==(const FlowSettings&) const = default;
};

struct ScreenPolicy {
    ScreenId id = ScreenId::Title;
    std::string doc_id;
    std::string input_context = "ui_menu";
    AudioSnapshot audio_snapshot = make_menu_audio_snapshot();
    bool pauses_simulation = true;
    bool transparent = false; ///< true: underlying scene/screen stays visible underneath
    bool locks_cursor = false;
};

struct FlowTransactionStats {
    u64 commits = 0;
    u64 rollbacks = 0;
    u64 focus_lost_count = 0;
    u64 focus_gained_count = 0;
    u64 pushes = 0;
    u64 pops = 0;
};

/// How a host with its own gameplay (yunreal_player --play) differs from the stand-alone demo flow.
struct FlowHostProfile {
    std::string gameplay_context = "gameplay"; ///< base input context while playing
    /// Adds a small non-blocking `flow_system` layer (pause only) above the gameplay script's own
    /// layers and lifts the menus above both.
    bool system_layer = false;
    /// The host draws its own HUD and decides when the ending comes: the demo HUD, the sample
    /// subtitle and the menu shortcuts to the ending are hidden.
    bool host_gameplay = false;
    std::string scene_label = "active_scene"; ///< shown in the save slots
    std::string adapter_label; ///< Settings: GPU, memory, ray tracing support (empty = no line)
    GraphicsPreset recommended_preset = GraphicsPreset::High; ///< of that adapter
};

/// What a play session starts from. Both empty = a new game.
struct SessionRequest {
    std::string scene_json;
    std::string play_state_json;
};

/// Result shown by the Ending screen: strings ending.<id>.header / .summary and ending.stats, whose
/// `{name}` placeholders are filled from `params` (and `{time}` from the play time).
struct EndingInfo {
    std::string id;
    std::map<std::string, std::string> params;
};

/// Host callbacks connecting GameFlowStack to EngineRuntime / player (optional in unit tests).
struct FlowHostHooks {
    std::function<Result<std::pair<std::string, std::string>>()> capture_baseline_and_current_scene;
    std::function<Result<void>(std::string_view merged_scene_json)> apply_loaded_scene;
    std::function<void(const FlowSettings&)> on_settings_applied;
    std::function<f32()> poll_loading_progress; ///< returns 0..1; empty = simulated loading
    std::function<void()> on_quit_requested;

    // Hosts with real sessions (all optional). begin_session starts loading in the background while
    // poll_loading_progress reports it; session_started runs once the gameplay screen is active.
    std::function<Result<void>(const SessionRequest&)> begin_session;
    std::function<std::string()> loading_error; ///< non-empty = the load failed
    std::function<Result<void>()> session_started;
    std::function<void()> session_ended;
    std::function<Result<std::string>()> capture_play_state;
    std::function<bool()> can_save;
};

struct FlowStatus {
    bool initialized = false;
    std::string active_screen;
    std::vector<std::string> stack;
    std::string active_input_context;
    std::string active_audio_snapshot;
    f32 effective_master_volume = 1.0f;
    bool simulation_paused = true;
    bool window_focused = true;
    bool quit_requested = false;
    u32 selected_save_slot = 0;
    f32 loading_progress = 0.0f;
    std::string locale = "ko";
    FlowTransactionStats transactions{};
};

/// Atomic two-phase transaction updating both IInputContextPort and AudioSnapshotController.
/// If either side fails, both are restored to their pre-transaction state.
struct AtomicFlowTransaction {
    [[nodiscard]] static Result<void> apply_context_and_audio(
        IInputContextPort& input,
        AudioSnapshotController& audio,
        std::string_view next_context,
        const AudioSnapshot& next_audio,
        FlowTransactionStats* stats = nullptr,
        i32 priority = platform::input_priority::kUi);

    [[nodiscard]] static Result<void> restore_snapshot(
        IInputContextPort& input,
        AudioSnapshotController& audio,
        const InputContextSnapshot& saved_input,
        const AudioSnapshot& saved_audio,
        FlowTransactionStats* stats = nullptr);
};

/// Push/Pop frontend screen stack managing Title, Save/Load, Loading, Gameplay, Pause,
/// Settings, and Ending screens over IUIBackend with atomic input+audio restoration.
class GameFlowStack {
public:
    GameFlowStack(ui::IUIBackend* ui_backend,
                  IInputContextPort* input_port,
                  AudioSnapshotController* audio_ctrl,
                  platform::UserStore* user_store = nullptr);
    ~GameFlowStack();

    GameFlowStack(const GameFlowStack&) = delete;
    GameFlowStack& operator=(const GameFlowStack&) = delete;

    /// Loads all 9 frontend screen documents into IUIBackend, initializes settings/slots,
    /// and pushes the initial screen (default: Title).
    [[nodiscard]] Result<void> initialize(ScreenId initial_screen = ScreenId::Title);
    void shutdown();

    void set_host_hooks(FlowHostHooks hooks) { hooks_ = std::move(hooks); }
    /// Call before initialize().
    void set_host_profile(FlowHostProfile profile) { profile_ = std::move(profile); }

    /// Push a screen on top of the stack (fires OnFocusLost on previous top, applies new
    /// input context + audio snapshot in one atomic transaction).
    [[nodiscard]] Result<void> push(ScreenId screen);
    /// Pop the top screen (fires OnPop, restores previous screen's input context + audio
    /// snapshot in one atomic transaction). Refuses to pop the last remaining screen unless forced.
    [[nodiscard]] Result<void> pop(bool allow_empty = false);
    /// Replaces the entire stack cleanly with `screen`.
    [[nodiscard]] Result<void> replace_all(ScreenId screen);

    /// Window focus lost/gained notifications: OnFocusLost captures & switches input+audio
    /// atomically; OnFocusGained restores the exact pre-loss snapshot atomically.
    [[nodiscard]] Result<void> on_window_focus_lost();
    [[nodiscard]] Result<void> on_window_focus_gained();

    /// Ends the play session and shows the Ending screen with this result.
    [[nodiscard]] Result<void> finish_game(EndingInfo info);
    /// Subtitle line over the gameplay (needs the subtitle setting); it goes away after `seconds`
    /// of unpaused play.
    void show_subtitle(std::string text, f32 seconds);

    /// Drives the active screen with semantic keyboard / gamepad navigation.
    bool handle_nav(ui::UiNavAction action);
    /// Invokes a named UI action directly (same path as clicking / confirming a button).
    bool handle_action(std::string_view action_id, std::string_view arg = {});

    /// Advances active screen (e.g. Loading progress, Gameplay play time, UI transitions).
    void update(f32 unscaled_dt);

    /// Settings access & persistence (UserStore + audio + UI locale + host callback).
    [[nodiscard]] const FlowSettings& settings() const noexcept { return settings_; }
    [[nodiscard]] Result<void> apply_settings(const FlowSettings& next, bool persist = true);

    /// Delta save slot operations (delegating to DeltaSaveSlotManager).
    [[nodiscard]] DeltaSaveSlotManager& save_slots() noexcept { return save_slots_; }
    [[nodiscard]] const DeltaSaveSlotManager& save_slots() const noexcept { return save_slots_; }
    [[nodiscard]] Result<SaveSlotInfo> save_current_to_slot(u32 slot_index);
    [[nodiscard]] Result<LoadedDeltaSlot> load_from_slot(u32 slot_index);

    [[nodiscard]] bool empty() const noexcept { return stack_.empty(); }
    [[nodiscard]] usize depth() const noexcept { return stack_.size(); }
    [[nodiscard]] ScreenId top_screen() const noexcept;
    [[nodiscard]] bool simulation_paused() const noexcept;
    [[nodiscard]] bool quit_requested() const noexcept { return quit_requested_; }
    [[nodiscard]] FlowStatus status() const;
    [[nodiscard]] bool window_focused() const noexcept { return window_focused_; }
    /// Relative mouse mode wanted now (gameplay on top, window focused).
    [[nodiscard]] bool wants_cursor_lock() const noexcept;
    [[nodiscard]] const std::string& status_message() const noexcept { return last_save_status_; }

    [[nodiscard]] static ScreenPolicy policy_for(ScreenId screen);
    [[nodiscard]] static std::string build_screen_rml(ScreenId screen);

private:
    struct StackFrame {
        ScreenPolicy policy;
        InputContextSnapshot pre_push_input;
        AudioSnapshot pre_push_audio;
        bool had_previous = false;
    };

    [[nodiscard]] i32 priority_for(ScreenId screen) const noexcept;
    [[nodiscard]] bool start_session(const SessionRequest& request);
    void abort_loading(const std::string& reason);
    void end_session();
    void refresh_slots();
    void sync_document_visibility();
    void sync_data_model();
    void load_settings_from_store();
    void persist_settings_to_store() const;

    ui::IUIBackend* ui_ = nullptr;
    IInputContextPort* input_ = nullptr;
    AudioSnapshotController* audio_ = nullptr;
    platform::UserStore* store_ = nullptr;
    DeltaSaveSlotManager save_slots_;
    FlowHostHooks hooks_{};
    FlowHostProfile profile_{};
    std::vector<SaveSlotInfo> slots_; ///< list_slots() copy: reading them hits the disk
    std::optional<EndingInfo> ending_;
    std::string subtitle_;
    f32 subtitle_left_s_ = 0.0f;

    bool initialized_ = false;
    bool quit_requested_ = false;
    bool window_focused_ = true;
    InputContextSnapshot pre_focus_loss_input_{};
    AudioSnapshot pre_focus_loss_audio_{};

    FlowSettings settings_{};
    FlowSettings draft_settings_{};
    u32 selected_slot_ = 0;
    f32 loading_progress_ = 0.0f;
    f64 play_time_s_ = 0.0;
    std::string last_save_status_;
    bool pending_load_from_slot_ = false;
    u32 pending_load_slot_index_ = 0;

    std::vector<StackFrame> stack_;
    FlowTransactionStats tx_stats_{};
};

} // namespace yr::flow
