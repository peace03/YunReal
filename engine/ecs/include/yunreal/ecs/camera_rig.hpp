#pragma once
// Phase K camera rig: how the camera is carried and which lens it has. On a camera entity. Everything
// here is applied to the rendered picture only (the Transform stays the logical aim), and the defaults
// change nothing.
#include "yunreal/core/types.hpp"

#include <array>
#include <string>

namespace yr::ecs {

/// Physical lens on a full-frame (36 x 24 mm) sensor. While enabled it replaces Camera.fov_deg and the
/// depth of field / motion blur settings of the PostProcessVolume.
struct CameraLens {
    bool enabled = false;
    f32 focal_mm = 35.0f;            ///< 24 | 35 | 50 | 85 | 135 are the usual primes
    f32 f_stop = 2.8f;
    f32 focus_m = 3.0f;
    std::string focus_entity;        ///< follow focus ("" = focus_m)
    f32 focus_pull_s = 0.6f;         ///< time of a focus change
    f32 shutter_angle_deg = 180.0f;  ///< 0 = no motion blur
    bool depth_of_field = true;
};

struct CameraRig {
    bool enabled = true;
    std::string clock = "game";      ///< game (slow motion slows the shake) | real; both stop while paused
    std::string move = "locked";     ///< locked | handheld (1-3 Hz) | steadicam | crane
    f32 move_strength = 1.0f;
    f32 dutch_deg = 0.0f;            ///< tilted horizon, 2-8 reads as unease
    f32 head_bob = 0.0f;             ///< 0-1, driven by the ground speed of `walker`
    std::string walker;              ///< "" = the CameraDirector target
    f32 vibration_deg = 0.0f;        ///< engine / wind hum
    f32 vibration_hz = 18.0f;
    f32 dash_fov_deg = 0.0f;         ///< widening at full dash speed
    f32 dash_speed_mps = 6.0f;       ///< the widening starts here and is complete at 1.25x
    bool aim = false;
    f32 aim_fov_deg = -18.0f;        ///< added while `aim` is on
    // Trauma shake (camera.impulse): amplitude = trauma^3
    f32 shake_decay = 1.2f;          ///< trauma lost per second
    f32 shake_hz = 14.0f;
    std::array<f32, 3> shake_rotation_deg{4.0f, 4.0f, 6.0f}; ///< pitch, yaw, roll at trauma 1
    std::array<f32, 3> shake_position_m{0.04f, 0.04f, 0.0f};
    CameraLens lens;
};

/// Transient: share of the entity dithered away because the camera is too close (never serialized).
struct CameraFade {
    f32 amount = 0.0f;
};

} // namespace yr::ecs
