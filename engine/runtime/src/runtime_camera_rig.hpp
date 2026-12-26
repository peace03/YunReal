#pragma once
// Phase K: runtime state of ecs::CameraRig, camera impulses and the near fade (runtime_camera_rig.cpp).
#include "runtime_internal.hpp"

#include "yunreal/camera/lens.hpp"
#include "yunreal/camera/post_offset.hpp"
#include "yunreal/ecs/camera_rig.hpp"

#include <map>
#include <set>
#include <string>

namespace yr::runtime {

struct EngineRuntime::Impl::CameraRigRuntime {
    struct State {
        camera::TraumaShake shake;
        camera::Kick kick;
        camera::HeadBob bob;
        camera::DynamicFov fov;
        camera::FocusPull focus;
        std::string focus_key;              ///< entity or distance the focus is on ("" = not set yet)
        Vec3 walker_position{0.0f};
        bool walker_init = false;
        f32 walker_speed = 0.0f;
        Vec3 camera_position{0.0f};
        f32 camera_yaw = 0.0f;
        bool camera_init = false;
        f32 camera_speed = 0.0f;
        f32 camera_turn = 0.0f;             ///< deg/s
        f32 authored_fov = 0.0f;            ///< first seen, for the player's field of view
        f64 clock = 0.0;                    ///< of the carried-camera noise
    };
    std::map<std::string, State> states;    ///< by camera entity name: survives scene.patch
    std::string live;                       ///< the camera of the last frame that was not a capture of another one
    camera::PostOffset last;                ///< offset of the last frame
    ecs::CameraLens lens;                   ///< optics of the last frame
    bool lens_active = false;
    f32 fov_deg = 0.0f;
    f32 aspect = 16.0f / 9.0f;
    f32 focus_m = 0.0f;
    f32 vignette = 0.0f;
    std::string faded;                      ///< entity that carries a CameraFade
    std::set<std::string> fade_warm;        ///< its fade pipelines exist
    f32 last_sim_time = -1.0f;
};

/// Clamps every number (NaN = default) and unknown names back to the defaults.
[[nodiscard]] ecs::CameraRig sanitize_rig(ecs::CameraRig rig);
[[nodiscard]] ecs::CameraLens sanitize_lens(ecs::CameraLens lens);

} // namespace yr::runtime
