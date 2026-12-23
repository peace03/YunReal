// Item 239 (Phase G2-c): see trigger_volume.hpp.
#include "yunreal/sequencer/trigger_volume.hpp"

#include <algorithm>
#include <cmath>

namespace yr::sequencer {

namespace {

[[nodiscard]] bool finite3(const Vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

/// Squared distance of a point (box space) to the box, and its derivative along `d`.
[[nodiscard]] f32 box_dist2(const Vec3& p, const Vec3& half, const Vec3& d, f32& slope) {
    f32 sum = 0.0f;
    slope = 0.0f;
    for (glm::length_t i = 0; i < 3; ++i) {
        const f32 out = p[i] > half[i] ? p[i] - half[i] : p[i] < -half[i] ? p[i] + half[i] : 0.0f;
        sum += out * out;
        slope += 2.0f * out * d[i];
    }
    return sum;
}

/// The distance is convex along the segment, so its slope changes sign once: bisect it.
[[nodiscard]] f32 segment_box_dist2(const Vec3& a, const Vec3& b, const Vec3& half) {
    const Vec3 d = b - a;
    f32 slope = 0.0f;
    const f32 at_a = box_dist2(a, half, d, slope);
    if (at_a <= 0.0f || slope >= 0.0f) return at_a;
    const f32 at_b = box_dist2(b, half, d, slope);
    if (at_b <= 0.0f || slope <= 0.0f) return at_b;
    f32 lo = 0.0f;
    f32 hi = 1.0f;
    f32 best = std::min(at_a, at_b);
    for (int i = 0; i < 24 && best > 0.0f; ++i) {
        const f32 mid = 0.5f * (lo + hi);
        best = std::min(best, box_dist2(a + d * mid, half, d, slope));
        (slope < 0.0f ? lo : hi) = mid;
    }
    return best;
}

[[nodiscard]] bool has_any(const std::vector<std::string>& wanted, const std::vector<std::string>& tags) {
    return std::ranges::any_of(wanted, [&](const std::string& t) { return std::ranges::find(tags, t) != tags.end(); });
}

} // namespace

const char* trigger_event_name(TriggerEventKind k) noexcept {
    static constexpr const char* kNames[] = {"enter", "stay", "exit"};
    return kNames[static_cast<u32>(k)];
}

const char* exit_reason_name(ExitReason r) noexcept {
    static constexpr const char* kNames[] = {"",         "left",           "filter",           "teleport",
                                             "actor_destroyed", "volume_destroyed", "volume_disabled", "cleared"};
    return kNames[static_cast<u32>(r)];
}

bool passes_filter(const TriggerVolumeDesc& v, const TriggerActorDesc& a) noexcept {
    return (v.mask & a.layer) != 0u && (v.require_tags.empty() || has_any(v.require_tags, a.tags)) &&
           !has_any(v.exclude_tags, a.tags);
}

bool overlaps(const TriggerVolumeDesc& v, const TriggerActorDesc& a) noexcept {
    if (!finite3(v.center) || !finite3(a.feet) || !std::isfinite(a.radius) || !std::isfinite(a.height)) return false;
    const f32 r = std::max(a.radius, 0.0f);
    // Segment between the two cap centres.
    const Vec3 lo = a.feet + Vec3(0.0f, r, 0.0f);
    const Vec3 hi = a.feet + Vec3(0.0f, std::max(a.height - r, r), 0.0f);
    if (v.shape == TriggerShape::Sphere) {
        const f32 y = std::clamp(v.center.y, lo.y, hi.y);
        const Vec3 d = v.center - Vec3(lo.x, y, lo.z);
        const f32 reach = v.radius + r;
        return v.radius > 0.0f && glm::dot(d, d) <= reach * reach;
    }
    if (!(v.half_extents.x > 0.0f && v.half_extents.y > 0.0f && v.half_extents.z > 0.0f)) return false;
    const Quat inv = glm::conjugate(v.rotation);
    return segment_box_dist2(inv * (lo - v.center), inv * (hi - v.center), v.half_extents) <= r * r;
}

void TriggerWorld::close(const Key& key, const Pair& pair, ExitReason reason) {
    if (!pair.active) return;
    events_.push_back({.kind = TriggerEventKind::Exit, .reason = reason, .volume = key.first, .actor = key.second,
                       .time_s = clock_, .inside_s = static_cast<f32>(clock_ - pair.since_s)});
    ++stats_.exits;
}

std::span<const TriggerEvent> TriggerWorld::update(std::span<const TriggerVolumeDesc> volumes,
                                                   std::span<const TriggerActorDesc> actors, f32 dt) {
    events_.clear();
    clock_ += std::isfinite(dt) ? std::max(dt, 0.0f) : 0.0f;
    stats_.volumes = static_cast<u32>(volumes.size());
    stats_.actors = static_cast<u32>(actors.size());
    stats_.pairs_tested = 0;

    std::map<u64, const TriggerVolumeDesc*> vol;
    std::map<u64, const TriggerActorDesc*> act;
    for (const TriggerVolumeDesc& v : volumes) vol.emplace(v.id, &v);
    std::map<u64, bool> jumped;
    for (const TriggerActorDesc& a : actors) {
        if (!act.emplace(a.id, &a).second) continue;
        const auto last = last_feet_.find(a.id);
        const bool far = last != last_feet_.end() && a.teleport_distance_m > 0.0f && finite3(a.feet) &&
                         glm::length(a.feet - last->second) > a.teleport_distance_m;
        jumped[a.id] = a.teleported || far;
        if (finite3(a.feet)) last_feet_[a.id] = a.feet;
    }
    std::erase_if(last_feet_, [&](const auto& kv) { return !act.contains(kv.first); });
    std::erase_if(volumes_, [&](const auto& kv) { return !vol.contains(kv.first); });

    // Previous set: close what is gone.
    for (auto it = pairs_.begin(); it != pairs_.end();) {
        const auto v = vol.find(it->first.first);
        const auto a = act.find(it->first.second);
        ExitReason reason = ExitReason::None;
        if (v == vol.end()) reason = ExitReason::VolumeDestroyed;
        else if (a == act.end()) reason = ExitReason::ActorDestroyed;
        else if (!v->second->enabled) reason = ExitReason::VolumeDisabled;
        else if (jumped[it->first.second]) reason = ExitReason::Teleport;
        else if (!passes_filter(*v->second, *a->second)) reason = ExitReason::Filter;
        else if (++stats_.pairs_tested; !overlaps(*v->second, *a->second)) reason = ExitReason::Left;
        if (reason == ExitReason::None) {
            if (it->second.active) {
                events_.push_back({.kind = TriggerEventKind::Stay, .volume = it->first.first, .actor = it->first.second,
                                   .time_s = clock_, .inside_s = static_cast<f32>(clock_ - it->second.since_s)});
            }
            ++it;
        } else {
            close(it->first, it->second, reason);
            it = pairs_.erase(it);
        }
    }
    // Current set: open what is new.
    for (const auto& [vid, v] : vol) {
        if (!v->enabled) continue;
        VolumeState& state = volumes_[vid];
        state.spent = state.spent || v->spent;
        for (const auto& [aid, a] : act) {
            if (pairs_.contains({vid, aid}) || !passes_filter(*v, *a)) continue;
            ++stats_.pairs_tested;
            if (!overlaps(*v, *a)) continue;
            const bool blocked = (v->one_shot && state.spent) || clock_ < state.ready_s;
            pairs_[{vid, aid}] = {.since_s = clock_, .active = !blocked};
            if (blocked) {
                ++stats_.suppressed;
                continue;
            }
            if (v->one_shot) state.spent = true;
            if (v->cooldown_s > 0.0f) state.ready_s = clock_ + v->cooldown_s;
            events_.push_back({.kind = TriggerEventKind::Enter, .volume = vid, .actor = aid, .time_s = clock_});
            ++stats_.enters;
        }
    }
    stats_.pairs_inside = static_cast<u32>(std::ranges::count_if(pairs_, [](const auto& kv) { return kv.second.active; }));
    // Exits of a volume come before its Enters: the volume was left before it was entered again.
    std::ranges::stable_sort(events_, [](const TriggerEvent& a, const TriggerEvent& b) {
        const auto rank = [](TriggerEventKind k) { return k == TriggerEventKind::Exit ? 0 : k == TriggerEventKind::Stay ? 1 : 2; };
        return a.volume != b.volume ? a.volume < b.volume : rank(a.kind) < rank(b.kind);
    });
    return events_;
}

std::span<const TriggerEvent> TriggerWorld::clear() {
    events_.clear();
    for (const auto& [key, pair] : pairs_) close(key, pair, ExitReason::Cleared);
    pairs_.clear();
    volumes_.clear();
    last_feet_.clear();
    stats_.pairs_inside = 0;
    return events_;
}

bool TriggerWorld::inside(u64 volume, u64 actor) const noexcept {
    const auto it = pairs_.find({volume, actor});
    return it != pairs_.end() && it->second.active;
}

bool TriggerWorld::spent(u64 volume) const noexcept {
    const auto it = volumes_.find(volume);
    return it != volumes_.end() && it->second.spent;
}

} // namespace yr::sequencer
