#pragma once
// Item 239 (Phase G2-c): playback clock and event history of one sequence (pure logic).
//
//  - tick() crosses events in [from, to); the last tick includes the end.
//  - seek() fires nothing, in either direction.
//  - A mandatory event runs exactly once per playthrough. If a jump passed over it, it runs at the
//    end (natural or skipped), in time order. Other events run each time playback crosses them.
//  - skip() and the natural end share finish(), so both leave the same mandatory events done.
//  - stop() aborts: nothing else runs.
#include "yunreal/sequencer/sequence.hpp"

#include <vector>

namespace yr::sequencer {

enum class PlayState : u8 { Idle, Playing, Paused, Finished };
enum class EndReason : u8 { None, Completed, Skipped, Stopped };

struct FiredEvent {
    u32 index = 0;                         ///< Sequence::events
    bool fast_forward = false;             ///< fired by the end, not by playback: waits are 0
};

struct Step {
    std::vector<FiredEvent> fired;
    EndReason end = EndReason::None;       ///< set by the call that ended the playthrough
};

/// A fixed step as f64: 1.0f / 60.0f is really 0.016666668, which is 1 us off after 20 s. Steps next to
/// 1 / n become exactly 1 / n, so played time and typed time meet on the 1 us grid.
[[nodiscard]] f64 step_seconds(f32 dt) noexcept;

[[nodiscard]] const char* play_state_name(PlayState s) noexcept;
[[nodiscard]] const char* end_reason_name(EndReason r) noexcept;

class SequencePlayer {
public:
    /// Starts a new playthrough. Events before start_s count as passed over by a jump.
    void start(const Sequence& s, f64 start_s = 0.0, bool paused = false);
    /// Swaps the data under a running playthrough (hot reload); events done are matched by name.
    void replace(const Sequence& s);

    [[nodiscard]] Step tick(f64 dt);
    void seek(f64 t);
    void pause() noexcept;
    void resume() noexcept;
    /// Ends now if the sequence is skippable (else no change and end == None).
    [[nodiscard]] Step skip();
    [[nodiscard]] Step stop();

    [[nodiscard]] bool active() const noexcept { return state_ == PlayState::Playing || state_ == PlayState::Paused; }
    [[nodiscard]] PlayState state() const noexcept { return state_; }
    [[nodiscard]] EndReason end_reason() const noexcept { return end_; }
    [[nodiscard]] f64 time() const noexcept { return t_; }
    [[nodiscard]] const Sequence& sequence() const noexcept { return seq_; }
    [[nodiscard]] bool event_done(u32 index) const noexcept { return index < done_.size() && done_[index] != 0; }

private:
    [[nodiscard]] Step finish(EndReason reason);

    Sequence seq_;
    std::vector<u8> done_;                 ///< per event: ran in this playthrough
    f64 t_ = 0.0;                          ///< clock_ on the 1 us grid
    f64 clock_ = 0.0;
    PlayState state_ = PlayState::Idle;
    EndReason end_ = EndReason::None;
};

} // namespace yr::sequencer
