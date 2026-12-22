#include "yunreal/world_stream/transition.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace yr::world_stream {

namespace {

constexpr usize kMaxEvents = 64;
// Progress bar shares: loading dominates, the swap and warm-up are short.
constexpr f32 kLoadedProgress = 0.85f;
constexpr f32 kSwappedProgress = 0.92f;
constexpr f32 kWarmProgress = 0.99f;

[[nodiscard]] bool is_active(TransitionPhase p) noexcept {
    return p >= TransitionPhase::Loading && p <= TransitionPhase::Revealing;
}

} // namespace

std::string_view to_string(TransitionPhase phase) noexcept {
    switch (phase) {
    case TransitionPhase::Idle: return "idle";
    case TransitionPhase::Loading: return "loading";
    case TransitionPhase::Covering: return "covering";
    case TransitionPhase::Swapping: return "swapping";
    case TransitionPhase::Warming: return "warming";
    case TransitionPhase::Revealing: return "revealing";
    case TransitionPhase::Completed: return "completed";
    case TransitionPhase::Failed: return "failed";
    case TransitionPhase::Cancelled: return "cancelled";
    }
    return "idle";
}

std::string_view to_string(TransitionEventKind kind) noexcept {
    switch (kind) {
    case TransitionEventKind::Started: return "started";
    case TransitionEventKind::Covered: return "covered";
    case TransitionEventKind::Swapped: return "swapped";
    case TransitionEventKind::Completed: return "completed";
    case TransitionEventKind::Failed: return "failed";
    case TransitionEventKind::Cancelled: return "cancelled";
    }
    return "started";
}

Result<u64> TransitionTracker::begin(TransitionDesc desc, std::string from_scene) {
    if (is_active(status_.phase)) {
        return make_error(ErrorCode::InvalidArgument, "A scene transition is already running.", status_.to_scene);
    }
    if (desc.scene_path.empty()) {
        return make_error(ErrorCode::InvalidArgument, "TransitionDesc.scene_path is empty.");
    }
    if (!std::isfinite(desc.fade_s) || desc.fade_s < 0.0f || !std::isfinite(desc.upload_budget_ms) ||
        desc.upload_budget_ms < 0.0f || !std::isfinite(desc.door_timeout_s) || desc.door_timeout_s <= 0.0f) {
        return make_error(ErrorCode::InvalidArgument,
                          "TransitionDesc needs fade_s >= 0, upload_budget_ms >= 0 and door_timeout_s > 0.");
    }
    if (desc.cover == CoverMode::Door && desc.door.empty()) {
        return make_error(ErrorCode::InvalidArgument, "CoverMode::Door needs TransitionDesc.door.");
    }
    desc.max_warm_frames = (std::max)(desc.max_warm_frames, desc.min_warm_frames);
    desc_ = std::move(desc);
    status_ = TransitionStatus{.id = next_id_++, .from_scene = std::move(from_scene), .to_scene = desc_.scene_path};
    warm_frames_ = 0;
    enter(TransitionPhase::Loading);
    emit(TransitionEventKind::Started);
    return status_.id;
}

