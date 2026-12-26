#pragma once
// Item 208: camera director core (pure; collision queries come in as callbacks).
//
// Priority stack: requests (explore 0 < scan 10 < dialogue 20 < cutscene 30 by default) are
// pushed / popped by id; the top request (highest priority, newest on ties) is the target shot. A
// change of target blends from the *current output pose* (an interrupted blend never pops).
// Character shots hang on a spring arm from a collision-free pivot (the head): a sphere cast pulls
// the arm in immediately on a hit, the arm grows back with a speed limit, and a final overlap
// check bisects toward the pivot if the near sphere still touches geometry. A blend whose
// straight path is blocked becomes a cut (counted separately from pops).
//
// Comparison: CameraFsm, a state machine + blend tree (crossfade between the live poses of the
// previous and the new state; an interruption restarts the crossfade from the previous
// destination state, and the latest request always wins).
#include "yunreal/camera/inertialization.hpp"
#include "yunreal/core/types.hpp"

#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace yr::narrative {

enum class ShotKind : u8 { Explore = 0, Scan, Dialogue, Cutscene };

struct CameraPose {
    Vec3 position{0.0f};
    f32 yaw_deg = 0.0f;                   ///< engine convention: forward = (-sin yaw, 0, -cos yaw)
    f32 pitch_deg = 0.0f;                 ///< + looks up
    f32 fov_deg = 60.0f;
};

struct DirectorConfig {
    f32 pivot_height = 1.55f;             ///< head height above the target feet
    f32 explore_arm = 3.0f;
    f32 explore_shoulder = 0.45f;
    f32 explore_pitch_deg = -14.0f;
    f32 explore_fov = 62.0f;
    f32 scan_arm = 1.4f;
    f32 scan_shoulder = 0.55f;
    f32 scan_fov = 46.0f;
    f32 dialogue_back = 1.3f;             ///< over-the-shoulder distance behind the speaker head
    f32 dialogue_side = 0.75f;
    f32 dialogue_fov = 40.0f;
    f32 probe_radius = 0.2f;              ///< spring arm sphere (0 = ray cast, comparison)
    f32 near_radius = 0.12f;              ///< near-plane sphere that must stay clear of geometry
    bool overlap_fix = true;              ///< bisect toward the pivot when the near sphere overlaps
    f32 min_arm = 0.15f;
    f32 arm_extend_mps = 2.5f;
    /// Anticipation: a wider "soft" sphere pulls the arm in gradually (arm_pull_mps) before the hard
    /// probe hits, so walls approaching the arm do not snap it. 0 = off (hard probe only, comparison).
    /// Soft hits closer than the soft radius itself (the pivot already near a wall) are ignored.
    f32 soft_probe_radius = 0.45f;
    f32 arm_pull_mps = 4.0f;
    /// Explore / scan follow the target's facing at most this fast (camera lag); 0 = rigid follow.
    f32 follow_yaw_dps = 90.0f;
    /// Player look (director_look): smoothing time constants while turning / while going back to
    /// the automatic framing, and the pitch range.
    f32 look_smooth_s = 0.03f;
    f32 recenter_smooth_s = 0.18f;
    f32 look_pitch_min_deg = -60.0f;
    f32 look_pitch_max_deg = 45.0f;
    f32 blend_s = 0.6f;
    /// Phase K: a change of shot carries the camera's velocity and acceleration over (quintic offset that
    /// decays in blend_s) instead of cross-fading from the frozen last pose.
    bool inertialize = false;
    f32 pop_step_m = 0.25f;               ///< per-frame position change counted as a pop
    f32 pop_step_deg = 12.0f;             ///< per-frame angle change counted as a pop
};

struct DirectorInputs {
    Vec3 target_feet{0.0f};
    f32 target_yaw_deg = 0.0f;
    bool has_partner = false;
    Vec3 partner_head{0.0f};
    bool has_focus = false;
    Vec3 focus{0.0f};                     ///< scan focus point
    f32 dt = 1.0f / 60.0f;
    /// Phase K: replaces the explore pose (side view, dolly). Not on the spring arm: the rail is authored.
    std::optional<CameraPose> explore_pose;
};

struct CollisionQuery {
    /// Distance along `dir` (unit) to the first hit of a sphere of `radius` swept from `origin`,
    /// nullopt = clear up to max_dist. radius 0 = ray.
    std::function<std::optional<f32>(const Vec3& origin, const Vec3& dir, f32 radius, f32 max_dist)> cast;
    /// True if a sphere at `center` touches geometry.
    std::function<bool(const Vec3& center, f32 radius)> overlap;
};

struct CameraRequest {
    u32 id = 0;
    ShotKind kind = ShotKind::Explore;
    i32 priority = 0;
    CameraPose authored{};                ///< cutscene pose
    u64 order = 0;
};

