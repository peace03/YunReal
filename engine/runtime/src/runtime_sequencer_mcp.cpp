// Item 239 (Phase G2-c): MCP sequence.validate / .play / .control / .status and trigger.status / .teleport.
#include "runtime_sequencer_state.hpp"

#include "yunreal/ecs/transform_math.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <sstream>

namespace yr::runtime {

namespace seq_json {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

struct PathParams {
    std::string path;
};
struct Issue {
    std::string path;
    std::string message;
};
struct ValidateResult {
    bool valid = false;
    std::string name;
    f32 duration_s = 0.0f;
    u32 mandatory_events = 0;
    std::vector<Issue> issues;
};
struct PlayParams {
    std::string path;
    f64 start_s = 0.0;
    bool paused = false;
    bool watch = false;
};
struct ControlParams {
    std::string action;
    f64 time_s = 0.0;
};
struct StatusParams {
    std::string locale = "en";
    u64 after = 0;
};
struct Camera {
    std::string shot;
    std::array<f32, 3> position{};
    f32 yaw_deg = 0.0f;
    f32 pitch_deg = 0.0f;
    f32 fov_deg = 0.0f;
};
struct Subtitle {
    std::string key;
    std::string speaker;
    std::string text;
};
struct Event {
    u64 serial = 0;
    f64 t = 0.0;
    std::string kind;
    std::string name;
    std::string detail;
};
struct Status {
    bool active = false;
    std::string state = "idle";
    std::string path;
    std::string name;
    u64 play_id = 0;
    f64 time_s = 0.0;
    f32 duration_s = 0.0f;
    std::string end_reason;
    bool skippable = false;
    bool blocks_input = false;
    bool blending_out = false;
    std::string hash;
    std::optional<Camera> camera;
    std::vector<Subtitle> subtitles;
    std::vector<std::string> done_events;
    std::vector<std::string> running_events;
    std::vector<std::string> queue;
    u32 voices = 0;
    u64 serial = 0;
    std::vector<Event> events;
    f64 cpu_ms_last = 0.0;
    f64 cpu_ms_max = 0.0;
};
struct TriggerEvent {
    u64 serial = 0;
    f64 time_s = 0.0;
    std::string kind;
    std::string volume;
    std::string actor;
    std::string reason;
    f32 inside_s = 0.0f;
};
struct Inside {
    std::string volume;
    std::string actor;
};
struct TriggerStatus {
    u32 volumes = 0;
    u32 actors = 0;
    u32 pairs_tested = 0;
    std::vector<Inside> inside;
    u64 enters = 0;
    u64 exits = 0;
    u64 suppressed = 0;
    u64 serial = 0;
    std::vector<TriggerEvent> events;
};
struct AfterParams {
    u64 after = 0;
};
struct TeleportParams {
    std::string entity;
    std::array<f32, 3> position{};
    std::optional<f32> yaw_deg;
};

template <typename T>
[[nodiscard]] Result<T> parse(std::string_view params, const char* tool) {
    T p{};
    const std::string text(params.empty() ? std::string_view("{}") : params);
    if (const auto ec = glz::read<kLenient>(p, text); ec) {
        return make_error(ErrorCode::ParseError, std::string(tool) + ": bad parameters", glz::format_error(ec, text));
    }
    return p;
}

template <typename T>
[[nodiscard]] Result<std::string> write(const T& v) {
    std::string out;
    if (glz::write_json(v, out)) return make_error(ErrorCode::ParseError, "Failed to serialize the sequence result.");
    return out;
}

} // namespace seq_json

Result<std::string> EngineRuntime::Impl::sequence_status_json(std::string_view params) {
    auto p = seq_json::parse<seq_json::StatusParams>(params, "sequence.status");
    if (!p) return std::unexpected(p.error());
    seq_json::Status st;
    if (!sequencer_rt) return seq_json::write(st);
    const SequencerRuntime& rt = *sequencer_rt;
    const sequencer::Sequence& seq = rt.player.sequence();
    st.active = rt.installed;
    st.state = sequencer::play_state_name(rt.player.state());
    st.path = rt.path;
    st.name = seq.name;
    st.play_id = rt.play_id;
    st.time_s = rt.player.time();
    st.duration_s = seq.duration_s;
    st.end_reason = sequencer::end_reason_name(rt.player.end_reason());
    st.skippable = seq.skippable;
    st.blocks_input = sequence_blocks_input();
    st.blending_out = rt.blend_out_s > 0.0f;
    if (rt.installed) {
        st.hash = std::format("{:016x}", rt.hash);
        if (rt.state.camera.active) {
            st.camera = seq_json::Camera{.shot = seq.camera[rt.state.camera.shot.index].name,
                                         .position = {rt.pose.position.x, rt.pose.position.y, rt.pose.position.z},
                                         .yaw_deg = rt.pose.yaw_deg, .pitch_deg = rt.pose.pitch_deg, .fov_deg = rt.pose.fov_deg};
        }
        for (const sequencer::DialogueState& d : rt.state.dialogue) {
            const sequencer::DialogueCue& cue = seq.dialogue[d.index];
            st.subtitles.push_back({cue.key, cue.speaker_name, sequencer::subtitle_text(cue, p->locale)});
        }
    }
    for (u32 i = 0; i < seq.events.size(); ++i) {
        if (rt.player.event_done(i)) st.done_events.push_back(seq.events[i].name);
    }
    for (const auto& r : rt.running) {
        if (!r.run->done) st.running_events.push_back(r.cue.name);
    }
    st.queue.assign(rt.queue.begin(), rt.queue.end());
    st.voices = static_cast<u32>(rt.voices.size());
    st.serial = rt.log_serial;
    for (const auto& e : rt.log) {
        if (e.serial > p->after) st.events.push_back({e.serial, e.t, e.kind, e.name, e.detail});
    }
    st.cpu_ms_last = rt.cpu_ms_last;
    st.cpu_ms_max = rt.cpu_ms_max;
    return seq_json::write(st);
}

Result<std::string> EngineRuntime::Impl::sequence_validate_json(std::string_view params) {
    auto p = seq_json::parse<seq_json::PathParams>(params, "sequence.validate");
    if (!p) return std::unexpected(p.error());
    auto file = f2a_tool_path(p->path);
    if (!file) return std::unexpected(file.error());
    std::ifstream in(*file, std::ios::binary);
    if (!in) return make_error(ErrorCode::NotFound, "Cannot read the sequence file.", p->path);
    std::ostringstream text;
    text << in.rdbuf();
    seq_json::ValidateResult out;
    auto seq = sequencer::parse_sequence(text.str());
    if (!seq) {
        out.issues.push_back({"", describe(seq.error())});
        return seq_json::write(out);
    }
    out.name = seq->name;
    out.duration_s = seq->duration_s;
    for (const sequencer::Issue& i : sequencer::validate(*seq)) out.issues.push_back({i.path, i.message});

    // Against the live scene: entities, clips, files, tools.
    const auto need_entity = [&](const std::string& name, const std::string& path) {
        if (!name.empty() && detail::find_scene_entity<ecs::Transform>(world, name) == 0) {
            out.issues.push_back({path, "no such entity in the scene: " + name});
        }
    };
    const auto need_file = [&](const std::string& clip, const std::string& path) {
        if (clip.empty() || clip.find(':') != std::string::npos) return; // proc: / tone: / modal:
        const auto f = f2a_tool_path(clip);
        std::error_code ec;
        if (!f) out.issues.push_back({path, describe(f.error())});
        else if (!std::filesystem::is_regular_file(*f, ec)) out.issues.push_back({path, "file not found: " + clip});
    };
    for (usize i = 0; i < seq->camera.size(); ++i) need_entity(seq->camera[i].look_at, std::format("camera[{}].look_at", i));
    for (usize i = 0; i < seq->transforms.size(); ++i) {
        const std::string path = std::format("transforms[{}].entity", i);
        need_entity(seq->transforms[i].entity, path);
        const flecs::entity e(world.raw(), detail::find_scene_entity<ecs::Transform>(world, seq->transforms[i].entity));
        if (e.is_valid() && e.has<ecs::RigidBody>() && e.get<ecs::RigidBody>().motion_type == "dynamic") {
            out.issues.push_back({path, "is a dynamic RigidBody: physics writes its Transform too (use kinematic)"});
        }
    }
    for (usize i = 0; i < seq->lights.size(); ++i) {
        const std::string path = std::format("lights[{}].entity", i);
        need_entity(seq->lights[i].entity, path);
        const flecs::entity e(world.raw(), detail::find_scene_entity<ecs::Transform>(world, seq->lights[i].entity));
        if (e.is_valid() && !e.has<ecs::PointLight>() && !e.has<ecs::DirectionalLight>()) {
            out.issues.push_back({path, "has no PointLight / DirectionalLight"});
        }
    }
    for (usize i = 0; i < seq->animation.size(); ++i) {
        const sequencer::AnimationClip& a = seq->animation[i];
        const std::string path = std::format("animation[{}]", i);
        need_entity(a.entity, path + ".entity");
        if (const auto clips = character_clip_names(a.entity); clips && std::ranges::find(*clips, a.clip) == clips->end()) {
            std::string list;
            for (const std::string& c : *clips) list += (list.empty() ? "" : ", ") + c;
            out.issues.push_back({path + ".clip", "not a clip of this character: " + a.clip + " (has: " + list + ")"});
        }
    }
    for (usize i = 0; i < seq->dialogue.size(); ++i) {
        const sequencer::DialogueCue& d = seq->dialogue[i];
        const std::string path = std::format("dialogue[{}]", i);
        need_entity(d.speaker, path + ".speaker");
        need_file(d.voice, path + ".voice");
        need_file(d.lipsync, path + ".lipsync");
    }
    for (usize i = 0; i < seq->audio.size(); ++i) {
        need_entity(seq->audio[i].entity, std::format("audio[{}].entity", i));
        need_file(seq->audio[i].clip, std::format("audio[{}].clip", i));
    }
    const auto tools = mcp_registry->list_tools();
    for (usize i = 0; i < seq->events.size(); ++i) {
        out.mandatory_events += seq->events[i].mandatory ? 1u : 0u;
        for (usize k = 0; k < seq->events[i].steps.size(); ++k) {
            const std::string& tool = seq->events[i].steps[k].tool;
            if (tool.empty()) continue;
            const bool known = std::ranges::any_of(tools, [&](const auto& t) { return t.name == tool; });
            if (!known || !sequence_event_tool_allowed(tool)) {
                out.issues.push_back({std::format("events[{}].steps[{}].tool", i, k),
                                      (known ? "not available to sequence events: " : "unknown tool: ") + tool});
            }
        }
    }
    out.valid = out.issues.empty();
    return seq_json::write(out);
}

Result<std::string> EngineRuntime::Impl::sequence_control_json(std::string_view params) {
    auto p = seq_json::parse<seq_json::ControlParams>(params, "sequence.control");
    if (!p) return std::unexpected(p.error());
    if (!sequence_installed()) return make_error(ErrorCode::NotFound, "sequence.control: no active sequence");
    SequencerRuntime& rt = *sequencer_rt;
    if (p->action == "pause") {
        rt.player.pause();
        stop_sequence_voices();
    } else if (p->action == "resume") {
        rt.player.resume();
    } else if (p->action == "seek") {
        if (!std::isfinite(p->time_s)) return make_error(ErrorCode::InvalidArgument, "sequence.control: time_s must be finite");
        rt.player.seek(p->time_s);
        stop_sequence_voices(); // the next step starts them at the new position
        refresh_sequence();
    } else if (p->action == "skip") {
        if (!skip_active_sequence()) return make_error(ErrorCode::InvalidArgument, "sequence.control: this sequence is not skippable");
    } else if (p->action == "stop") {
        stop_active_sequence();
    } else {
        return make_error(ErrorCode::InvalidArgument, "sequence.control: action must be pause | resume | seek | skip | stop", p->action);
    }
    return sequence_status_json("{}");
}

Result<std::string> EngineRuntime::Impl::trigger_status_json(std::string_view params) {
    auto p = seq_json::parse<seq_json::AfterParams>(params, "trigger.status");
    if (!p) return std::unexpected(p.error());
    seq_json::TriggerStatus st;
    if (sequencer_rt) {
        const SequencerRuntime& rt = *sequencer_rt;
        const sequencer::TriggerStats& s = rt.triggers.stats();
        st.volumes = s.volumes;
        st.actors = s.actors;
        st.pairs_tested = s.pairs_tested;
        st.enters = s.enters;
        st.exits = s.exits;
        st.suppressed = s.suppressed;
        st.serial = rt.trigger_serial;
        for (const auto& v : rt.volume_scratch) {
            for (const auto& a : rt.actor_scratch) {
                if (rt.triggers.inside(v.id, a.id)) st.inside.push_back({rt.labels.at(v.id), rt.labels.at(a.id)});
            }
        }
        for (const auto& e : rt.trigger_log) {
            if (e.serial > p->after) st.events.push_back({e.serial, e.time_s, e.kind, e.volume, e.actor, e.reason, e.inside_s});
        }
    }
    return seq_json::write(st);
}

Result<std::string> EngineRuntime::Impl::trigger_teleport_json(std::string_view params) {
    auto p = seq_json::parse<seq_json::TeleportParams>(params, "trigger.teleport");
    if (!p) return std::unexpected(p.error());
    if (!std::ranges::all_of(p->position, [](f32 v) { return std::isfinite(v); }) || (p->yaw_deg && !std::isfinite(*p->yaw_deg))) {
        return make_error(ErrorCode::InvalidArgument, "trigger.teleport: position and yaw_deg must be finite");
    }
    const u64 id = detail::find_scene_entity<ecs::Transform>(world, p->entity);
    if (id == 0) return make_error(ErrorCode::NotFound, "trigger.teleport: no such entity", p->entity);
    const flecs::entity e(world.raw(), id);
    ecs::Transform tr = e.get<ecs::Transform>();
    tr.position = p->position;
    if (p->yaw_deg) tr.rotation_euler_deg[1] = *p->yaw_deg;
    teleport_entity(e, tr);
    return std::string(R"({"teleported":true})");
}

void EngineRuntime::Impl::register_sequencer_tools(ai_bridge::IMcpToolRegistry& registry) {
    registry.register_tool(
        {.name = "sequence.validate",
         .description = "Item 239 checks a cutscene file (*.yun.seq.json): structure, times, and against the live scene its "
                        "entities, character clips, files and event tools. Returns every issue with its JSON path.",
         .input_schema_json = R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"]})"},
        [this](std::string_view p) { return sequence_validate_json(p); });
    registry.register_tool(
        {.name = "sequence.play",
         .description = "Item 239 plays a cutscene (*.yun.seq.json; tracks: camera, animation, transforms, dialogue, audio, "
                        "lights, events) from start_s. paused = true opens it for scrubbing with the simulation held; watch = "
                        "true reloads the file when it changes and keeps the time. Fails while another one is active.",
         .input_schema_json =
             R"({"type":"object","properties":{"path":{"type":"string"},"start_s":{"type":"number","minimum":0,"default":0},"paused":{"type":"boolean","default":false},"watch":{"type":"boolean","default":false}},"required":["path"]})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = seq_json::parse<seq_json::PlayParams>(params, "sequence.play");
            if (!p) return std::unexpected(p.error());
            if (!std::isfinite(p->start_s)) return make_error(ErrorCode::InvalidArgument, "sequence.play: start_s must be finite");
            if (auto r = start_sequence(p->path, p->start_s, p->paused, p->watch); !r) return std::unexpected(r.error());
            return sequence_status_json("{}");
        });
    registry.register_tool(
        {.name = "sequence.control",
         .description = "Item 239 controls the active cutscene: pause | resume | seek (time_s; same state for every way to reach "
                        "it, fires no events) | skip (runs the mandatory events that are left, once, and ends in the same state "
                        "as playing to the end) | stop (abort: restores the scene, runs nothing). Returns sequence.status.",
         .input_schema_json =
             R"({"type":"object","properties":{"action":{"type":"string","enum":["pause","resume","seek","skip","stop"]},"time_s":{"type":"number","minimum":0}},"required":["action"]})"},
        [this](std::string_view p) { return sequence_control_json(p); });
    registry.register_tool(
        {.name = "sequence.status",
         .description = "Item 239 active cutscene: state, time, state hash, camera, subtitles in `locale`, events done / running, "
                        "queue, tick cost, and the log entries with serial > after (last 256; reading does not consume).",
         .input_schema_json =
             R"({"type":"object","properties":{"locale":{"type":"string","default":"en"},"after":{"type":"integer","minimum":0,"default":0}}})"},
        [this](std::string_view p) { return sequence_status_json(p); });
    registry.register_tool(
        {.name = "trigger.status",
         .description = "Item 239 TriggerVolume state: pairs inside now, counters, and the Enter / Exit events with serial > after "
                        "(last 256; reading does not consume). Exit reasons: left, filter, teleport, actor_destroyed, "
                        "volume_destroyed, volume_disabled, cleared.",
         .input_schema_json = R"({"type":"object","properties":{"after":{"type":"integer","minimum":0,"default":0}}})"},
        [this](std::string_view p) { return trigger_status_json(p); });
    registry.register_tool(
        {.name = "trigger.teleport",
         .description = "Item 239 moves an entity at once and marks it as teleported: its open trigger pairs get an Exit (reason "
                        "teleport) before the destination is tested. A character stops its path there.",
         .input_schema_json =
             R"({"type":"object","properties":{"entity":{"type":"string"},"position":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"yaw_deg":{"type":"number"}},"required":["entity","position"]})"},
        [this](std::string_view p) { return trigger_teleport_json(p); });
}

} // namespace yr::runtime