TransitionPhase TransitionTracker::update(f32 dt_s, const TransitionSignals& s) {
    if (!is_active(status_.phase)) {
        return status_.phase;
    }
    const f32 dt = std::isfinite(dt_s) ? (std::max)(dt_s, 0.0f) : 0.0f;
    phase_s_ += dt;
    status_.elapsed_ms += static_cast<f64>(dt) * 1000.0;
    const f32 fade_step = desc_.fade_s > 0.0f ? dt / desc_.fade_s : 1.0f;
    const bool fade = desc_.cover == CoverMode::Fade;

    if (status_.phase == TransitionPhase::Loading) {
        status_.units_done = s.units_done;
        status_.units_total = s.units_total;
        if (s.units_total > 0) {
            raise_progress(kLoadedProgress * static_cast<f32>(s.units_done) / static_cast<f32>(s.units_total));
        }
        if (fade && !desc_.cover_after_load) {
            status_.cover = (std::min)(status_.cover + fade_step, 1.0f);
        }
        if (s.loaded) {
            raise_progress(kLoadedProgress);
            enter(TransitionPhase::Covering);
            return status_.phase; // the cover is judged from the next frame on
        }
    } else if (status_.phase == TransitionPhase::Covering) {
        bool covered = desc_.cover == CoverMode::None;
        if (fade) {
            // The frame that shows full cover must be presented before the swap frame.
            covered = status_.cover >= 1.0f;
            status_.cover = (std::min)(status_.cover + fade_step, 1.0f);
        } else if (desc_.cover == CoverMode::Door) {
            covered = s.door_shut;
            if (!covered && phase_s_ > desc_.door_timeout_s) {
                fail("The transition door did not shut in time: " + desc_.door);
                return status_.phase;
            }
        }
        if (covered) {
            emit(TransitionEventKind::Covered);
            enter(TransitionPhase::Swapping);
        }
    } else if (status_.phase == TransitionPhase::Swapping) {
        if (s.swapped) {
            raise_progress(kSwappedProgress);
            emit(TransitionEventKind::Swapped);
            enter(TransitionPhase::Warming);
        }
    } else if (status_.phase == TransitionPhase::Warming) {
        ++warm_frames_;
        raise_progress((std::min)(kSwappedProgress + 0.01f * static_cast<f32>(warm_frames_), kWarmProgress));
        if ((warm_frames_ >= desc_.min_warm_frames && s.frame_settled) || warm_frames_ >= desc_.max_warm_frames) {
            enter(TransitionPhase::Revealing);
        }
    } else if (status_.phase == TransitionPhase::Revealing) {
        status_.cover = fade ? (std::max)(status_.cover - fade_step, 0.0f) : 0.0f;
        if (status_.cover <= 0.0f) {
            raise_progress(1.0f);
            enter(TransitionPhase::Completed);
            emit(TransitionEventKind::Completed);
        }
    }
    return status_.phase;
}

void TransitionTracker::fail(std::string error) {
    if (!is_active(status_.phase)) {
        return;
    }
    status_.error = std::move(error);
    status_.cover = 0.0f; // the old (or rolled back) level is shown again
    enter(TransitionPhase::Failed);
    emit(TransitionEventKind::Failed);
}

bool TransitionTracker::cancel() {
    if (status_.phase != TransitionPhase::Loading && status_.phase != TransitionPhase::Covering) {
        return false;
    }
    status_.cover = 0.0f;
    enter(TransitionPhase::Cancelled);
    emit(TransitionEventKind::Cancelled);
    return true;
}

std::vector<TransitionEvent> TransitionTracker::events_after(u64 after) const {
    std::vector<TransitionEvent> out;
    for (const TransitionEvent& e : events_) {
        if (e.sequence > after) out.push_back(e);
    }
    return out;
}

void TransitionTracker::enter(TransitionPhase phase) {
    status_.phase = phase;
    status_.active = is_active(phase);
    status_.gameplay_blocked = phase == TransitionPhase::Swapping || phase == TransitionPhase::Warming ||
                               (phase == TransitionPhase::Covering && desc_.cover == CoverMode::Fade);
    phase_s_ = 0.0f;
    if (phase != TransitionPhase::Loading) status_.current.clear();
}

void TransitionTracker::emit(TransitionEventKind kind) {
    if (events_.size() >= kMaxEvents) events_.erase(events_.begin());
    events_.push_back({.sequence = next_sequence_++, .transition_id = status_.id, .kind = kind,
                       .scene = status_.to_scene, .error = status_.error});
}

void TransitionTracker::raise_progress(f32 value) noexcept {
    status_.progress = (std::max)(status_.progress, std::clamp(value, 0.0f, 1.0f));
}

} // namespace yr::world_stream
