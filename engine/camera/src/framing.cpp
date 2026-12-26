// Phase K: see framing.hpp.
#include "yunreal/camera/framing.hpp"

#include <algorithm>

namespace yr::camera {

Vec3 Lookahead::update(const Vec3& target, const LookaheadConfig& c, f32 dt) noexcept {
    if (!(c.time_s > 0.0f)) {
        reset();
        return Vec3(0.0f);
    }
    if (!init_) {
        init_ = true;
        previous_ = target;
    }
    if (dt > 0.0f) {
        Vec3 v = (target - previous_) / dt;
        previous_ = target;
        if (!c.vertical) v.y = 0.0f;
        const bool slowing = glm::dot(v, v) < glm::dot(velocity_, velocity_) && glm::dot(v, velocity_) >= 0.0f;
        velocity_ = damp(velocity_, v, slowing ? c.fall_lambda : c.rise_lambda, dt);
    }
    const Vec3 offset = velocity_ * c.time_s;
    const f32 len = glm::length(offset);
    return len > c.max_m && len > 0.0f ? offset * (c.max_m / len) : offset;
}

Vec3 ZoneFollow::update(const Vec3& target, const Vec3& right, const Vec3& up, const Vec2& half_view,
                        const ZoneConfig& c, f32 dt) noexcept {
    if (!init_) {
        init_ = true;
        focus_ = previous_ = target;
        return focus_;
    }
    // Focus relative to the target in the image plane; depth follows rigidly.
    const Vec3 rel = focus_ - target;
    const Vec3 rel_before = focus_ - previous_;
    previous_ = target;
    const auto axis = [&](const Vec3& dir, f32 half, f32 dead_share, f32 soft_share) {
        const f32 dead = std::clamp(dead_share, 0.0f, 1.0f) * half;
        const f32 soft = std::max(std::clamp(soft_share, 0.0f, 1.0f) * half, dead);
        const f32 now = glm::dot(rel, dir);
        f32 x = now;
        if (std::abs(now) > dead) {
            // The target moved from 0 to (before - now) during the step: exact easing toward the zone border.
            const f32 border = now > 0.0f ? dead : -dead;
            const f32 before = glm::dot(rel_before, dir);
            x = std::abs(before) >= dead && before * now > 0.0f
                    ? damp_moving(before, border, border + (before - now), c.lambda, dt) - (before - now)
                    : border + (now - border) * std::exp(-std::max(c.lambda, 0.0f) * std::max(dt, 0.0f));
            if (!(c.lambda > 0.0f)) x = border;
            if (!(dt > 0.0f)) x = now;
            if (now > 0.0f ? x < border : x > border) x = border;
        }
        return std::clamp(x, -soft, soft);
    };
    focus_ = target + right * axis(right, half_view.x, c.dead.x, c.soft.x) + up * axis(up, half_view.y, c.dead.y, c.soft.y);
    return focus_;
}

f32 near_fade(f32 distance_m, f32 start_m, f32 end_m) noexcept {
    if (!(start_m > 0.0f) || !(distance_m < start_m)) return 0.0f;
    const f32 span = std::max(start_m - std::min(end_m, start_m), 1.0e-3f);
    const f32 t = std::clamp((start_m - distance_m) / span, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace yr::camera
