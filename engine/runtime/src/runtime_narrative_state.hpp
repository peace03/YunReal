#pragma once
// Item 208 (Phase D1-d): runtime state of the narrative / camera director / telemetry glue.
#include "runtime_internal.hpp"

#include "yunreal/camera/dolly.hpp"
#include "yunreal/camera/framing.hpp"
#include "yunreal/narrative/camera_director.hpp"
#include "yunreal/narrative/hint_blackboard.hpp"
#include "yunreal/narrative/narrative_graph.hpp"
#include "yunreal/narrative/telemetry.hpp"

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace yr::runtime {

struct EngineRuntime::Impl::NarrativeRuntime {
    // Graph (first enabled NarrativeDirector).
    u64 director_entity = 0;
    std::string graph_key;                 ///< resolved path of the loaded graph
    std::optional<narrative::Graph> graph;
    std::string load_error;
    narrative::State state;
    narrative::HintBlackboard hints;
    narrative::HintConfig hint_cfg;
    u64 highlight_entity = 0;              ///< entity we added a Highlight to (hint level >= 2)
    std::vector<std::string> events;       ///< "fired:<id>", "hint:<level>:<id>", "rejected:<id>"
    u32 last_hint_level = 0;
    u32 last_hint_target = narrative::kNoNode;

    // Camera directors (per camera entity).
    struct Camera {
        narrative::DirectorState stack;
        narrative::CameraFsm fsm;
        std::unordered_map<u64, u32> shot_requests; ///< CameraShot entity -> request id
        u32 base_request = 0;
        std::string base_kind = "explore";
        narrative::CameraPose pose{};
        std::string mode = "stack";
        std::string name;                   ///< entity name: survives scene.patch (entities re-created)
        u64 seen = 0;
        // Phase K framing (runtime_camera_framing.cpp).
        camera::Lookahead lookahead;
        camera::ZoneFollow zone;
        std::vector<std::array<f32, 3>> dolly_points; ///< source of `dolly`
        camera::DollyTrack dolly;
        f32 dolly_s = -1.0f;                ///< arc length of the camera; < 0 = not placed yet
        std::string framing = "follow";
        /// Look-ahead, dead / soft zones, side view and dolly: moves in.target_feet or sets in.explore_pose.
        void frame_target(const ecs::CameraDirector& cd, const narrative::DirectorConfig& cfg,
                          const narrative::CollisionQuery& cq, const ecs::Camera& lens, f32 aspect,
                          narrative::DirectorInputs& in);
    };
    std::unordered_map<u64, Camera> cameras;

    // Greybox telemetry (first enabled GreyboxTelemetry).
    narrative::TelemetryAccumulator telemetry;
    u64 telemetry_entity = 0;
    std::string telemetry_name;            ///< same name after scene.patch = same recording
    bool telemetry_ready = false;
    std::string telemetry_error;
    f32 telemetry_clock = 0.0f;            ///< seconds since the last sample
    f32 telemetry_time = 0.0f;

    f32 last_sim_time = -1.0f;
    u64 frame = 0;
    f64 cpu_ms_last = 0.0;
    f64 cpu_ms_max = 0.0;
};

} // namespace yr::runtime