struct DirectorStats {
    u64 frames = 0;
    u64 penetration_frames = 0;           ///< near sphere still overlapping after the solve
    u64 arm_hits = 0;                     ///< frames where the arm was pulled in
    u64 occluded_frames = 0;              ///< pivot not visible from the camera (ray)
    u64 transitions = 0;
    u64 cuts = 0;
    u64 pops = 0;                         ///< frame steps above pop_step_m / pop_step_deg, excluding cuts
    f32 max_step_m = 0.0f;
    f32 max_step_deg = 0.0f;
    f64 cpu_ms_last = 0.0;
    f64 cpu_ms_max = 0.0;
};

struct DirectorState {
    std::vector<CameraRequest> stack;
    u32 next_id = 1;
    u64 next_order = 1;
    u32 active_id = 0;
    bool initialized = false;
    CameraPose current{};
    CameraPose blend_from{};
    f32 blend_t = 0.0f;
    f32 blend_len = 0.0f;
    f32 arm = 0.0f;                       ///< current spring arm length
    i32 dialogue_side = 0;                ///< +1 / -1 kept while the dialogue lasts (180 degree rule)
    f32 follow_yaw = 0.0f;                ///< lagged target yaw of explore / scan shots
    bool follow_init = false;
    /// Player look: while on, explore / scan orbit by look_yaw / look_pitch instead of the facing.
    bool free_look = false;
    f32 look_yaw = 0.0f;                  ///< target (degrees); follow_yaw is the smoothed value
    f32 look_pitch = 0.0f;
    f32 pitch_offset = 0.0f;              ///< smoothed pitch minus the authored shot pitch
    bool look_moved = false;              ///< input since the last update (such steps are not pops)
    bool cut_this_frame = false;
    bool explore_override = false;        ///< explore_pose was set in the last frame
    f64 clock = 0.0;                      ///< time of the histories below (inertialize only)
    camera::PoseHistory shown;
    camera::History<DirectorInputs> inputs;
    camera::Inertializer inertia;
    DirectorStats stats{};
};

[[nodiscard]] i32 default_priority(ShotKind k) noexcept;
[[nodiscard]] std::string_view shot_kind_name(ShotKind k) noexcept;
[[nodiscard]] std::optional<ShotKind> parse_shot_kind(std::string_view s) noexcept;
[[nodiscard]] Vec3 pose_forward(const CameraPose& p) noexcept;
[[nodiscard]] CameraPose look_from_to(const Vec3& from, const Vec3& to, f32 fov_deg) noexcept;

u32 director_push(DirectorState& st, ShotKind kind, i32 priority, const CameraPose& authored = {});
bool director_pop(DirectorState& st, u32 id);
/// Turns the explore / scan camera by the player's input. False (state unchanged) while a dialogue
/// or cutscene shot is on top, or for a non-finite input.
bool director_look(DirectorState& st, const DirectorConfig& c, f32 yaw_delta_deg, f32 pitch_delta_deg);
/// Hands the camera back to the automatic follow (smoothly).
void director_recenter(DirectorState& st) noexcept;
[[nodiscard]] const CameraRequest* director_top(const DirectorState& st) noexcept;
/// The ideal (unconstrained) pose of a shot for the current inputs.
[[nodiscard]] CameraPose shot_pose(const DirectorState& st, const DirectorConfig& c, const DirectorInputs& in,
                                   const CameraRequest& r);
/// Spring arm: moves `desired` toward `pivot` until the probe sphere and the near sphere are clear.
/// Updates st.arm (snap in, extend with a speed limit). Returns the constrained position.
[[nodiscard]] Vec3 solve_spring_arm(DirectorState& st, const DirectorConfig& c, const CollisionQuery& q,
                                    const Vec3& pivot, const Vec3& desired, f32 dt, bool snap);
CameraPose director_update(DirectorState& st, const DirectorConfig& c, const DirectorInputs& in,
                           const CollisionQuery& q);

/// Comparison FSM + blend tree.
struct CameraFsm {
    ShotKind state = ShotKind::Explore;
    ShotKind previous = ShotKind::Explore;
    CameraPose authored{};
    f32 blend_t = 1.0f;
    bool initialized = false;
    CameraPose current{};
    DirectorState helper{};               ///< spring arm memory and stats
};

void fsm_request(CameraFsm& fsm, ShotKind kind, const CameraPose& authored = {});
CameraPose fsm_update(CameraFsm& fsm, const DirectorConfig& c, const DirectorInputs& in, const CollisionQuery& q);

/// Shared metric: per-frame step between two output poses (adds pops / max steps to stats).
void record_step(DirectorStats& stats, const DirectorConfig& c, const CameraPose& prev, const CameraPose& next,
                 bool cut, bool player_look = false);

} // namespace yr::narrative
