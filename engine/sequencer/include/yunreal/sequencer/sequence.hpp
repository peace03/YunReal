#pragma once
// Item 239 (Phase G2-c): track-based cutscene data (`*.yun.seq.json`) and its evaluation.
//
// evaluate(sequence, t) is a pure function: no clock, no cursor, no history. Playing, scrubbing and
// jumping forward / backward to the same t therefore give the same state (compare state_hash()).
// Only event tracks have a history; sequence_player.hpp owns it.
//
// Times are seconds on the sequence clock. Camera keys are relative to their shot, all other keys
// are absolute. t is quantised to 1 us, so t reached by adding frame times equals t typed by hand.
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::sequencer {

using Vec3Array = std::array<f32, 3>;

/// Interpolation from this key to the next one: "smooth" (default), "linear", "step", "in", "out".
struct CameraKey {
    f32 t = 0.0f;                          ///< relative to the shot start
    Vec3Array position{0.0f, 1.6f, 0.0f};
    f32 yaw_deg = 0.0f;                    ///< forward = (-sin yaw, 0, -cos yaw); ignored with look_at
    f32 pitch_deg = 0.0f;                  ///< + looks up; ignored with look_at
    f32 fov_deg = 45.0f;
    // Phase K. 0 = not used; a lens value is given on every key of a shot or on none.
    f32 focal_mm = 0.0f;                   ///< full-frame lens, replaces fov_deg
    f32 f_stop = 0.0f;                     ///< depth of field on
    f32 focus_m = 0.0f;                    ///< with f_stop; focus pull = two keys with different distances
    f32 roll_deg = 0.0f;                   ///< dutch angle
    std::string ease = "smooth";
};

struct CameraShot {
    std::string name;
    f32 start_s = 0.0f;
    f32 end_s = 0.0f;                      ///< the last pose holds until the next shot starts
    f32 blend_in_s = 0.0f;                 ///< from the previous shot (first shot: gameplay camera); 0 = cut
    std::string look_at;                   ///< entity to aim at ("" = the key angles)
    Vec3Array look_offset{0.0f, 0.0f, 0.0f};
    std::string path = "linear";           ///< "linear" | "spline" (Catmull-Rom through the keys)
    std::string focus_entity;              ///< follow focus instead of the keys' focus_m
    f32 shutter_angle_deg = -1.0f;         ///< motion blur: 180 = film, 0 = off, < 0 = the scene's own
    std::string move;                      ///< locked | handheld | steadicam | crane ("" = the camera's rig)
    f32 move_strength = 1.0f;
    std::vector<CameraKey> keys;
};

struct AnimationClip {
    std::string entity;
    std::string clip;
    f32 start_s = 0.0f;
    f32 end_s = 0.0f;
    f32 clip_start_s = 0.0f;
    f32 speed = 1.0f;
    bool loop = false;
    f32 blend_in_s = 0.2f;                 ///< crossfade from the previous clip of the same entity
    bool hold = false;                     ///< keep the last pose after end_s until the next clip
};

struct TransformKey {
    f32 t = 0.0f;
    Vec3Array position{0.0f, 0.0f, 0.0f};
    Vec3Array rotation_euler_deg{0.0f, 0.0f, 0.0f};
    std::string ease = "smooth";
};

struct TransformTrack {
    std::string entity;
    std::string path = "linear";
    std::string on_end = "keep";           ///< "keep" (stay at the last key, also on skip) | "restore"
    std::vector<TransformKey> keys;
};

struct DialogueCue {
    f32 start_s = 0.0f;
    f32 end_s = 0.0f;
    std::string speaker;                   ///< entity: voice position and lipsync target ("" = narrator)
    std::string speaker_name;              ///< shown before the subtitle ("" = none)
    std::string key;                       ///< string table key for the host ("" = use text)
    std::map<std::string, std::string> text; ///< locale -> subtitle
    std::string voice;                     ///< WAV, scene relative ("" = silent)
    f32 volume = 1.0f;
    std::string lipsync;                   ///< *.yfacial.json, scene relative ("" = closed mouth)
};

struct AudioCue {
    std::string clip;
    std::string entity;                    ///< position ("" = not spatial)
    f32 start_s = 0.0f;
    f32 end_s = 0.0f;
    f32 clip_start_s = 0.0f;
    f32 volume = 1.0f;
    f32 fade_in_s = 0.0f;
    f32 fade_out_s = 0.0f;
    bool loop = false;
};

struct LightKey {
    f32 t = 0.0f;
    std::optional<f32> intensity;
    std::optional<Vec3Array> color;
    std::string ease = "smooth";
};

struct LightTrack {
    std::string entity;
    std::string on_end = "restore";        ///< "restore" | "keep" (the last key, also on skip)
    std::vector<LightKey> keys;
};

/// One step of an event coroutine: wait on the sequence clock, then call a host tool.
struct EventStep {
    f32 wait_s = 0.0f;
    std::string tool;
    std::string params = "{}";             ///< JSON object
};

struct EventCue {
    std::string name;
    f32 t = 0.0f;
    /// Runs exactly once per playthrough, also when the cutscene is skipped (quest flags, doors...).
    /// Other events are presentation: they never run on a skip.
    bool mandatory = false;
    std::vector<EventStep> steps;
};

struct Sequence {
    u32 version = 1;
    std::string name;
    f32 duration_s = 0.0f;
    bool skippable = true;
    bool block_input = true;               ///< gameplay and camera input off while it plays
    f32 blend_out_s = 0.6f;                ///< back to the gameplay camera after a natural end
    std::string blend_out = "smooth";      ///< "smooth" (cross-fade) | "inertialize" (keeps the camera's motion)
    std::vector<CameraShot> camera;
    std::vector<AnimationClip> animation;
    std::vector<TransformTrack> transforms;
    std::vector<DialogueCue> dialogue;
    std::vector<AudioCue> audio;
    std::vector<LightTrack> lights;
    std::vector<EventCue> events;
};

struct Issue {
    std::string path;                      ///< "camera[1].keys[0].t"
    std::string message;
};

/// Structure only (times, ranges, names of modes). Entities and files are the host's to check.
[[nodiscard]] std::vector<Issue> validate(const Sequence& s);
/// Strict parse (an unknown key is an error) without validate().
[[nodiscard]] Result<Sequence> parse_sequence(std::string_view json);
/// parse + validate; the error detail lists every issue. Tracks come back sorted by time.
[[nodiscard]] Result<Sequence> load_sequence(std::string_view json);

// ---- evaluation ------------------------------------------------------------------------------

struct CameraPose {
    Vec3 position{0.0f};
    f32 yaw_deg = 0.0f;
    f32 pitch_deg = 0.0f;
    f32 fov_deg = 45.0f;
    f32 roll_deg = 0.0f;
    f32 focal_mm = 0.0f;                   ///< > 0 until resolve_camera() turned it into fov_deg
    f32 f_stop = 0.0f;                     ///< 0 = no depth of field
    f32 focus_m = 0.0f;
};

struct ShotState {
    u32 index = 0;
    CameraPose pose;
};

struct CameraState {
    bool active = false;                   ///< false before the first shot: the gameplay camera
    ShotState shot;
    f32 blend = 1.0f;                      ///< weight of `shot`; below 1 it blends from ...
    std::optional<ShotState> from;         ///< ... this shot (nullopt = the gameplay camera)
};

struct AnimationState {
    std::string entity;
    std::string clip;
    f32 time_s = 0.0f;                     ///< not wrapped: the host knows the clip length
    bool loop = false;
    std::string from_clip;                 ///< crossfade source ("" = none)
    f32 from_time_s = 0.0f;
    bool from_loop = false;
    f32 blend = 1.0f;
};

struct TransformState {
    std::string entity;
    Vec3 position{0.0f};
    Vec3 rotation_euler_deg{0.0f};
};

struct DialogueState {
    u32 index = 0;
    f32 time_s = 0.0f;                     ///< since the cue start: lipsync and voice position
};

struct AudioState {
    u32 key = 0;                           ///< stable voice id: audio index, or 0x10000 + dialogue index
    std::string clip;
    std::string entity;
    f32 time_s = 0.0f;                     ///< position in the clip
    f32 volume = 1.0f;
    bool loop = false;
};

struct LightState {
    std::string entity;
    std::optional<f32> intensity;
    std::optional<Vec3Array> color;
};

struct SequenceState {
    f64 t = 0.0;
    CameraState camera;
    std::vector<AnimationState> animation;
    std::vector<TransformState> transforms;
    std::vector<DialogueState> dialogue;
    std::vector<AudioState> audio;
    std::vector<LightState> lights;
};

/// Clamps to [0, duration] and rounds to 1 us.
[[nodiscard]] f64 quantize_time(const Sequence& s, f64 t) noexcept;
/// The state at t. Expects a sequence from load_sequence() (sorted, valid).
[[nodiscard]] SequenceState evaluate(const Sequence& s, f64 t);
[[nodiscard]] u64 state_hash(const SequenceState& s) noexcept;

/// World position of an entity that the sequence does not move (nullopt = unknown entity).
using PositionLookup = std::function<std::optional<Vec3>(const std::string& entity)>;
/// Final camera pose: aims look_at shots (positions of sequenced entities come from `s`, others from
/// `lookup`) and applies the blend. `base` is the gameplay camera captured at the start; `aspect`
/// (width / height) turns a focal length into the field of view.
[[nodiscard]] CameraPose resolve_camera(const Sequence& seq, const SequenceState& s, const CameraPose& base,
                                        const PositionLookup& lookup, f32 aspect = 16.0f / 9.0f);
/// Weight w from a to b; yaw takes the short way round.
[[nodiscard]] CameraPose blend_pose(const CameraPose& a, const CameraPose& b, f32 w) noexcept;

/// Subtitle of a cue: exact locale, then its language ("ko" of "ko-KR"), "en", then any.
[[nodiscard]] std::string subtitle_text(const DialogueCue& cue, std::string_view locale);

} // namespace yr::sequencer
