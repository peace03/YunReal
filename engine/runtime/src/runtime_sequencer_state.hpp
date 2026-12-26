#pragma once
// Item 239 (Phase G2-c): runtime state of trigger volumes and the cutscene sequencer
// (runtime_triggers.cpp, runtime_sequencer.cpp, runtime_sequencer_apply.cpp, runtime_sequencer_mcp.cpp).
#include "runtime_internal.hpp"

#include "yunreal/coro/scheduler.hpp"
#include "yunreal/facial/facial_clip.hpp"
#include "yunreal/sequencer/sequence_player.hpp"
#include "yunreal/sequencer/trigger_volume.hpp"

#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3
using SequenceVoiceId = audio::VoiceHandle;
#else
using SequenceVoiceId = u32;
#endif

struct EngineRuntime::Impl::SequencerRuntime {
    static constexpr usize kLogSize = 256;

    // ---- triggers ----
    struct TriggerLog {
        u64 serial = 0;
        f64 time_s = 0.0;
        std::string kind;                   ///< enter | exit
        std::string volume;
        std::string actor;
        std::string reason;                 ///< exit only
        f32 inside_s = 0.0f;
    };
    sequencer::TriggerWorld triggers;
    std::deque<TriggerLog> trigger_log;
    u64 trigger_serial = 0;
    std::map<u64, std::string> labels;      ///< trigger id -> name (also of entities that are gone)
    std::set<u64> teleported;               ///< actors moved by trigger.teleport since the last step
    std::vector<sequencer::TriggerVolumeDesc> volume_scratch;
    std::vector<sequencer::TriggerActorDesc> actor_scratch;

    // ---- sequence playback ----
    struct Log {
        u64 serial = 0;
        f64 t = 0.0;
        std::string kind;                   ///< started | event | step | error | completed | skipped | stopped | reloaded
        std::string name;
        std::string detail;
    };
    struct Asset {
        std::shared_ptr<const sequencer::Sequence> sequence; ///< null = failed, see error
        std::string error;
        std::filesystem::path file;
        std::filesystem::file_time_type mtime{};
    };
    std::map<std::string, Asset> assets;    ///< by authored path
    std::map<std::string, std::shared_ptr<const facial::FacialClip>> facial_clips;
    std::set<std::string> face_warm;        ///< speakers whose face shapes are still to be built

    sequencer::SequencePlayer player;
    std::string path;
    bool installed = false;                 ///< overrides of `state` are on the scene
    bool watch = false;                     ///< authoring: reload the file when it changes
    f32 watch_clock = 0.0f;
    u64 play_id = 0;
    sequencer::SequenceState state;
    u64 hash = 0;
    std::deque<std::string> queue;          ///< triggered while another sequence played
    std::deque<Log> log;
    u64 log_serial = 0;

    // Gameplay values below the overrides, by entity name (scene.patch re-creates entities).
    struct Light {
        f32 intensity = 0.0f;
        std::array<f32, 3> color{};
    };
    std::map<std::string, ecs::Transform> base_transforms;
    std::map<std::string, Light> base_lights;
    struct CameraHold {
        bool held = false;
        ecs::Transform live;                ///< gameplay camera (whoever drives it keeps writing it)
        f32 live_fov = 60.0f;
        ecs::Transform written;
        f32 written_fov = 0.0f;
    } camera;
    sequencer::CameraPose base_pose;        ///< gameplay camera at the start of the sequence
    sequencer::CameraPose pose;             ///< last cutscene camera
    f32 blend_out_s = 0.0f;                 ///< > 0: back to the gameplay camera
    f32 blend_out_t = 0.0f;
    camera::Inertializer inertia;           ///< blend_out = "inertialize"
    f64 camera_clock = 0.0;                 ///< played time, clock of the histories
    camera::PoseHistory shown, live_history;
    u64 frame_shot = 0;                     ///< camera of the last rendered frame (0 = gameplay)
    f64 frame_t = 0.0;
    u32 suspended = 0;

    struct Voice {
        SequenceVoiceId handle{};
        std::string clip;
        f32 volume = -1.0f;
    };
    std::map<u32, Voice> voices;
    std::set<std::string> lips;             ///< characters with the "sequence" facial layer

    /// Progress shared with the event coroutine.
    struct EventRun {
        u32 next = 0;                       ///< first step that has not run
        f64 clock = 0.0;                    ///< played seconds since the event fired
        bool done = false;
    };
    struct Running {
        sequencer::EventCue cue;
        std::shared_ptr<EventRun> run;
        coro::ProcessId process = 0;
    };
    std::vector<Running> running;
    static coro::Task<> run_event(Impl* impl, sequencer::EventCue cue, std::shared_ptr<EventRun> run, bool fast);

    f64 cpu_ms_last = 0.0;
    f64 cpu_ms_max = 0.0;

    void add_log(std::string kind, std::string name, std::string detail = {}) {
        log.push_back({++log_serial, player.time(), std::move(kind), std::move(name), std::move(detail)});
        while (log.size() > kLogSize) log.pop_front();
    }
};

} // namespace yr::runtime
