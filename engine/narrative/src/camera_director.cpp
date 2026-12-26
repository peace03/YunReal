// Item 208: priority-stack camera director, spring arm and the FSM comparison (camera_director.hpp).
#include "yunreal/narrative/camera_director.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace yr::narrative {

namespace {

constexpr f32 kDeg = 57.29577951308232f;
const Vec3 kUp{0.0f, 1.0f, 0.0f};

f32 wrap_deg(f32 a) noexcept {
    a = std::fmod(a + 180.0f, 360.0f);
    if (a < 0.0f) a += 360.0f;
    return a - 180.0f;
}

Vec3 yaw_forward(f32 yaw_deg) noexcept {
    const f32 y = yaw_deg / kDeg;
    return {-std::sin(y), 0.0f, -std::cos(y)};
}

CameraPose blend_pose(const CameraPose& a, const CameraPose& b, f32 w) noexcept {
    CameraPose p;
    p.position = a.position + (b.position - a.position) * w;
    p.yaw_deg = wrap_deg(a.yaw_deg + wrap_deg(b.yaw_deg - a.yaw_deg) * w);
    p.pitch_deg = a.pitch_deg + (b.pitch_deg - a.pitch_deg) * w;
    p.fov_deg = a.fov_deg + (b.fov_deg - a.fov_deg) * w;
    return p;
}

f32 smooth(f32 t) noexcept {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

bool finite3(const Vec3& v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

Vec3 pivot_of(const DirectorConfig& c, const DirectorInputs& in) noexcept {
    return in.target_feet + Vec3(0.0f, c.pivot_height, 0.0f);
}

/// Shots on the spring arm. A cutscene and an authored explore rail stand where they are told to.
bool on_arm(ShotKind k, const DirectorInputs& in) noexcept {
    return k != ShotKind::Cutscene && !(k == ShotKind::Explore && in.explore_pose);
}

camera::Pose to_pose(const CameraPose& p) noexcept {
    return {.position = p.position, .yaw_deg = p.yaw_deg, .pitch_deg = p.pitch_deg, .roll_deg = 0.0f, .fov_deg = p.fov_deg};
}

CameraPose from_pose(const camera::Pose& p) noexcept {
    return {.position = p.position, .yaw_deg = p.yaw_deg, .pitch_deg = p.pitch_deg, .fov_deg = p.fov_deg};
}

constexpr f64 kHistoryGapS = 1.0 / 61.0; ///< one step of the 60 Hz world

// Look-at keeps the shot direction while the spring arm shortens (the pivot stays framed).
CameraPose constrain(DirectorState& st, const DirectorConfig& c, const CollisionQuery& q, const DirectorInputs& in,
                     ShotKind kind, CameraPose pose, bool snap) {
    if (on_arm(kind, in)) {
        pose.position = solve_spring_arm(st, c, q, pivot_of(c, in), pose.position, in.dt, snap);
    }
    return pose;
}

void finish_frame(DirectorState& st, const DirectorConfig& c, const DirectorInputs& in, const CollisionQuery& q,
                  ShotKind kind, const CameraPose& out) {
    if (q.overlap && q.overlap(out.position, c.near_radius)) ++st.stats.penetration_frames;
    if (on_arm(kind, in) && q.cast) {
        const Vec3 pivot = pivot_of(c, in);
        const Vec3 d = pivot - out.position;
        const f32 len = glm::length(d);
        if (len > 0.1f) {
            if (auto h = q.cast(out.position, d / len, 0.0f, len - 0.05f); h) ++st.stats.occluded_frames;
        }
    }
    if (st.initialized) record_step(st.stats, c, st.current, out, st.cut_this_frame, st.look_moved);
    st.look_moved = false;
    ++st.stats.frames;
    st.current = out;
    st.cut_this_frame = false;
}

} // namespace

i32 default_priority(ShotKind k) noexcept {
    switch (k) {
    case ShotKind::Explore: return 0;
    case ShotKind::Scan: return 10;
    case ShotKind::Dialogue: return 20;
    case ShotKind::Cutscene: return 30;
    }
    return 0;
}

std::string_view shot_kind_name(ShotKind k) noexcept {
    switch (k) {
    case ShotKind::Explore: return "explore";
    case ShotKind::Scan: return "scan";
    case ShotKind::Dialogue: return "dialogue";
    case ShotKind::Cutscene: return "cutscene";
    }
    return "explore";
}

std::optional<ShotKind> parse_shot_kind(std::string_view s) noexcept {
    if (s == "explore") return ShotKind::Explore;
    if (s == "scan") return ShotKind::Scan;
    if (s == "dialogue") return ShotKind::Dialogue;
    if (s == "cutscene") return ShotKind::Cutscene;
    return std::nullopt;
}

Vec3 pose_forward(const CameraPose& p) noexcept {
    const f32 y = p.yaw_deg / kDeg;
    const f32 x = p.pitch_deg / kDeg;
    return {-std::sin(y) * std::cos(x), std::sin(x), -std::cos(y) * std::cos(x)};
}

CameraPose look_from_to(const Vec3& from, const Vec3& to, f32 fov_deg) noexcept {
    CameraPose p;
    p.position = from;
    p.fov_deg = fov_deg;
    const Vec3 d = to - from;
    const f32 len = glm::length(d);
    if (!(len > 1e-5f)) return p;
    const Vec3 n = d / len;
    p.yaw_deg = std::atan2(-n.x, -n.z) * kDeg;
    p.pitch_deg = std::asin(std::clamp(n.y, -1.0f, 1.0f)) * kDeg;
    return p;
}

u32 director_push(DirectorState& st, ShotKind kind, i32 priority, const CameraPose& authored) {
    const u32 id = st.next_id++;
    st.stack.push_back({.id = id, .kind = kind, .priority = priority, .authored = authored, .order = st.next_order++});
    return id;
}

bool director_pop(DirectorState& st, u32 id) {
    const auto it = std::ranges::find_if(st.stack, [id](const CameraRequest& r) { return r.id == id; });
    if (it == st.stack.end()) return false;
    st.stack.erase(it);
    return true;
}

bool director_look(DirectorState& st, const DirectorConfig& c, f32 yaw_delta_deg, f32 pitch_delta_deg) {
    if (!std::isfinite(yaw_delta_deg) || !std::isfinite(pitch_delta_deg)) return false;
    const CameraRequest* top = director_top(st);
    if (top != nullptr && (top->kind == ShotKind::Dialogue || top->kind == ShotKind::Cutscene)) return false;
    if (!st.free_look) { // take over from where the automatic camera stands
        st.free_look = true;
        st.look_yaw = st.follow_yaw;
        st.look_pitch = c.explore_pitch_deg + st.pitch_offset;
    }
    st.look_yaw = wrap_deg(st.look_yaw + yaw_delta_deg);
    st.look_pitch = std::clamp(st.look_pitch + pitch_delta_deg, c.look_pitch_min_deg, c.look_pitch_max_deg);
    st.look_moved = true;
    return true;
}

void director_recenter(DirectorState& st) noexcept { st.free_look = false; }

const CameraRequest* director_top(const DirectorState& st) noexcept {
    const CameraRequest* best = nullptr;
    for (const CameraRequest& r : st.stack) {
        if (best == nullptr || r.priority > best->priority || (r.priority == best->priority && r.order > best->order)) {
            best = &r;
        }
    }
    return best;
}

CameraPose shot_pose(const DirectorState& st, const DirectorConfig& c, const DirectorInputs& in,
                     const CameraRequest& r) {
    const Vec3 pivot = pivot_of(c, in);
    const Vec3 fwd = yaw_forward(in.target_yaw_deg);
    const Vec3 right{-fwd.z, 0.0f, fwd.x};
    switch (r.kind) {
    case ShotKind::Cutscene: return r.authored;
    case ShotKind::Dialogue:
        if (in.has_partner) {
            Vec3 ab = in.partner_head - pivot;
            ab.y = 0.0f;
            const f32 len = glm::length(ab);
            const Vec3 dir = len > 1e-3f ? ab / len : fwd;
            const Vec3 side{-dir.z, 0.0f, dir.x};
            const f32 s = st.dialogue_side < 0 ? -1.0f : 1.0f;
            const Vec3 pos = pivot - dir * c.dialogue_back + side * (s * c.dialogue_side) + kUp * 0.05f;
            return look_from_to(pos, in.partner_head - kUp * 0.08f, c.dialogue_fov);
        }
        [[fallthrough]];
    case ShotKind::Explore: {
        if (r.kind == ShotKind::Explore && in.explore_pose) return *in.explore_pose;
        const f32 pitch_deg = c.explore_pitch_deg + st.pitch_offset;
        const f32 p = pitch_deg / kDeg;
        const Vec3 d = fwd * std::cos(p) + kUp * std::sin(p);
        CameraPose pose;
        pose.position = pivot - d * c.explore_arm + right * c.explore_shoulder;
        pose.yaw_deg = wrap_deg(in.target_yaw_deg);
        pose.pitch_deg = pitch_deg;
        pose.fov_deg = c.explore_fov;
        return pose;
    }
    case ShotKind::Scan: {
        // Over the shoulder toward the focus (else along the facing): the clue stays in front.
        Vec3 dir = fwd;
        if (in.has_focus) {
            Vec3 d = in.focus - pivot;
            d.y = 0.0f;
            if (glm::length(d) > 1e-3f) dir = glm::normalize(d);
        }
        const Vec3 side{-dir.z, 0.0f, dir.x};
        const Vec3 pos = pivot - dir * c.scan_arm + side * c.scan_shoulder + kUp * 0.1f;
        CameraPose pose = in.has_focus ? look_from_to(pos, in.focus, c.scan_fov)
                                       : look_from_to(pos, pivot + dir * 2.0f - kUp * 0.4f, c.scan_fov);
        pose.pitch_deg += st.pitch_offset;
        return pose;
    }
    }
    return r.authored;
}

Vec3 solve_spring_arm(DirectorState& st, const DirectorConfig& c, const CollisionQuery& q, const Vec3& pivot,
                      const Vec3& desired, f32 dt, bool snap) {
    const Vec3 v = desired - pivot;
    const f32 dist = glm::length(v);
    if (!(dist > 1e-4f) || !finite3(desired)) {
        st.arm = 0.0f;
        return pivot;
    }
    const Vec3 dir = v / dist;
    f32 allowed = dist;
    if (q.cast) {
        if (auto h = q.cast(pivot, dir, c.probe_radius, dist); h && *h < dist) {
            allowed = std::max(*h, std::min(c.min_arm, dist));
            ++st.stats.arm_hits;
        }
    }
    f32 soft = allowed;
    if (q.cast && c.soft_probe_radius > c.probe_radius) {
        if (auto h = q.cast(pivot, dir, c.soft_probe_radius, dist); h && *h < allowed && *h > c.soft_probe_radius) {
            soft = *h;
        }
    }
    const f32 step = std::max(dt, 0.0f);
    if (snap) {
        st.arm = soft;
    } else if (allowed < st.arm) {
        st.arm = allowed;                                          // hard contact: must snap
    } else if (soft < st.arm) {
        st.arm = std::max(soft, st.arm - c.arm_pull_mps * step);   // anticipated: pull in smoothly
    } else {
        st.arm = std::min(soft, st.arm + c.arm_extend_mps * step);
    }
    Vec3 pos = pivot + dir * st.arm;
    if (c.overlap_fix && q.overlap && q.overlap(pos, c.near_radius)) {
        f32 lo = 0.0f;
        f32 hi = st.arm;
        for (int i = 0; i < 12; ++i) {
            const f32 mid = 0.5f * (lo + hi);
            if (q.overlap(pivot + dir * mid, c.near_radius)) {
                hi = mid;
            } else {
                lo = mid;
            }
        }
        st.arm = lo;
        pos = pivot + dir * lo;
    }
    return pos;
}

namespace {

// Lagged facing for explore / scan: rate-limited toward the target yaw (rigid when the rate is 0).
DirectorInputs lagged(DirectorState& st, const DirectorConfig& c, const DirectorInputs& in) {
    DirectorInputs out = in;
    const auto ease = [&](f32 tau) { return tau > 0.0f ? 1.0f - std::exp(-std::max(in.dt, 0.0f) / tau) : 1.0f; };
    if (st.free_look) {
        const f32 w = ease(c.look_smooth_s);
        st.follow_yaw = wrap_deg(st.follow_yaw + wrap_deg(st.look_yaw - st.follow_yaw) * w);
        st.pitch_offset += (st.look_pitch - c.explore_pitch_deg - st.pitch_offset) * w;
        st.follow_init = true;
        out.target_yaw_deg = st.follow_yaw;
        return out;
    }
    if (st.pitch_offset != 0.0f) {
        st.pitch_offset -= st.pitch_offset * ease(c.recenter_smooth_s);
        if (std::abs(st.pitch_offset) < 0.01f) st.pitch_offset = 0.0f;
    }
    if (!st.follow_init || !(c.follow_yaw_dps > 0.0f) || !std::isfinite(in.target_yaw_deg)) {
        st.follow_yaw = wrap_deg(std::isfinite(in.target_yaw_deg) ? in.target_yaw_deg : 0.0f);
        st.follow_init = true;
    } else {
        const f32 d = wrap_deg(in.target_yaw_deg - st.follow_yaw);
        const f32 lim = c.follow_yaw_dps * std::max(in.dt, 0.0f);
        st.follow_yaw = wrap_deg(st.follow_yaw + std::clamp(d, -lim, lim));
    }
    out.target_yaw_deg = st.follow_yaw;
    return out;
}

} // namespace

CameraPose director_update(DirectorState& st, const DirectorConfig& c, const DirectorInputs& raw_in,
                           const CollisionQuery& q) {
    const auto t0 = std::chrono::steady_clock::now();
    const DirectorInputs in = lagged(st, c, raw_in);
    const CameraRequest implicit{.id = 0, .kind = ShotKind::Explore, .priority = default_priority(ShotKind::Explore)};
    const CameraRequest* top_ptr = director_top(st);
    const CameraRequest top = top_ptr != nullptr ? *top_ptr : implicit;
    const Vec3 pivot = pivot_of(c, in);
    if (top.kind == ShotKind::Dialogue && in.has_partner && (top.id != st.active_id || st.dialogue_side == 0)) {
        Vec3 ab = in.partner_head - pivot;
        ab.y = 0.0f;
        const Vec3 side{-ab.z, 0.0f, ab.x};
        const Vec3 from = st.initialized ? st.current.position : pivot + side;
        st.dialogue_side = glm::dot(from - pivot, side) < 0.0f ? -1 : 1;
    }
    CameraPose out;
    if (!st.initialized) {
        out = constrain(st, c, q, in, top.kind, shot_pose(st, c, in, top), true);
        st.active_id = top.id;
        st.blend_len = 0.0f;
    } else {
        const bool rail = in.explore_pose.has_value();
        if (top.id != st.active_id || (top.kind == ShotKind::Explore && rail != st.explore_override)) {
            st.active_id = top.id;
            st.blend_from = st.current;
            st.blend_t = 0.0f;
            st.blend_len = c.blend_s;
            ++st.stats.transitions;
            const CameraPose ideal = shot_pose(st, c, in, top);
            const Vec3 d = ideal.position - st.current.position;
            const f32 len = glm::length(d);
            if (q.cast && len > 1e-3f && q.cast(st.current.position, d / len, c.probe_radius, len).has_value()) {
                st.blend_len = 0.0f; // blocked path: cut instead of sweeping through geometry
                st.cut_this_frame = true;
            }
            st.inertia.cancel();
            if (c.inertialize && !st.cut_this_frame) {
                camera::PoseHistory to; // where the new shot was in the last frames
                for (u32 i = st.inputs.size(); i-- > 0;) {
                    DirectorInputs then = st.inputs[i];
                    if (then.explore_pose.has_value() != rail) then.explore_pose = in.explore_pose; // framing just changed
                    to.push(st.inputs.time(i), to_pose(shot_pose(st, c, then, top)));
                }
                st.inertia.start(st.shown, to, st.blend_len, kHistoryGapS);
            }
        }
        const CameraPose ideal = shot_pose(st, c, in, top);
        const f32 w = st.blend_len > 0.0f ? smooth(st.blend_t / st.blend_len) : 1.0f;
        // The first frame of a transition re-seeds the arm at the current distance (the previous
        // shot may have had another arm, or none for a cutscene): no jump toward the old length.
        const bool reseed = st.cut_this_frame || st.blend_t == 0.0f;
        st.blend_t += std::max(in.dt, 0.0f);
        st.inertia.advance(in.dt);
        if (c.inertialize && (st.inertia.active() || w < 1.0f)) {
            // The arm follows without its speed limit: the offset already moves smoothly.
            out = constrain(st, c, q, in, top.kind, from_pose(st.inertia.apply(to_pose(ideal))), true);
        } else {
            out = constrain(st, c, q, in, top.kind, w >= 1.0f ? ideal : blend_pose(st.blend_from, ideal, w), reseed);
        }
    }
    finish_frame(st, c, in, q, top.kind, out);
    st.initialized = true;
    st.explore_override = in.explore_pose.has_value();
    if (c.inertialize) {
        st.clock += std::max(in.dt, 0.0f);
        st.shown.push(st.clock, to_pose(out));
        st.inputs.push(st.clock, in);
    }
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    st.stats.cpu_ms_last = ms;
    st.stats.cpu_ms_max = std::max(st.stats.cpu_ms_max, ms);
    return out;
}

void fsm_request(CameraFsm& fsm, ShotKind kind, const CameraPose& authored) {
    if (kind == ShotKind::Cutscene) fsm.authored = authored;
    if (kind == fsm.state) return;
    fsm.previous = fsm.state;
    fsm.state = kind;
    fsm.blend_t = 0.0f;
    ++fsm.helper.stats.transitions;
}

CameraPose fsm_update(CameraFsm& fsm, const DirectorConfig& c, const DirectorInputs& raw_in, const CollisionQuery& q) {
    DirectorState& st = fsm.helper;
    const DirectorInputs in = lagged(st, c, raw_in);
    if (in.has_partner && st.dialogue_side == 0) st.dialogue_side = 1;
    const CameraRequest src{.kind = fsm.previous, .authored = fsm.authored};
    const CameraRequest dst{.kind = fsm.state, .authored = fsm.authored};
    const f32 w = c.blend_s > 0.0f ? smooth(fsm.blend_t / c.blend_s) : 1.0f;
    fsm.blend_t += std::max(in.dt, 0.0f);
    const CameraPose mixed = blend_pose(shot_pose(st, c, in, src), shot_pose(st, c, in, dst), w);
    // The blend tree only collides character shots; a cutscene endpoint is trusted.
    const CameraPose out = constrain(st, c, q, in, fsm.state, mixed, !fsm.initialized);
    st.initialized = fsm.initialized;
    finish_frame(st, c, in, q, fsm.state, out);
    fsm.initialized = true;
    fsm.current = out;
    return out;
}

void record_step(DirectorStats& stats, const DirectorConfig& c, const CameraPose& prev, const CameraPose& next,
                 bool cut, bool player_look) {
    if (player_look) return; // the player turned it: neither a pop nor a director step
    if (cut) {
        ++stats.cuts;
        return;
    }
    const f32 dm = glm::length(next.position - prev.position);
    const f32 da = std::max(std::abs(wrap_deg(next.yaw_deg - prev.yaw_deg)), std::abs(next.pitch_deg - prev.pitch_deg));
    stats.max_step_m = std::max(stats.max_step_m, dm);
    stats.max_step_deg = std::max(stats.max_step_deg, da);
    if (dm > c.pop_step_m || da > c.pop_step_deg) ++stats.pops;
}

} // namespace yr::narrative
