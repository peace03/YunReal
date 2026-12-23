// Item 239 (Phase G2-c): see sequence_player.hpp.
#include "yunreal/sequencer/sequence_player.hpp"

#include <algorithm>
#include <cmath>

namespace yr::sequencer {

f64 step_seconds(f32 dt) noexcept {
    if (!std::isfinite(dt) || dt <= 0.0f) return 0.0;
    const f64 exact = 1.0 / std::round(1.0 / static_cast<f64>(dt));
    return static_cast<f32>(exact) == dt ? exact : static_cast<f64>(dt);
}

const char* play_state_name(PlayState s) noexcept {
    static constexpr const char* kNames[] = {"idle", "playing", "paused", "finished"};
    return kNames[static_cast<u32>(s)];
}

const char* end_reason_name(EndReason r) noexcept {
    static constexpr const char* kNames[] = {"", "completed", "skipped", "stopped"};
    return kNames[static_cast<u32>(r)];
}

void SequencePlayer::start(const Sequence& s, f64 start_s, bool paused) {
    seq_ = s;
    done_.assign(seq_.events.size(), 0);
    clock_ = t_ = quantize_time(seq_, start_s);
    state_ = paused ? PlayState::Paused : PlayState::Playing;
    end_ = EndReason::None;
}

void SequencePlayer::replace(const Sequence& s) {
    std::vector<u8> done(s.events.size(), 0);
    for (usize i = 0; i < s.events.size(); ++i) {
        for (usize j = 0; j < seq_.events.size(); ++j) {
            if (seq_.events[j].name == s.events[i].name) done[i] = done_[j];
        }
    }
    seq_ = s;
    done_ = std::move(done);
    clock_ = t_ = quantize_time(seq_, t_);
}

Step SequencePlayer::tick(f64 dt) {
    Step step;
    if (state_ != PlayState::Playing || !std::isfinite(dt) || dt <= 0.0) return step;
    const f64 from = t_;
    const f64 end = quantize_time(seq_, seq_.duration_s);
    clock_ += dt; // not from the rounded t_: 60 steps of 1/60 s must be 1 s
    t_ = quantize_time(seq_, clock_);
    const bool last = t_ >= end;
    for (u32 i = 0; i < seq_.events.size(); ++i) {
        const EventCue& e = seq_.events[i];
        const f64 at = quantize_time(seq_, e.t);
        if (at < from || (at >= t_ && !last)) continue;
        if (e.mandatory && done_[i] != 0) continue;
        done_[i] = 1;
        step.fired.push_back({.index = i});
    }
    if (last) {
        Step tail = finish(EndReason::Completed);
        step.fired.insert(step.fired.end(), tail.fired.begin(), tail.fired.end());
        step.end = tail.end;
    }
    return step;
}

void SequencePlayer::seek(f64 t) {
    if (active()) clock_ = t_ = quantize_time(seq_, t);
}

void SequencePlayer::pause() noexcept {
    if (state_ == PlayState::Playing) state_ = PlayState::Paused;
}

void SequencePlayer::resume() noexcept {
    if (state_ == PlayState::Paused) state_ = PlayState::Playing;
}

Step SequencePlayer::skip() {
    if (!active() || !seq_.skippable) return {};
    return finish(EndReason::Skipped);
}

Step SequencePlayer::stop() {
    Step step;
    if (!active()) return step;
    state_ = PlayState::Finished;
    end_ = step.end = EndReason::Stopped;
    return step;
}

Step SequencePlayer::finish(EndReason reason) {
    Step step;
    for (u32 i = 0; i < seq_.events.size(); ++i) {
        if (!seq_.events[i].mandatory || done_[i] != 0) continue;
        done_[i] = 1;
        step.fired.push_back({.index = i, .fast_forward = true});
    }
    t_ = quantize_time(seq_, seq_.duration_s);
    state_ = PlayState::Finished;
    end_ = step.end = reason;
    return step;
}

} // namespace yr::sequencer
