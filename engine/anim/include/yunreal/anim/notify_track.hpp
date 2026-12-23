#pragma once

// Phase G3-a (engine/anim): Rising/falling edge notifies via ozz TrackTriggeringJob and continuous
// track state sampling via ozz FloatTrackSamplingJob. Guarantees zero missed notifies across any dt.

#include "yunreal/anim/anim_asset.hpp"
#include "yunreal/anim/anim_types.hpp"

#include <string_view>
#include <vector>

namespace yr::anim {

/// Evaluates all notify tracks on `clip_index` across the ratio interval `[from_ratio, to_ratio]`
/// (supports wrapping / multi-loop intervals where `|to_ratio - from_ratio| > 1.0` and reverse
/// playback where `to_ratio < from_ratio`) via ozz::animation::TrackTriggeringJob.
/// Appends detected rising/falling edge events into `out_events` sorted by progression along the step.
void collect_notify_edges(const AnimLibrary& library,
                          u32 clip_index,
                          f32 from_ratio,
                          f32 to_ratio,
                          u64& io_serial,
                          std::vector<AnimNotifyEvent>& out_events);

/// Samples a named notify track on `clip_index` at `ratio` via ozz::animation::FloatTrackSamplingJob.
[[nodiscard]] f32 sample_notify_track_value(const AnimLibrary& library,
                                            u32 clip_index,
                                            std::string_view notify_name,
                                            f32 ratio) noexcept;

/// Returns true if any notify track of `category` on `clip_index` is above its threshold at `ratio`
/// (sampled via ozz::animation::FloatTrackSamplingJob).
[[nodiscard]] bool is_notify_category_active(const AnimLibrary& library,
                                             u32 clip_index,
                                             NotifyCategory category,
                                             f32 ratio) noexcept;

} // namespace yr::anim
