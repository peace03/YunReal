#pragma once

// Phase K: combat events -> camera impulses. The game hands the result to
// runtime::EngineRuntime::add_camera_impulse (or the MCP tool camera.impulse). The combat simulation
// does not know the camera; a rig on the "game" clock (default) also slows down with the game.

#include "yunreal/camera/post_offset.hpp"
#include "yunreal/combat/world.hpp"

#include <algorithm>
#include <optional>

namespace yr::combat {

struct CameraFeedback {
    f32 dealt = 0.22f;            ///< trauma of a hit the player lands (+ damage part)
    f32 taken = 0.35f;            ///< ... receives
    f32 per_damage = 0.006f;
    f32 max_hit = 0.6f;
    f32 death = 0.3f;             ///< on top of the hit that caused it
    f32 impact = 0.25f;           ///< projectile on a wall next to the camera
    f32 impact_range_m = 12.0f;
    f32 kick_deg = 2.5f;          ///< direction of the blow
};

/// What `event` does to the camera of actor slot `player`; nullopt = nothing.
[[nodiscard]] inline std::optional<camera::Impulse> camera_impulse(const Event& event, u32 player, const Vec3& camera_position,
                                                                   f32 camera_yaw_deg, const CameraFeedback& c = {}) noexcept {
    const bool dealt = event.source == player;
    const bool taken = event.target == player;
    switch (event.type) {
        case EventType::Hit: {
            if (!dealt && !taken) return std::nullopt;
            camera::Impulse i;
            i.trauma = std::min((taken ? c.taken : c.dealt) + c.per_damage * std::max(event.value, 0.0f), c.max_hit);
            if (taken) i.kick = camera::directional_kick(camera_position - event.position, camera_yaw_deg, c.kick_deg);
            else i.kick.rotation_deg.x = -0.3f * c.kick_deg; // a landed blow dips the view
            return i;
        }
        case EventType::Died:
            if (!dealt && !taken) return std::nullopt;
            return camera::Impulse{.trauma = c.death};
        case EventType::WallImpact: {
            const f32 near = 1.0f - glm::length(event.position - camera_position) / std::max(c.impact_range_m, 0.1f);
            if (!(near > 0.0f)) return std::nullopt;
            return camera::Impulse{.trauma = c.impact * near};
        }
        default: return std::nullopt;
    }
}

} // namespace yr::combat
