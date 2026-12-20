#pragma once

// Item 195 (Phase C2): XPBD cable / hose (Macklin et al. 2016/2019 "small steps": one constraint
// iteration per substep, Lagrange multipliers reset every substep). Particles joined by distance
// links (stretch) and i..i+2 links (bending), both ends pinned to moving anchors, gravity, velocity
// damping and an optional collision callback (CCD per particle move). Physics-engine independent;
// the ECS glue plugs Jolt raycasts in as the collider.

#include "yunreal/core/types.hpp"

#include <functional>
#include <span>
#include <vector>

namespace yr::physics_interact {

struct XpbdCableDesc {
    u32 segments = 20;            ///< particles = segments + 1 (clamped 2..128)
    f32 length_m = 2.0f;
    f32 radius_m = 0.012f;
    f32 mass_per_m = 0.3f;        ///< kg/m (particle masses)
    f32 stretch_compliance = 0.0f; ///< m/N
    f32 bend_compliance = 0.5f;
    f32 damping = 0.4f;           ///< 1/s
    u32 substeps = 6;
    f32 friction = 0.5f;          ///< 0-1 tangential damping of colliding particles
    Vec3 gravity{0.0f, -9.81f, 0.0f};
    /// Micro-vibration guard: after `sleep_steps` steps with every particle slower than
    /// `sleep_speed` (m/s) and still anchors, the cable sleeps until an anchor moves (0 = never).
    f32 sleep_speed = 0.02f;
    u32 sleep_steps = 30;
};

/// Collision of one particle moving `from` -> `to` (radius r): returns true and writes the
/// corrected position and contact normal when it hits something.
using CableCollider = std::function<bool(const Vec3& from, const Vec3& to, f32 radius, Vec3& out_pos, Vec3& out_normal)>;

struct XpbdCableStats {
    f32 max_stretch = 0.0f;  ///< largest (link length / rest - 1) after the step
    f32 total_length = 0.0f; ///< polyline length
    u32 contacts = 0;        ///< particle collisions this step
    f32 max_speed = 0.0f;    ///< fastest free particle, m/s
    f32 rms_speed = 0.0f;    ///< RMS free particle speed (micro-vibration metric)
    bool sleeping = false;   ///< step skipped (resting cable, still anchors)
    bool non_finite = false;
};

class XpbdCable {
public:
    /// Lays the particles on a sagging line between the anchors (straight when taut).
    void reset(const XpbdCableDesc& desc, const Vec3& start, const Vec3& end);
    /// After reset: moves sagging particles that would start inside geometry onto the first
    /// surface between the taut anchor line and their layout position. Returns particles moved.
    u32 drape(const CableCollider& collider);
    /// Advances `dt` with the ends pinned to `start` / `end` (moved linearly across the substeps).
    XpbdCableStats step(f32 dt, const Vec3& start, const Vec3& end, const CableCollider& collider = {});

    [[nodiscard]] std::span<const Vec3> positions() const noexcept { return x_; }
    [[nodiscard]] const XpbdCableDesc& desc() const noexcept { return desc_; }
    [[nodiscard]] bool initialized() const noexcept { return !x_.empty(); }
    [[nodiscard]] f32 rest_link() const noexcept { return rest_; }
    [[nodiscard]] bool sleeping() const noexcept { return desc_.sleep_steps > 0 && calm_steps_ >= desc_.sleep_steps; }

private:
    XpbdCableDesc desc_{};
    std::vector<Vec3> x_;
    std::vector<Vec3> prev_;
    std::vector<Vec3> v_;
    std::vector<f32> w_; ///< inverse masses (0 = pinned)
    std::vector<Vec3> contact_; ///< contact normal of the current substep (0 = none)
    f32 rest_ = 0.1f;
    u32 calm_steps_ = 0;
    XpbdCableStats last_{};
    Vec3 start_{0.0f};
    Vec3 end_{0.0f};
};

} // namespace yr::physics_interact
