#pragma once
// Item 236 (Phase G1-c): scene transition contract. A host (flow UI, scripts, MCP) starts a
// transition with EngineRuntime::begin_scene_transition(TransitionDesc), keeps stepping and rendering
// as usual, and reads TransitionStatus (progress bar, cover alpha) and TransitionEvents. The runtime
// advances the transition once per render_frame(); nothing exists before the first begin.
//
//   Loading   old level still live; workers parse the scene and decode models, the render thread
//             uploads them under upload_budget_ms per frame
//   Covering  everything is resident; waiting until the player cannot see the level (fade at 1, or
//             the airlock / elevator door shut)
//   Swapping  level-scoped data is replaced (old level retired to the deferred destroy queue)
//   Warming   new level renders behind the cover until no pipeline / terrain / foliage build is left
//   Revealing cover fades out / the arrival door is commanded open
//   Completed | Failed | Cancelled   terminal; the status stays readable until the next begin

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace yr::world_stream {

enum class TransitionPhase : u8 {
    Idle = 0,
    Loading,
    Covering,
    Swapping,
    Warming,
    Revealing,
    Completed,
    Failed,
    Cancelled,
};

[[nodiscard]] std::string_view to_string(TransitionPhase phase) noexcept;

/// How the swap is hidden from the player.
enum class CoverMode : u8 {
    Fade = 0, ///< the host draws TransitionStatus::cover as a full-screen alpha (loading screen)
    Door,     ///< diegetic: a PressureDoor (airlock / elevator) shuts; cover stays 0
    None,     ///< hard cut as soon as the level is loaded
};

struct TransitionDesc {
    std::string scene_path;     ///< target `.yun.scene.json`
    std::string scene_json;     ///< saved state to load instead of the file's text ("" = the file)
    CoverMode cover = CoverMode::Fade;
    f32 fade_s = 0.35f;         ///< Fade: seconds to full cover, and back
    bool cover_after_load = false; ///< keep playing until the level is resident, then cover
    std::string door;           ///< Door: PressureDoor entity id, closed in the old level before the swap
    std::string arrival_door;   ///< Door: PressureDoor of the new level opened at the reveal ("" = `door`)
    /// Entity id present in both levels (elevator car, airlock chamber): carried entities keep their
    /// pose relative to it. Empty = the new level's authored poses are used.
    std::string anchor;
    /// Entity ids present in both levels whose Transform is carried through `anchor`; empty = the
    /// primary camera's entity.
    std::vector<std::string> carry;
    f32 upload_budget_ms = 2.0f; ///< render-thread upload time per frame while loading
    u32 min_warm_frames = 3;     ///< frames rendered behind the cover after the swap, at least...
    u32 max_warm_frames = 240;   ///< ...and at most (a scene that keeps building lazily still reveals)
    f32 door_timeout_s = 20.0f;  ///< Door: fail when the door is not shut by then (blocked leaf)
};

/// Snapshot for progress UI. Aggregate; safe to copy every frame.
struct TransitionStatus {
    u64 id = 0; ///< 0 = no transition was started yet
    TransitionPhase phase = TransitionPhase::Idle;
    std::string from_scene;
    std::string to_scene;
    f32 progress = 0.0f; ///< 0..1, never decreases within one transition
    f32 cover = 0.0f;    ///< 0..1 full-screen cover the host should draw (Fade mode)
    bool active = false; ///< Loading .. Revealing
    bool gameplay_blocked = false; ///< Swapping / Warming, or Covering under a fade: ignore player input
    u32 units_done = 0;  ///< models prepared + uploaded
    u32 units_total = 0;
    std::string current; ///< asset being uploaded (loading hint)
    std::string error;   ///< Failed only
    f64 elapsed_ms = 0.0;
};

enum class TransitionEventKind : u8 { Started = 0, Covered, Swapped, Completed, Failed, Cancelled };

[[nodiscard]] std::string_view to_string(TransitionEventKind kind) noexcept;

/// Events carry a global sequence number, so several consumers (UI, scripts, tools) each poll with
/// their own cursor and none steals events from another.
struct TransitionEvent {
    u64 sequence = 0;
    u64 transition_id = 0;
    TransitionEventKind kind = TransitionEventKind::Started;
    std::string scene;
    std::string error;
};

/// What the runtime observed since the last update; the tracker decides phase, cover and events.
struct TransitionSignals {
    bool loaded = false;     ///< every model of the target level is resident
    bool door_shut = false;  ///< Door mode: leaves closed
    bool swapped = false;    ///< Swapping finished
    bool frame_settled = false; ///< Warming: the last frame created no pipeline and built nothing
    u32 units_done = 0;
    u32 units_total = 0;
};

/// Pure state machine (no GPU, ECS or clock access), so its rules are unit-tested directly.
class TransitionTracker {
public:
    /// Fails while another transition is active, or for an empty path / non-finite numbers.
    [[nodiscard]] Result<u64> begin(TransitionDesc desc, std::string from_scene);
    /// Advances by `dt_s` of real time and returns the phase to work on this frame.
    TransitionPhase update(f32 dt_s, const TransitionSignals& signals);
    void fail(std::string error);
    /// Only before the swap (Loading / Covering); false afterwards.
    bool cancel();
    void set_current(std::string asset) { status_.current = std::move(asset); }

    [[nodiscard]] const TransitionDesc& desc() const noexcept { return desc_; }
    [[nodiscard]] const TransitionStatus& status() const noexcept { return status_; }
    /// Retained events (the last 64) with sequence > `after`, oldest first.
    [[nodiscard]] std::vector<TransitionEvent> events_after(u64 after) const;

private:
    void enter(TransitionPhase phase);
    void emit(TransitionEventKind kind);
    void raise_progress(f32 value) noexcept;

    TransitionDesc desc_;
    TransitionStatus status_;
    std::vector<TransitionEvent> events_;
    u64 next_id_ = 1;
    u64 next_sequence_ = 1;
    u32 warm_frames_ = 0;
    f32 phase_s_ = 0.0f;
};

} // namespace yr::world_stream
