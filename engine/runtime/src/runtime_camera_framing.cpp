// Phase K: what the explore shot of a CameraDirector frames. Look-ahead and dead / soft zones move the
// followed point; the side view and the dolly replace the pose behind the target.
#include "runtime_narrative_state.hpp"

#include <algorithm>
#include <cmath>

namespace yr::runtime {

namespace {

constexpr f32 kDeg = 57.29577951308232f;

struct Axes {
    Vec3 forward, right, up;
};

[[nodiscard]] Axes axes_of(const narrative::CameraPose& p) {
    const Vec3 f = narrative::pose_forward(p);
    const Vec3 r = glm::normalize(glm::cross(f, std::abs(f.y) > 0.999f ? Vec3(1.0f, 0.0f, 0.0f) : Vec3(0.0f, 1.0f, 0.0f)));
    return {f, r, glm::cross(r, f)};
}

} // namespace

void EngineRuntime::Impl::NarrativeRuntime::Camera::frame_target(
    const ecs::CameraDirector& cd, const narrative::DirectorConfig& cfg, const narrative::CollisionQuery& cq,
    const ecs::Camera& lens, f32 aspect, narrative::DirectorInputs& in) {
    const Vec3 up(0.0f, 1.0f, 0.0f);
    const Vec3 pivot = in.target_feet + up * cfg.pivot_height;
    const f32 fov = std::clamp(cd.framing_fov_deg, 5.0f, 150.0f);
    const bool side = cd.framing == "side";
    bool rail = cd.framing == "dolly";
    if (rail && (cd.dolly_points != dolly_points || dolly.closed() != (cd.dolly_closed && cd.dolly_points.size() > 2))) {
        dolly_points = cd.dolly_points;
        std::vector<Vec3> pts;
        for (const auto& p : cd.dolly_points) pts.emplace_back(p[0], p[1], p[2]);
        const bool ok = std::ranges::all_of(pts, [](const Vec3& p) { return std::isfinite(p.x + p.y + p.z); });
        dolly = ok ? camera::DollyTrack(pts, cd.dolly_closed) : camera::DollyTrack{};
        dolly_s = -1.0f;
    }
    rail = rail && !dolly.empty();
    if (framing != cd.framing) { // another framing starts from the target, not from old offsets
        framing = cd.framing;
        zone.reset();
        lookahead.reset();
        dolly_s = -1.0f;
    }

    // Followed point.
    const narrative::CameraPose side_pose{.yaw_deg = cd.side_yaw_deg};
    const Axes view = axes_of(side || !stack.initialized ? side_pose : stack.current);
    Vec3 focus = pivot + lookahead.update(pivot, {.time_s = std::clamp(cd.lookahead_s, 0.0f, 3.0f),
                                                    .max_m = std::clamp(cd.lookahead_max_m, 0.0f, 50.0f)}, in.dt);
    if (cd.soft_zone[0] > 0.0f || cd.soft_zone[1] > 0.0f) {
        const f32 depth = side || rail ? std::max(glm::dot(pivot - stack.current.position, view.forward), 0.5f) : cfg.explore_arm;
        const f32 shown_fov = side || rail ? fov : cfg.explore_fov;
        const f32 half_y = lens.projection == "orthographic" ? 0.5f * lens.ortho_height_m
                                                             : (side ? cd.side_distance_m : depth) * std::tan(0.5f * shown_fov / kDeg);
        focus = zone.update(focus, view.right, view.up, {half_y * aspect, half_y},
                              {.dead = {cd.dead_zone[0], cd.dead_zone[1]}, .soft = {cd.soft_zone[0], cd.soft_zone[1]},
                               .lambda = cd.zone_damping}, in.dt);
    } else {
        zone.reset();
    }
    // The spring arm starts at the followed point: it must not lie behind a wall.
    if (const Vec3 d = focus - pivot; !side && !rail && cq.cast && glm::length(d) > 1.0e-3f) {
        const f32 len = glm::length(d);
        if (const auto hit = cq.cast(pivot, d / len, cfg.near_radius, len)) focus = pivot + d * (std::max(*hit - 0.02f, 0.0f) / len);
    }
    if (side) {
        in.explore_pose = narrative::CameraPose{.position = focus - view.forward * std::clamp(cd.side_distance_m, 0.2f, 500.0f),
                                                .yaw_deg = cd.side_yaw_deg, .pitch_deg = 0.0f, .fov_deg = fov};
    } else if (rail) {
        const f32 want = dolly.closest(focus, dolly_s);
        dolly_s = dolly_s < 0.0f ? want
                                     : dolly.normalize(dolly_s + dolly.delta(dolly_s, want) * camera::damp_alpha(cd.dolly_damping, in.dt));
        in.explore_pose = narrative::look_from_to(dolly.position(dolly_s), focus, fov);
    } else {
        in.target_feet += focus - pivot; // exactly 0 with everything off
    }
}

} // namespace yr::runtime
