#include "yunreal/anim/notify_track.hpp"
#include "anim_internal.hpp"

#include <ozz/animation/runtime/track_sampling_job.h>
#include <ozz/animation/runtime/track_triggering_job.h>

#include <algorithm>
#include <cmath>

namespace yr::anim {

namespace oa = ozz::animation;

namespace {

[[nodiscard]] f32 wrap_unit(f32 r) noexcept {
    f32 f = r - std::floor(r);
    if (f < 0.0f) f += 1.0f;
    return f;
}

[[nodiscard]] f32 sample_track(const oa::FloatTrack& track, f32 ratio) noexcept {
    f32 value = 0.0f;
    oa::FloatTrackSamplingJob job;
    job.track = &track;
    job.ratio = std::clamp(wrap_unit(ratio), 0.0f, 1.0f);
    job.result = &value;
    if (!job.Run()) return 0.0f;
    return value;
}

} // namespace

void collect_notify_edges(const AnimLibrary& library,
                          u32 clip_index,
                          f32 from_ratio,
                          f32 to_ratio,
                          u64& io_serial,
                          std::vector<AnimNotifyEvent>& out_events) {
    const auto& lib = library.impl();
    if (clip_index >= lib.clips.size()) return;
    if (!std::isfinite(from_ratio) || !std::isfinite(to_ratio) || from_ratio == to_ratio) return;

    const BuiltClip& bc = lib.clips[clip_index];
    const f32 dur = bc.info.duration_sec;

    struct Pending {
        f32 sort_ratio = 0.0f;
        AnimNotifyEvent ev;
    };
    std::vector<Pending> batch;

    for (const BuiltNotifyTrack& nt : bc.notifies) {
        if (!nt.track) continue;

        oa::TrackTriggeringJob::Iterator it;
        oa::TrackTriggeringJob job;
        job.track = nt.track.get();
        job.from = from_ratio;
        job.to = to_ratio;
        job.threshold = nt.desc.threshold;
        job.iterator = &it;
        if (!job.Run()) continue;

        for (const auto end = job.end(); it != end; ++it) {
            const oa::TrackTriggeringJob::Edge edge = *it;
            const f32 wrapped = wrap_unit(edge.ratio);
            // Sample value right after crossing via FloatTrackSamplingJob for consistency check.
            const f32 probe_ratio = std::clamp(wrapped + (to_ratio >= from_ratio ? 1e-4f : -1e-4f), 0.0f, 1.0f);
            const f32 sampled = sample_track(*nt.track, probe_ratio);

            AnimNotifyEvent ev;
            ev.clip = bc.info.name;
            ev.name = nt.desc.name;
            ev.category = nt.desc.category;
            ev.edge = edge.rising ? NotifyEdge::Rising : NotifyEdge::Falling;
            ev.ratio = wrapped;
            ev.clip_time_sec = wrapped * dur;
            ev.track_value = sampled;
            ev.bone = nt.desc.bone;
            ev.payload = nt.desc.payload;
            batch.push_back({edge.ratio, std::move(ev)});
        }
    }

    const bool forward = to_ratio >= from_ratio;
    std::stable_sort(batch.begin(), batch.end(), [forward](const Pending& a, const Pending& b) {
        return forward ? (a.sort_ratio < b.sort_ratio) : (a.sort_ratio > b.sort_ratio);
    });

    for (Pending& p : batch) {
        p.ev.serial = ++io_serial;
        out_events.push_back(std::move(p.ev));
    }
}

f32 sample_notify_track_value(const AnimLibrary& library,
                              u32 clip_index,
                              std::string_view notify_name,
                              f32 ratio) noexcept {
    const auto& lib = library.impl();
    if (clip_index >= lib.clips.size() || !std::isfinite(ratio)) return 0.0f;
    for (const BuiltNotifyTrack& nt : lib.clips[clip_index].notifies) {
        if (nt.desc.name == notify_name && nt.track) {
            return sample_track(*nt.track, ratio);
        }
    }
    return 0.0f;
}

bool is_notify_category_active(const AnimLibrary& library,
                               u32 clip_index,
                               NotifyCategory category,
                               f32 ratio) noexcept {
    const auto& lib = library.impl();
    if (clip_index >= lib.clips.size() || !std::isfinite(ratio)) return false;
    for (const BuiltNotifyTrack& nt : lib.clips[clip_index].notifies) {
        if (nt.desc.category != category || !nt.track) continue;
        if (sample_track(*nt.track, ratio) > nt.desc.threshold) return true;
    }
    return false;
}

} // namespace yr::anim
